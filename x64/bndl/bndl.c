/* bndl - the BrackOS package manager.
 *
 *   bndl update              fetch the package list
 *   bndl search [text]       list available packages
 *   bndl info NAME           show one package
 *   bndl install NAME[=VER]  download, verify, compile and install
 *   bndl remove NAME
 *   bndl upgrade             install newer versions of everything installed
 *   bndl list                what is installed
 *   bndl repo [URL]          show or set where packages come from
 *
 * Packages are C source. The repository has an index.json listing every package version with
 * the size and SHA-256 of each of its files; bndl refuses any file that does not match, builds
 * the sources with /bin/cc and installs the program into /apps/bin.
 *
 * Built by BrackOS' own compiler:  bcc bndl.c -o bndl
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#define CRYPTO_NO_STRING_H
#include "../src/net/crypto.c"
#include "json.c"

#define VERSION      "0.1"
#define DEFAULT_REPO "https://raw.githubusercontent.com/BrackOS/bndl/main/"
#define MAX_FILE     (4L * 1024 * 1024)
#define MAX_TOTAL    (16L * 1024 * 1024)
#define MAX_FILES    64
#define MAX_READ     (16L * 1024 * 1024)
#define SYS_FETCH    500

static const char *g_root = "";            /* prefix for every path bndl touches (tests use it) */
static char g_repo[300];
static const char *g_cc = "/bin/cc";
static JNode *g_index;

/* ---------------- small helpers ---------------- */

static char pbuf[6][400];
static int pidx;
static char *P(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *b = pbuf[pidx++ % 6];
    vsnprintf(b, 400, fmt, ap);
    return b;
}

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    dprintf(2, "bndl: ");
    vdprintf(2, fmt, ap);
    dprintf(2, "\n");
    exit(1);
}

#include "valid.c"

