/* Host test: the settings API (src/core/settings.c) against a real BRKF volume held in memory.
 * Covers creating /Settings and its folders on first write, reading back, updating, listing,
 * damaged-input behaviour, and that the volume stays consistent (fsck) afterwards. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../brkf/brkf.h"
#include "settings.h"

#define BLOCKS 2048
static uint8_t *disk;
static int rd(void *c, uint64_t b, void *buf) { (void)c; if (b >= BLOCKS) return -5; memcpy(buf, disk + b * 4096, 4096); return 0; }
static int wr(void *c, uint64_t b, const void *buf) { (void)c; if (b >= BLOCKS) return -5; memcpy(disk + b * 4096, buf, 4096); return 0; }
static void *al(void *c, size_t n) { (void)c; return malloc(n); }
static void rl(void *c, void *p) { (void)c; free(p); }
static uint64_t now(void *c) { (void)c; return 1700000000ULL * 1000000000ULL; }
static brkf_io_t io = { rd, wr, al, rl, now, 0 };

static brkf_t *fs; static int mounted;
int kbrkf_mounted(void) { return mounted; }
brkf_t *kbrkf(void) { return fs; }
void *kmalloc(size_t n) { return malloc(n); }
void kfree(void *p) { free(p); }

static int failures, checks;
#define CHECK(c, name) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", name, __LINE__); } } while (0)

static char listed[16][64]; static int nlisted;
static void list_cb(const char *f, void *ctx) { (void)ctx; if (nlisted < 16) { strncpy(listed[nlisted], f, 63); nlisted++; } }
static int has(const char *f) { for (int i = 0; i < nlisted; i++) if (!strcmp(listed[i], f)) return 1; return 0; }
static void fsck_report(void *ctx, const char *m) { (void)ctx; printf("fsck: %s\n", m); }

static int write_raw(const char *path, const char *text) {          /* a hand-edited file, as a user would leave it */
    uint32_t dir, ino; char name[BRKF_NAME_MAX + 1];
    if (brkf_resolve_parent(fs, BRKF_ROOT_INO, path, &dir, name)) return -1;
    if (brkf_lookup(fs, dir, name, &ino)) { if (brkf_create(fs, dir, name, 0644, 0, 0, &ino)) return -1; }
    brkf_truncate(fs, ino, 0);
    return brkf_write(fs, ino, 0, text, strlen(text)) == (int64_t)strlen(text) ? 0 : -1;
}

