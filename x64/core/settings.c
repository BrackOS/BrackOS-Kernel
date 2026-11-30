#include "settings.h"
#include "brkf_kernel.h"
#include "heap.h"
#include "string.h"

/* "OS/desktop" -> "/Settings/OS/desktop.txt". Only plain relative names are accepted. */
static int make_path(const char *file, char *path, size_t cap) {
    if (!file || !*file || *file == '/') return -1;
    size_t n = strlen(file);
    if (n + sizeof(SETTINGS_ROOT) + 4 > cap) return -1;
    for (size_t i = 0; i < n; i++) {
        char c = file[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' ' || c == '.' || c == '/';
        if (!ok) return -1;
        if (c == '.' && (i == 0 || file[i - 1] == '/' || file[i - 1] == '.')) return -1;   /* no "..", no hidden names */
        if (c == '/' && (i == 0 || file[i - 1] == '/' || i + 1 == n)) return -1;
    }
    strcpy(path, SETTINGS_ROOT);
    strcpy(path + sizeof(SETTINGS_ROOT) - 1, file);
    strcpy(path + sizeof(SETTINGS_ROOT) - 1 + n, ".txt");
    return 0;
}

/* Read a whole settings file (a NUL is added after the text). Empty files are fine. */
static int read_text(const char *path, char **text, size_t *len) {
    *text = NULL; *len = 0;
    if (!kbrkf_mounted()) return BRKF_ENOENT;
    brkf_t *fs = kbrkf();
    uint32_t ino;
    int r = brkf_resolve(fs, BRKF_ROOT_INO, path, 1, &ino);
    if (r != 0) return r;
    brkf_stat_t st;
    if ((r = brkf_getattr(fs, ino, &st)) != 0) return r;
    if (!BRKF_S_ISREG(st.mode)) return BRKF_EISDIR;
    if (st.size > SETTINGS_MAX_FILE) return BRKF_EFBIG;
    char *buf = (char *)kmalloc((size_t)st.size + 1);
    if (!buf) return BRKF_ENOMEM;
    if (st.size) {
        int64_t n = brkf_read(fs, ino, 0, buf, (size_t)st.size);
        if (n < 0 || (uint64_t)n != st.size) { kfree(buf); return n < 0 ? (int)n : BRKF_EIO; }
    }
    buf[st.size] = 0;
    *text = buf;
    *len = (size_t)st.size;
    return 0;
}

int settings_open(settings_file_t *f, const char *file) {
    f->text = NULL; f->len = 0;
    char path[160];
    if (make_path(file, path, sizeof(path)) != 0) return -1;
    return read_text(path, &f->text, &f->len) == 0 ? 0 : -1;
}

int settings_open_path(settings_file_t *f, const char *absolute_path) {
    f->text = NULL; f->len = 0;
    if (!absolute_path || absolute_path[0] != '/') return -1;
    return read_text(absolute_path, &f->text, &f->len) == 0 ? 0 : -1;
}

void settings_close(settings_file_t *f) {
    if (f->text) kfree(f->text);
    f->text = NULL; f->len = 0;
}

int settings_get(const char *file, const char *key, char *out, size_t cap) {
    settings_file_t f;
    settings_open(&f, file);
    int r = settings_file_get(&f, key, out, cap);
    settings_close(&f);
    return r;
}
int settings_get_bool(const char *file, const char *key, int def) {
    settings_file_t f; settings_open(&f, file);
    int r = settings_file_bool(&f, key, def);
    settings_close(&f);
    return r;
}
long settings_get_int(const char *file, const char *key, long def, long min, long max) {
    settings_file_t f; settings_open(&f, file);
    long r = settings_file_int(&f, key, def, min, max);
    settings_close(&f);
    return r;
}
uint32_t settings_get_color(const char *file, const char *key, uint32_t def) {
    settings_file_t f; settings_open(&f, file);
    uint32_t r = settings_file_color(&f, key, def);
    settings_close(&f);
    return r;
}

/* Find or create the folder `name` inside `dir` */
static int ensure_dir(brkf_t *fs, uint32_t dir, const char *name, uint32_t *out) {
    int r = brkf_lookup(fs, dir, name, out);
    if (r == BRKF_ENOENT) r = brkf_mkdir(fs, dir, name, 0755, 0, 0, out);
    return r;
}

int settings_set(const char *file, const char *key, const char *value) {
    char path[160];
    if (make_path(file, path, sizeof(path)) != 0) return BRKF_EINVAL;
    if (!kbrkf_mounted()) return BRKF_ENOENT;
    brkf_t *fs = kbrkf();

    /* current text; a file that does not exist yet starts empty, but any other read problem stops us
     * (so a file we cannot read is never overwritten) */
    char *old = NULL; size_t old_len = 0;
    int r = read_text(path, &old, &old_len);
    if (r != 0 && r != BRKF_ENOENT) return r;

    char *out = (char *)kmalloc(SETTINGS_MAX_FILE + 2);
    if (!out) { if (old) kfree(old); return BRKF_ENOMEM; }
    long n = settings_text_set(old ? old : "", old_len, key, value, out, SETTINGS_MAX_FILE);
    if (old) kfree(old);
    if (n < 0) { kfree(out); return BRKF_EINVAL; }

    /* walk /Settings/<folders>/ creating what is missing */
    uint32_t dir = BRKF_ROOT_INO, ino = 0;
    char part[BRKF_NAME_MAX + 1];
    const char *p = path + 1;
    r = 0;
    for (;;) {
        size_t i = 0;
        while (p[i] && p[i] != '/') i++;
        if (i == 0 || i > BRKF_NAME_MAX) { r = BRKF_ENAMETOOLONG; break; }
        memcpy(part, p, i);
        part[i] = 0;
        if (p[i] == '/') {
            r = ensure_dir(fs, dir, part, &dir);
            if (r != 0) break;
            p += i + 1;
        } else {
            r = brkf_lookup(fs, dir, part, &ino);
            if (r == BRKF_ENOENT) r = brkf_create(fs, dir, part, 0644, 0, 0, &ino);
            break;
        }
    }
    if (r == 0) r = brkf_truncate(fs, ino, 0);
    if (r == 0) {
        int64_t w = brkf_write(fs, ino, 0, out, (size_t)n);
        if (w != n) r = w < 0 ? (int)w : BRKF_ENOSPC;
    }
    kfree(out);
    if (r == 0) brkf_sync(fs);
    return r;
}

/* ---- Listing ---- */

static void walk(brkf_t *fs, uint32_t dir, const char *prefix, int depth, settings_list_cb cb, void *ctx) {
    uint64_t pos = 0;
    brkf_dirent_t e;
    while (brkf_readdir(fs, dir, &pos, &e) == 1) {
        if (e.name[0] == '.') continue;
        char name[160];
        size_t pl = strlen(prefix), nl = strlen(e.name);
        if (pl + nl + 1 >= sizeof(name)) continue;
        strcpy(name, prefix);
        strcpy(name + pl, e.name);
        brkf_stat_t st;
        if (brkf_getattr(fs, e.ino, &st) != 0) continue;
        if (BRKF_S_ISDIR(st.mode)) {
            if (depth < 4 && pl + nl + 2 < sizeof(name)) { name[pl + nl] = '/'; name[pl + nl + 1] = 0; walk(fs, e.ino, name, depth + 1, cb, ctx); }
        } else if (BRKF_S_ISREG(st.mode) && nl > 4 && strcmp(e.name + nl - 4, ".txt") == 0) {
            name[pl + nl - 4] = 0;                         /* show it without ".txt" */
            cb(name, ctx);
        }
    }
}

int settings_list(settings_list_cb cb, void *ctx) {
    if (!kbrkf_mounted()) return BRKF_ENOENT;
    uint32_t root;
    int r = brkf_resolve(kbrkf(), BRKF_ROOT_INO, "/Settings", 1, &root);
    if (r != 0) return r;
    walk(kbrkf(), root, "", 0, cb, ctx);
    return 0;
}
