#include "pinned.h"
#include "settings.h"
#include "process.h"
#include "sched.h"

#define DEFAULT_PINS "pong,calculator"

static pin_t pins[MAX_PINS];
static int npins;

static void copy(char *dst, const char *src, int cap) {
    int i = 0;
    while (i < cap - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}
static int length(const char *s) { int n = 0; while (s[n]) n++; return n; }

static int valid_id(const char *s) {
    if (!*s) return 0;
    for (; *s; s++) {
        char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return 1;
}

void pinned_load(void) {
    npins = 0;
    char list[160];
    settings_file_t f;
    settings_open(&f, "OS/taskbar");
    if (settings_file_get(&f, "pinned_apps", list, sizeof(list)) < 0) copy(list, DEFAULT_PINS, sizeof(list));
    settings_close(&f);

    const char *p = list;
    while (*p && npins < MAX_PINS) {
        char id[24];
        int n = 0;
        while (*p == ',' || *p == ' ') p++;
        while (*p && *p != ',' && *p != ' ' && n < (int)sizeof(id) - 1) id[n++] = *p++;
        id[n] = 0;
        while (*p && *p != ',') p++;
        if (!valid_id(id)) continue;

        char path[64] = "/apps/";
        if (length(id) + 16 > (int)sizeof(path)) continue;
        copy(path + 6, id, (int)sizeof(path) - 6);
        int l = length(path);
        copy(path + l, "/app.txt", (int)sizeof(path) - l);

        settings_file_t m;
        if (settings_open_path(&m, path) != 0) continue;               /* no manifest: not pinned */
        pin_t *pin = &pins[npins];
        copy(pin->id, id, sizeof(pin->id));
        if (settings_file_get(&m, "name", pin->name, sizeof(pin->name)) <= 0) copy(pin->name, id, sizeof(pin->name));
        if (settings_file_get(&m, "icon", pin->icon, sizeof(pin->icon)) <= 0) copy(pin->icon, id, sizeof(pin->icon));
        if (settings_file_get(&m, "exec", pin->exec, sizeof(pin->exec)) <= 0) {
            copy(pin->exec, "/apps/", sizeof(pin->exec));
            int e = length(pin->exec);
            copy(pin->exec + e, id, (int)sizeof(pin->exec) - e);
            e = length(pin->exec);
            copy(pin->exec + e, "/", (int)sizeof(pin->exec) - e);
            e = length(pin->exec);
            copy(pin->exec + e, id, (int)sizeof(pin->exec) - e);
        }
        pin->pid = 0; pin->exited = 0; pin->exit_status = 0;
        settings_close(&m);
        npins++;
    }
}

int pinned_count(void) { return npins; }
const pin_t *pinned_get(int i) { return (i >= 0 && i < npins) ? &pins[i] : 0; }

int pinned_pid(int i) {
    if (i < 0 || i >= npins || !pins[i].pid) return 0;
    task_t *t = task_by_pid(pins[i].pid);
    if (!t) { pins[i].pid = 0; pins[i].exited = 1; pins[i].exit_status = 0; return 0; }
    if (t->state == TASK_ZOMBIE) {                      /* it finished: collect it so its slot is freed */
        int status = 0;
        task_wait(pins[i].pid, &status, 1);
        pins[i].pid = 0;
        pins[i].exited = 1;
        pins[i].exit_status = status;
        return 0;
    }
    return pins[i].pid;
}

void pinned_ack_exit(int i) { if (i >= 0 && i < npins) pins[i].exited = 0; }

int pinned_launch(int i) {
    if (i < 0 || i >= npins || pinned_pid(i)) return -1;
    char *argv[2] = { pins[i].exec, 0 };
    int pid = proc_spawn(pins[i].exec, 1, argv, 0);     /* not verbose: messages would land on the desktop */
    if (pid > 0) { pins[i].pid = pid; pins[i].exited = 0; }
    return pid;
}