int main(void) {
    disk = calloc(BLOCKS, 4096);
    CHECK(brkf_mkfs(&io, BLOCKS, "test", 0, 0) == 0, "mkfs");
    CHECK(brkf_mount(&fs, &io) == 0, "mount");

    /* nothing mounted yet / nothing there yet: defaults, no crash */
    char v[64];
    CHECK(settings_get("OS/desktop", "a", v, sizeof v) == -1, "missing file gives -1");
    CHECK(settings_get_int("OS/desktop", "taskbar_height", 32, 24, 64) == 32, "missing file gives the default");
    CHECK(settings_list(list_cb, 0) != 0, "listing without a /Settings folder reports an error");
    mounted = 1;
    CHECK(settings_get_bool("OS/desktop", "show_clock", 1) == 1, "missing file, mounted disk: default");

    /* first write creates /Settings, /Settings/OS and the file */
    CHECK(settings_set("OS/desktop", "night_light_int", "4") == 0, "set creates folders and file");
    CHECK(settings_get("OS/desktop", "night_light_int", v, sizeof v) == 1 && !strcmp(v, "4"), "read back");
    CHECK(settings_set("OS/desktop", "send_opt_data", "n") == 0 && settings_set("OS/desktop", "wifi_state", "n") == 0 && settings_set("OS/desktop", "bt_state", "y") == 0, "several sets");
    CHECK(settings_set("OS/desktop", "night_light_int", "2") == 0, "update");
    settings_file_t f; CHECK(settings_open(&f, "OS/desktop") == 0, "open");
    CHECK(settings_file_int(&f, "night_light_int", 0, 1, 5) == 2 && settings_file_bool(&f, "send_opt_data", 1) == 0 && settings_file_bool(&f, "bt_state", 0) == 1, "typed reads");
    CHECK(f.len == strlen("night_light_int=2\nsend_opt_data=n\nwifi_state=n\nbt_state=y\n") && !memcmp(f.text, "night_light_int=2\nsend_opt_data=n\nwifi_state=n\nbt_state=y\n", f.len), "file holds exactly the expected text");
    settings_close(&f);

    /* another application folder, nested */
    CHECK(settings_set("MyApp/prefs", "theme", "dark") == 0 && settings_set("MyApp/sub/deep", "x", "1") == 0, "app folders and nested folders");
    nlisted = 0; CHECK(settings_list(list_cb, 0) == 0 && has("OS/desktop") && has("MyApp/prefs") && has("MyApp/sub/deep") && nlisted == 3, "listing finds every .txt file");

    /* hand-edited files: comments, CRLF, junk lines, spaces */
    CHECK(write_raw("/Settings/OS/display.txt", "# my notes\r\nnight_light_int = 3 \r\n\r\ngarbage\r\nbrightness=80\r\n") == 0, "write a hand-edited file");
    CHECK(settings_get_int("OS/display", "night_light_int", 0, 1, 5) == 3 && settings_get_int("OS/display", "brightness", 0, 0, 100) == 80, "hand-edited file reads fine");
    CHECK(settings_set("OS/display", "brightness", "60") == 0, "update inside a hand-edited file");
    settings_open(&f, "OS/display");
    CHECK(!memcmp(f.text, "# my notes\r\nnight_light_int = 3 \r\n\r\ngarbage\r\nbrightness=60\r\n", f.len) && f.len == strlen("# my notes\r\nnight_light_int = 3 \r\n\r\ngarbage\r\nbrightness=60\r\n"), "an update keeps comments, CRLF and junk exactly");
    settings_close(&f);

    /* an empty file, and a file with no trailing newline */
    CHECK(write_raw("/Settings/OS/empty.txt", "") == 0 && settings_get("OS/empty", "a", v, sizeof v) == -1, "empty file reads as no settings");
    CHECK(settings_set("OS/empty", "a", "1") == 0 && settings_get_int("OS/empty", "a", 0, 0, 9) == 1, "set on an empty file");
    CHECK(write_raw("/Settings/OS/nonl.txt", "a=1") == 0 && settings_set("OS/nonl", "b", "2") == 0 && settings_get_int("OS/nonl", "a", 0, 0, 9) == 1 && settings_get_int("OS/nonl", "b", 0, 0, 9) == 2, "append after a file without a final newline");

    /* bad names are refused and nothing is created */
    CHECK(settings_set("../etc/passwd", "a", "1") != 0 && settings_set("/abs", "a", "1") != 0 && settings_set("OS//x", "a", "1") != 0 && settings_set("OS/.hidden", "a", "1") != 0 && settings_set("OS/", "a", "1") != 0 && settings_set("", "a", "1") != 0, "unsafe file names are refused");
    CHECK(settings_set("OS/desktop", "bad name", "1") != 0 && settings_set("OS/desktop", "a", "line\nbreak") != 0, "bad setting names and values are refused");
    CHECK(settings_get("../x", "a", v, sizeof v) == -1, "unsafe file name in a read gives -1");
    nlisted = 0; settings_list(list_cb, 0); CHECK(nlisted == 6, "refused writes created nothing");

    /* a directory where a file should be, and an oversized file: never overwritten, never crash */
    uint32_t dir, ino;
    brkf_resolve(fs, BRKF_ROOT_INO, "/Settings/OS", 1, &dir);
    brkf_mkdir(fs, dir, "isdir.txt", 0755, 0, 0, &ino);
    CHECK(settings_set("OS/isdir", "a", "1") != 0 && settings_get("OS/isdir", "a", v, sizeof v) == -1, "a folder named like a settings file is left alone");
    char *big = malloc(20000); memset(big, 'a', 19999); big[19999] = 0;
    write_raw("/Settings/OS/big.txt", big);
    CHECK(settings_get("OS/big", "a", v, sizeof v) == -1 && settings_set("OS/big", "a", "1") != 0, "an oversized file is ignored and not overwritten");
    free(big);

    /* the volume must still be consistent */
    CHECK(brkf_unmount(fs) == 0, "unmount");
    mounted = 0; fs = 0;
    brkf_fsck_result_t res;
    int fr = brkf_fsck(&io, 0, fsck_report, 0, &res);
    CHECK(fr == 0 && res.problems_found == 0, "fsck finds no problems");

    printf(failures ? "FAILED %d of %d\n" : "settings on BRKF ok (%d checks)\n", failures ? failures : checks, checks);
    return failures != 0;
}