static char *read_file(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY, 0);
    if (fd < 0) return 0;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    if (!buf) { close(fd); return 0; }
    for (;;) {
        if (n + 1 >= cap) {
            if (cap >= MAX_READ) { close(fd); free(buf); return 0; }
            size_t next_cap = cap * 2;
            if (next_cap > MAX_READ) next_cap = MAX_READ;
            char *next = realloc(buf, next_cap);
            if (!next) { close(fd); free(buf); return 0; }
            buf = next;
            cap = next_cap;
        }
        long r = read(fd, buf + n, cap - n - 1);
        if (r < 0) { close(fd); free(buf); return 0; }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

static int write_file(const char *path, const void *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (fd < 0) return -1;
    const char *p = data;
    while (len) {
        long r = write(fd, p, len);
        if (r <= 0) { close(fd); return -1; }
        p += r;
        len -= (size_t)r;
    }
    close(fd);
    return 0;
}

static int dir_exists(const char *p) {
    int fd = open(p, O_RDONLY, 0);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

static int mkdir_p(const char *path) {
    char tmp[400];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    for (size_t i = 1; i < n; i++) {
        if (tmp[i] == '/') { tmp[i] = 0; mkdir(tmp, 0755); tmp[i] = '/'; }
    }
    mkdir(tmp, 0755);
    return dir_exists(tmp) ? 0 : -1;
}

static void to_hex(const uint8_t *h, char *out) {
    for (int i = 0; i < 32; i++) {
        out[2 * i] = "0123456789abcdef"[h[i] >> 4];
        out[2 * i + 1] = "0123456789abcdef"[h[i] & 15];
    }
    out[64] = 0;
}

/* ---------------- downloading ---------------- */

static const char *fetch_error_text(long n) {
    switch (n) {
        case -101: return "bad URL";
        case -102: return "TLS handshake failed";
        case -103: return "could not resolve the host name";
        case -104: return "could not connect";
        case -105: return "connection failed or timed out";
        case -106: return "the server sent a bad response";
        case -107: return "download stopped";
        case -108: return "too many redirects";
        case -27:  return "larger than expected";
        case -38:  return "this system cannot download (no network support)";
        case -14:  return "bad buffer";
        default:   return "download failed";
    }
}

static int is_url(const char *s) { return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8); }

/* Reads REL from the repository into buf (at most cap bytes). Returns the length or -1. */
static long fetch_file(const char *rel, char *buf, size_t cap) {
    if (is_url(g_repo)) {
        size_t rl = strlen(g_repo);
        char *url = P("%s%s%s", g_repo, g_repo[rl - 1] == '/' ? "" : "/", rel);
        int status = 0;
        long n = __syscall(SYS_FETCH, (long)url, (long)buf, (long)cap, (long)&status);
        if (n < 0) { fprintf(stderr, "bndl: %s: %s\n", rel, fetch_error_text(n)); return -1; }
        if (status != 200) { fprintf(stderr, "bndl: %s: the server answered HTTP %d\n", rel, status); return -1; }
        return n;
    }
    size_t len;
    char *data = read_file(P("%s/%s", g_repo, rel), &len);
    if (!data) { fprintf(stderr, "bndl: %s: cannot read\n", rel); return -1; }
    if (len > cap) { fprintf(stderr, "bndl: %s: larger than expected\n", rel); free(data); return -1; }
    memcpy(buf, data, len);
    free(data);
    return (long)len;
}

/* ---------------- repository location ---------------- */

static void load_repo(const char *override) {
    if (override) { snprintf(g_repo, sizeof(g_repo), "%s", override); return; }
    size_t len;
    char *t = read_file(P("%s/etc/bndl/repo", g_root), &len);
    if (t) {
        char *nl = strchr(t, '\n');
        if (nl) *nl = 0;
        if (t[0]) { snprintf(g_repo, sizeof(g_repo), "%s", t); free(t); return; }
        free(t);
    }
    snprintf(g_repo, sizeof(g_repo), "%s", DEFAULT_REPO);
}

/* ---------------- package list ---------------- */

static JNode *load_index_soft(char *err, size_t errsz) {
    size_t len;
    char *text = read_file(P("%s/var/bndl/index.json", g_root), &len);
    if (!text) { snprintf(err, errsz, "no package list yet"); return 0; }
    JNode *idx = json_parse(text, err, errsz);
    if (!idx) return 0;
    if (json_num(idx, "format", 0) != 1) { snprintf(err, errsz, "unknown package list format"); return 0; }
    JNode *a = json_get(idx, "apps");
    if (!a || a->type != J_ARR) { snprintf(err, errsz, "package list has no apps"); return 0; }
    return idx;
}

static void load_index(void) {
    char err[100];
    g_index = load_index_soft(err, sizeof(err));
    if (!g_index) die("%s - use: bndl update", err);
}

static JNode *app_list(void) { return json_get(g_index, "apps")->first; }

static JNode *find_app(const char *name) {
    for (JNode *a = app_list(); a; a = a->next) {
        const char *n = json_str(a, "name");
        if (n && !strcmp(n, name)) return a;
    }
    return 0;
}

static JNode *find_version(JNode *app, const char *ver) {
    JNode *vs = json_get(app, "versions");
    if (!vs || vs->type != J_ARR) return 0;
    for (JNode *v = vs->first; v; v = v->next) {
        const char *s = json_str(v, "version");
        if (s && !strcmp(s, ver)) return v;
    }
    return 0;
}

static int cmd_update(void) {
    size_t cap = 1 << 20;
    char *buf = malloc(cap + 1);
    if (!buf) die("out of memory");
    printf("Get: %s index.json\n", g_repo);
    long n = fetch_file("index.json", buf, cap);
    if (n < 0) return 1;
    buf[n] = 0;
    char err[100];
    JNode *idx = json_parse(buf, err, sizeof(err));
    JNode *apps = idx ? json_get(idx, "apps") : 0;
    if (!idx || json_num(idx, "format", 0) != 1 || !apps || apps->type != J_ARR) {
        fprintf(stderr, "bndl: the package list from %s is not valid (%s)\n", g_repo, idx ? "wrong format" : err);
        return 1;
    }
    if (mkdir_p(P("%s/var/bndl", g_root)) != 0) die("cannot create %s/var/bndl", g_root);
    if (write_file(P("%s/var/bndl/index.json", g_root), buf, (size_t)n) != 0) die("cannot save the package list");
    int count = 0;
    for (JNode *a = apps->first; a; a = a->next) count++;
    printf("%d packages available\n", count);
    return 0;
}

/* ---------------- what is installed ---------------- */

static char *db_text(void) {
    size_t len;
    char *t = read_file(P("%s/var/bndl/installed", g_root), &len);
    if (!t) {
        t = malloc(1);
        if (!t) die("out of memory");
        t[0] = 0;
    }
    return t;
}

static int db_version(const char *name, char *ver, size_t vsz) {
    char *t = db_text();
    size_t nl = strlen(name);
    char *line = t;
    while (*line) {
        char *end = strchr(line, '\n');
        size_t ll = end ? (size_t)(end - line) : strlen(line);
        if (ll > nl + 1 && !strncmp(line, name, nl) && line[nl] == ' ') {
            size_t vl = ll - nl - 1;
            if (vl >= vsz) vl = vsz - 1;
            memcpy(ver, line + nl + 1, vl);
            ver[vl] = 0;
            free(t);
            return 1;
        }
        line += ll + (end ? 1 : 0);
    }
    free(t);
    return 0;
}

static void db_update(const char *name, const char *new_version) {
    char *t = db_text();
    size_t nl = strlen(name);
    char *out = malloc(strlen(t) + 80);
    size_t on = 0;
    char *line = t;
    while (*line) {
        char *end = strchr(line, '\n');
        size_t ll = end ? (size_t)(end - line) : strlen(line);
        int mine = ll > nl && !strncmp(line, name, nl) && line[nl] == ' ';
        if (!mine && ll > 0) { memcpy(out + on, line, ll); on += ll; out[on++] = '\n'; }
        line += ll + (end ? 1 : 0);
    }
    if (new_version) on += (size_t)snprintf(out + on, 79, "%s %s\n", name, new_version);
    out[on] = 0;
    if (mkdir_p(P("%s/var/bndl", g_root)) != 0 || write_file(P("%s/var/bndl/installed", g_root), out, on) != 0)
        die("cannot update the list of installed packages");
    free(t);
    free(out);
}

/* Deletes every file recorded for NAME, then the directories that became empty. */
static void remove_listed(const char *name) {
    char *lp = P("%s/var/bndl/files/%s", g_root, name);
    char listpath[400];
    snprintf(listpath, sizeof(listpath), "%s", lp);
    size_t len;
    char *t = read_file(listpath, &len);
    if (!t) return;
    for (char *line = t; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        if (line[0] == '/' && valid_path(line + 1)) unlink(P("%s%s", g_root, line));
        line += strlen(line) + (end ? 1 : 0);
    }
    for (char *line = t; *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        char tmp[300];
        snprintf(tmp, sizeof(tmp), "%s", line);
        if (tmp[0] == '/' && valid_path(tmp + 1)) {
            for (;;) {
                char *slash = strrchr(tmp, '/');
                if (!slash || slash == tmp) break;
                *slash = 0;
                if (!strcmp(tmp, "/apps") || !strcmp(tmp, "/apps/bin")) break;
                rmdir(P("%s%s", g_root, tmp));
            }
        }
        line += strlen(line) + (end ? 1 : 0);
    }
    unlink(listpath);
    free(t);
}

static int installed_package_owns(const char *name, const char *path) {
    size_t len;
    char *t = read_file(P("%s/var/bndl/files/%s", g_root, name), &len);
    if (!t) return 0;
    int found = 0;
    for (char *line = t; *line;) {
        char *end = strchr(line, '\n');
        size_t n = end ? (size_t)(end - line) : strlen(line);
        if (strlen(path) == n && !strncmp(line, path, n)) { found = 1; break; }
        line += n + (end ? 1 : 0);
    }
    free(t);
    return found;
}

/* ---------------- install ---------------- */

typedef struct { char *path; char *data; size_t size; } Pkg;

static void remove_staging(const char *root, const char *srcdir, const char *bindir,
                           const char *outpath, Pkg *pkgs, int count) {
    size_t root_len = strlen(srcdir);
    for (int i = 0; i < count; i++) {
        char path[400];
        snprintf(path, sizeof(path), "%s/%s", srcdir, pkgs[i].path);
        unlink(path);
        char *slash = strrchr(path, '/');
        while (slash && (size_t)(slash - path) > root_len) {
            *slash = 0;
            rmdir(path);
            slash = strrchr(path, '/');
        }
    }
    unlink(outpath);
    rmdir(srcdir);
    rmdir(bindir);
    rmdir(root);
}

static int run_cc(const char *src_dir, const char *main_path, const char *out_path) {
    char *argv[8];
    argv[0] = (char *)g_cc;
    argv[1] = "-I";
    argv[2] = (char *)src_dir;
    argv[3] = (char *)main_path;
    argv[4] = "-o";
    argv[5] = (char *)out_path;
    argv[6] = 0;
    char *envp[1];
    envp[0] = 0;
    int pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execve(g_cc, argv, envp);
        dprintf(2, "bndl: cannot run %s\n", g_cc);
        exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (status & 0x7F) return 128 + (status & 0x7F);
    return (status >> 8) & 0xFF;
}

static int install_package(const char *spec) {
    char name[40];
    const char *want = 0;
    const char *eq = strchr(spec, '=');
    size_t nl = eq ? (size_t)(eq - spec) : strlen(spec);
    if (nl >= sizeof(name)) die("'%s' is not a package name", spec);
    memcpy(name, spec, nl);
    name[nl] = 0;
    if (eq) want = eq + 1;
    if (!valid_name(name)) die("'%s' is not a package name", name);

    load_index();
    JNode *app = find_app(name);
    if (!app) { fprintf(stderr, "bndl: no package named '%s' (try: bndl search)\n", name); return 1; }
    const char *ver = want ? want : json_str(app, "latest");
    if (!ver || !valid_version(ver)) die("the package list has no usable version of %s", name);
    JNode *vn = find_version(app, ver);
    if (!vn) {
        fprintf(stderr, "bndl: %s has no version '%s'; available:", name, ver);
        JNode *vs = json_get(app, "versions");
        if (vs) for (JNode *v = vs->first; v; v = v->next) fprintf(stderr, " %s", json_str(v, "version") ? json_str(v, "version") : "?");
        fprintf(stderr, "\n");
        return 1;
    }
    const char *dir = json_str(vn, "dir");
    JNode *files = json_get(vn, "files");
    if (!dir || !valid_path(dir) || !files || files->type != J_ARR || !files->first) die("the package list entry for %s %s is damaged", name, ver);

    char cur[24];
    if (db_version(name, cur, sizeof(cur)) && !strcmp(cur, ver)) {
        printf("%s %s is already installed\n", name, ver);
        return 0;
    }

    /* phase 1: download and verify everything in memory; nothing on disk changes if this fails */
    Pkg pkgs[MAX_FILES];
    int np = 0;
    long total = 0;
    printf("Installing %s %s\n", name, ver);
    for (JNode *f = files->first; f; f = f->next) {
        const char *path = json_str(f, "path"), *sha = json_str(f, "sha256");
        long size = json_num(f, "size", -1);
        if (!path || !sha || size < 0 || !valid_path(path) || strlen(sha) != 64) die("the package list entry for %s %s is damaged", name, ver);
        if (np >= MAX_FILES || size > MAX_FILE || total + size > MAX_TOTAL) die("%s %s is too large", name, ver);
        total += size;
        char *buf = malloc((size_t)size + 1);
        if (!buf) die("out of memory");
        printf("  Get: %s (%ld bytes)\n", path, size);
        long n = fetch_file(P("%s/%s", dir, path), buf, (size_t)size + 1);
        if (n < 0) return 1;
        if (n != size) { fprintf(stderr, "bndl: %s is %ld bytes, the package list says %ld\n", path, n, size); return 1; }
        uint8_t h[32];
        char hex[65];
        sha256(buf, (size_t)n, h);
        to_hex(h, hex);
        if (strcmp(hex, sha)) { fprintf(stderr, "bndl: %s does not match its checksum - refusing to install\n", path); return 1; }
        buf[n] = 0;
        pkgs[np].path = (char *)path; pkgs[np].data = buf; pkgs[np].size = (size_t)n;
        np++;
    }

    /* the manifest says how to build it */
    char *manifest = 0;
    for (int i = 0; i < np; i++) if (!strcmp(pkgs[i].path, "manifest.json")) manifest = pkgs[i].data;
    if (!manifest) die("%s %s has no manifest.json", name, ver);
    char err[100];
    JNode *m = json_parse(manifest, err, sizeof(err));
    if (!m) die("manifest.json of %s is not valid JSON (%s)", name, err);
    const char *mname = json_str(m, "name"), *mver = json_str(m, "version"), *main_file = json_str(m, "main"), *output = json_str(m, "output");
    if (!mname || strcmp(mname, name) || !mver || strcmp(mver, ver)) die("manifest.json does not match %s %s", name, ver);
    if (!main_file || !valid_path(main_file)) die("manifest.json of %s has no valid \"main\"", name);
    if (!output) output = name;
    if (!valid_name(output)) die("manifest.json of %s has a bad \"output\" name", name);
    int have_main = 0;
    for (int i = 0; i < np; i++) if (!strcmp(pkgs[i].path, main_file)) have_main = 1;
    if (!have_main) die("%s %s does not contain its main file %s", name, ver, main_file);

    char *owned_output = P("/apps/bin/%s", output);
    char *installed_output = P("%s%s", g_root, owned_output);
    int existing_fd = open(installed_output, O_RDONLY, 0);
    if (existing_fd >= 0) {
        close(existing_fd);
        if (!installed_package_owns(name, owned_output)) {
            fprintf(stderr, "bndl: refusing to replace %s; it is not owned by package %s\n", owned_output, name);
            return 1;
        }
    }
    for (int i = 0; i < np; i++) {
        char *owned_source = P("/apps/%s/src/%s", name, pkgs[i].path);
        char *installed_source = P("%s%s", g_root, owned_source);
        existing_fd = open(installed_source, O_RDONLY, 0);
        if (existing_fd >= 0) {
            close(existing_fd);
            if (!installed_package_owns(name, owned_source)) {
                fprintf(stderr, "bndl: refusing to replace %s; it is not owned by package %s\n", owned_source, name);
                return 1;
            }
        }
    }

    /* Build away from the live install so a compiler failure does not remove its working version. */
    char stage_root[300], stage_srcdir[300], stage_bindir[300], stage_outpath[300], stage_mainpath[300];
    char srcdir[300], bindir[300], outpath[300], listdir[300], listpath[300];
    int n = snprintf(stage_root, sizeof(stage_root), "%s/apps/.bndl-stage-%ld-%s", g_root, getpid(), name);
    if (n < 0 || (size_t)n >= sizeof(stage_root)) die("install path is too long");
    n = snprintf(stage_srcdir, sizeof(stage_srcdir), "%s/src", stage_root);
    if (n < 0 || (size_t)n >= sizeof(stage_srcdir)) die("install path is too long");
    n = snprintf(stage_bindir, sizeof(stage_bindir), "%s/bin", stage_root);
    if (n < 0 || (size_t)n >= sizeof(stage_bindir)) die("install path is too long");
    n = snprintf(stage_outpath, sizeof(stage_outpath), "%s/%s", stage_bindir, output);
    if (n < 0 || (size_t)n >= sizeof(stage_outpath)) die("install path is too long");
    n = snprintf(stage_mainpath, sizeof(stage_mainpath), "%s/%s", stage_srcdir, main_file);
    if (n < 0 || (size_t)n >= sizeof(stage_mainpath)) die("install path is too long");
    snprintf(srcdir, sizeof(srcdir), "%s/apps/%s/src", g_root, name);
    snprintf(bindir, sizeof(bindir), "%s/apps/bin", g_root);
    snprintf(outpath, sizeof(outpath), "%s/apps/bin/%s", g_root, output);
    snprintf(listdir, sizeof(listdir), "%s/var/bndl/files", g_root);
    snprintf(listpath, sizeof(listpath), "%s/%s", listdir, name);
    if (dir_exists(stage_root)) die("temporary install directory already exists: %s", stage_root);
    if (mkdir_p(stage_srcdir) != 0 || mkdir_p(stage_bindir) != 0) die("cannot create temporary install directories");

    size_t list_cap = (size_t)np * 168 + 200;
    char *list = malloc(list_cap);
    if (!list) die("out of memory");
    for (int i = 0; i < np; i++) {
        char *dest = P("%s/%s", stage_srcdir, pkgs[i].path);
        char dd[400];
        snprintf(dd, sizeof(dd), "%s", dest);
        char *slash = strrchr(dd, '/');
        if (slash) { *slash = 0; if (mkdir_p(dd) != 0) die("cannot create %s", dd); }
        if (write_file(dest, pkgs[i].data, pkgs[i].size) != 0) die("cannot write %s", dest);
    }

    printf("  Building %s\n", main_file);
    int rc = run_cc(stage_srcdir, stage_mainpath, stage_outpath);
    if (rc != 0) {
        remove_staging(stage_root, stage_srcdir, stage_bindir, stage_outpath, pkgs, np);
        fprintf(stderr, "bndl: building %s failed (the compiler exited with %d)\n", name, rc);
        return 1;
    }

    if (db_version(name, cur, sizeof(cur))) remove_listed(name);
    if (mkdir_p(srcdir) != 0 || mkdir_p(bindir) != 0 || mkdir_p(listdir) != 0) die("cannot create the install directories");
    size_t ln = 0;
    for (int i = 0; i < np; i++) {
        char staged[400], dest[400], dd[400];
        snprintf(staged, sizeof(staged), "%s/%s", stage_srcdir, pkgs[i].path);
        snprintf(dest, sizeof(dest), "%s/%s", srcdir, pkgs[i].path);
        snprintf(dd, sizeof(dd), "%s", dest);
        char *slash = strrchr(dd, '/');
        if (slash) { *slash = 0; if (mkdir_p(dd) != 0) die("cannot create %s", dd); }
        if (rename(staged, dest) != 0) die("cannot install %s", dest);
        int wrote = snprintf(list + ln, list_cap - ln, "/apps/%s/src/%s\n", name, pkgs[i].path);
        if (wrote < 0 || (size_t)wrote >= list_cap - ln) die("installed file list is too large");
        ln += (size_t)wrote;
    }
    if (rename(stage_outpath, outpath) != 0) die("cannot install %s", outpath);
    int wrote = snprintf(list + ln, list_cap - ln, "/apps/bin/%s\n", output);
    if (wrote < 0 || (size_t)wrote >= list_cap - ln) die("installed file list is too large");
    ln += (size_t)wrote;
    if (write_file(listpath, list, ln) != 0) die("cannot save the installed file list");
    db_update(name, ver);
    remove_staging(stage_root, stage_srcdir, stage_bindir, stage_outpath, pkgs, np);
    printf("Installed %s %s - start it with: %s\n", name, ver, output);
    return 0;
}

/* ---------------- other commands ---------------- */

static int ci_contains(const char *hay, const char *needle) {
    if (!hay) return 0;
    size_t nl = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < nl && hay[i] && tolower((unsigned char)hay[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return 1;
    }
    return 0;
}

static int cmd_search(const char *term) {
    load_index();
    int shown = 0;
    for (JNode *a = app_list(); a; a = a->next) {
        const char *n = json_str(a, "name"), *c = json_str(a, "category"), *t = json_str(a, "title"), *d = json_str(a, "description");
        if (!n) continue;
        if (term && !(ci_contains(n, term) || ci_contains(c, term) || ci_contains(t, term) || ci_contains(d, term))) continue;
        char iv[24];
        printf("%-14s %-8s %-10s %s%s\n", n, json_str(a, "latest") ? json_str(a, "latest") : "?", c ? c : "", t ? t : "",
               db_version(n, iv, sizeof(iv)) ? "  [installed]" : "");
        shown++;
    }
    if (!shown) printf("nothing found\n");
    return 0;
}

static int cmd_info(const char *name) {
    load_index();
    JNode *a = find_app(name);
    if (!a) { fprintf(stderr, "bndl: no package named '%s'\n", name); return 1; }
    printf("Package:     %s\n", name);
    printf("Title:       %s\n", json_str(a, "title") ? json_str(a, "title") : "");
    printf("Category:    %s\n", json_str(a, "category") ? json_str(a, "category") : "");
    printf("Description: %s\n", json_str(a, "description") ? json_str(a, "description") : "");
    printf("Latest:      %s\n", json_str(a, "latest") ? json_str(a, "latest") : "?");
    JNode *vs = json_get(a, "versions");
    printf("Versions:   ");
    if (vs) for (JNode *v = vs->first; v; v = v->next) printf(" %s", json_str(v, "version") ? json_str(v, "version") : "?");
    printf("\n");
    char iv[24];
    if (db_version(name, iv, sizeof(iv))) printf("Installed:   %s\n", iv);
    return 0;
}

static int cmd_list(void) {
    char *t = db_text();
    if (!t[0]) { printf("no packages installed\n"); return 0; }
    char err[100];
    JNode *idx = load_index_soft(err, sizeof(err));
    g_index = idx;
    for (char *line = t; *line;) {
        char *end = strchr(line, '\n');
        char *next = end ? end + 1 : line + strlen(line);
        if (end) *end = 0;
        char *sp = strchr(line, ' ');
        if (sp) {
            *sp = 0;
            JNode *a = idx ? find_app(line) : 0;
            const char *latest = a ? json_str(a, "latest") : 0;
            printf("%-14s %-8s%s\n", line, sp + 1, latest && strcmp(latest, sp + 1) ? "  (update available)" : "");
        }
        line = next;
    }
    return 0;
}

static int cmd_remove(const char *name) {
    char iv[24];
    if (!valid_name(name) || !db_version(name, iv, sizeof(iv))) { fprintf(stderr, "bndl: '%s' is not installed\n", name); return 1; }
    remove_listed(name);
    db_update(name, 0);
    printf("Removed %s\n", name);
    return 0;
}

static int cmd_upgrade(void) {
    load_index();
    char *t = db_text();
    char names[32][40];
    int n = 0;
    for (char *line = t; *line && n < 32;) {
        char *end = strchr(line, '\n');
        char *next = end ? end + 1 : line + strlen(line);
        if (end) *end = 0;
        char *sp = strchr(line, ' ');
        if (sp) {
            *sp = 0;
            JNode *a = find_app(line);
            const char *latest = a ? json_str(a, "latest") : 0;
            if (latest && strcmp(latest, sp + 1) && strlen(line) < 40) snprintf(names[n++], 40, "%s", line);
        }
        line = next;
    }
    if (!n) { printf("everything is up to date\n"); return 0; }
    int bad = 0;
    for (int i = 0; i < n; i++) if (install_package(names[i]) != 0) bad = 1;
    return bad;
}

static int cmd_repo(const char *url) {
    if (!url) { printf("%s\n", g_repo); return 0; }
    if (!url[0]) die("empty repository");
    if (mkdir_p(P("%s/etc/bndl", g_root)) != 0) die("cannot create %s/etc/bndl", g_root);
    char line[320];
    int n = snprintf(line, sizeof(line), "%s\n", url);
    if (write_file(P("%s/etc/bndl/repo", g_root), line, (size_t)n) != 0) die("cannot save the setting");
    printf("Repository set to %s\n", url);
    return 0;
}

static void usage(void) {
    printf("bndl %s - the BrackOS package manager\n\n", VERSION);
    printf("usage: bndl [--root DIR] [--repo URL] [--cc PATH] COMMAND\n\n");
    printf("  update             fetch the list of packages\n");
    printf("  search [TEXT]      list available packages\n");
    printf("  info NAME          show a package\n");
    printf("  install NAME[=VER] download, check, build and install a package\n");
    printf("  remove NAME        uninstall a package\n");
    printf("  upgrade            install newer versions of installed packages\n");
    printf("  list               show installed packages\n");
    printf("  repo [URL]         show or set where packages come from\n");
    printf("\nrepository: %s\n", g_repo);
}

int main(int argc, char **argv) {
    const char *repo_override = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] == '-'; i++) {
        if (!strcmp(argv[i], "--root") && i + 1 < argc) g_root = argv[++i];
        else if (!strcmp(argv[i], "--repo") && i + 1 < argc) repo_override = argv[++i];
        else if (!strcmp(argv[i], "--cc") && i + 1 < argc) g_cc = argv[++i];
        else die("unknown option %s", argv[i]);
    }
    load_repo(repo_override);
    if (i >= argc || !strcmp(argv[i], "help") || !strcmp(argv[i], "--help")) { usage(); return i >= argc ? 1 : 0; }
    const char *cmd = argv[i];
    const char *arg = i + 1 < argc ? argv[i + 1] : 0;
    if (!strcmp(cmd, "update")) return cmd_update();
    if (!strcmp(cmd, "search")) return cmd_search(arg);
    if (!strcmp(cmd, "info")) { if (!arg) die("usage: bndl info NAME"); return cmd_info(arg); }
    if (!strcmp(cmd, "install")) {
        if (!arg) die("usage: bndl install NAME");
        int bad = 0;
        for (int k = i + 1; k < argc; k++) if (install_package(argv[k]) != 0) bad = 1;
        return bad;
    }
    if (!strcmp(cmd, "remove")) {
        if (!arg) die("usage: bndl remove NAME");
        int bad = 0;
        for (int k = i + 1; k < argc; k++) if (cmd_remove(argv[k]) != 0) bad = 1;
        return bad;
    }
    if (!strcmp(cmd, "upgrade")) return cmd_upgrade();
    if (!strcmp(cmd, "list")) return cmd_list();
    if (!strcmp(cmd, "repo")) return cmd_repo(arg);
    die("unknown command '%s' (try: bndl help)", cmd);
    return 1;
}
