/* bndl-index - checks a bndl package repository and writes its index.json.
 *
 *   bndl-index REPO_DIR            validate every package, then rewrite REPO_DIR/index.json
 *   bndl-index --check REPO_DIR    validate, and fail if index.json is not up to date (for CI)
 *
 * Layout:  REPO_DIR/<category>/<name>/<version>/manifest.json  (+ the source files)
 * The index lists every file of every version with its size and SHA-256, so authors only write
 * the manifest and their sources. Build with:  gcc -O1 -o tools/bndl-index tools/bndl-index.c
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <ctype.h>
#define CRYPTO_NO_STRING_H
#include "../src/net/crypto.c"
#include "../bndl/json.c"
#include "../bndl/valid.c"

#define MAX_FILE (4L * 1024 * 1024)
#define MAX_FILES 64

static int errors;

static void problem(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "bndl-index: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    errors++;
}

/* ---- growing text buffer ---- */
typedef struct { char *p; size_t n, cap; } Out;
static void out_put(Out *o, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int w = vsnprintf(o->p ? o->p + o->n : 0, o->cap - o->n, fmt, ap);
        va_end(ap);
        if (w >= 0 && o->n + (size_t)w < o->cap) { o->n += (size_t)w; return; }
        o->cap = o->cap ? o->cap * 2 : 4096;
        o->p = realloc(o->p, o->cap);
    }
}
static void out_str(Out *o, const char *s) {
    out_put(o, "\"");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') out_put(o, "\\%c", c);
        else if (c < 32) out_put(o, "\\u%04x", c);
        else out_put(o, "%c", c);
    }
    out_put(o, "\"");
}

/* ---- directories ---- */
static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static int is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static int is_reg(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }

static char **list_dir(const char *path, int *count) {
    DIR *d = opendir(path);
    char **names = 0;
    int n = 0;
    *count = 0;
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        names = realloc(names, sizeof(char *) * (size_t)(n + 1));
        names[n++] = strdup(e->d_name);
    }
    closedir(d);
    if (n) qsort(names, (size_t)n, sizeof(char *), cmp_str);
    *count = n;
    return names;
}

static void collect(const char *base, const char *rel, char ***files, int *nf, int depth) {
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s%s%s", base, rel[0] ? "/" : "", rel);
    int n;
    char **names = list_dir(dir, &n);
    for (int i = 0; i < n; i++) {
        char r[512], full[1024];
        snprintf(r, sizeof(r), "%s%s%s", rel, rel[0] ? "/" : "", names[i]);
        snprintf(full, sizeof(full), "%s/%s", base, r);
        if (is_dir(full)) { if (depth < 4) collect(base, r, files, nf, depth + 1); else problem("%s: folders nested too deeply", full); }
        else if (is_reg(full)) { *files = realloc(*files, sizeof(char *) * (size_t)(*nf + 1)); (*files)[(*nf)++] = strdup(r); }
    }
}

static int file_order(const void *a, const void *b) {
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    int mx = !strcmp(x, "manifest.json"), my = !strcmp(y, "manifest.json");
    if (mx != my) return my - mx;                              /* manifest first */
    return strcmp(x, y);
}

static char *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    for (;;) {
        if (n + 1 >= cap) { cap *= 2; buf = realloc(buf, cap); }
        size_t r = fread(buf + n, 1, cap - n - 1, f);
        if (r == 0) break;
        n += r;
    }
    fclose(f);
    buf[n] = 0;
    *len = n;
    return buf;
}

/* ---- versions ---- */
static int ver_cmp(const char *a, const char *b) {
    while (*a || *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            long x = strtol(a, (char **)&a, 10), y = strtol(b, (char **)&b, 10);
            if (x != y) return x < y ? -1 : 1;
        } else {
            if (*a != *b) return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
            if (*a) a++;
            if (*b) b++;
        }
    }
    return 0;
}
static int ver_order(const void *a, const void *b) { return ver_cmp(*(char *const *)a, *(char *const *)b); }

static const char *short_string(const JNode *m, const char *key, size_t max, const char *where, int required) {
    const char *s = json_str(m, key);
    if (!s) { if (required) problem("%s: manifest needs a \"%s\" string", where, key); return 0; }
    if (strlen(s) > max || (required && !s[0])) { problem("%s: \"%s\" must be 1-%zu characters", where, key, max); return 0; }
    return s;
}

/* Describes one version into o. Returns the manifest (for the title and description) or NULL. */
static JNode *do_version(const char *repo, const char *cat, const char *app, const char *ver, Out *o) {
    char where[600], vdir[1024];
    snprintf(where, sizeof(where), "%s/%s/%s", cat, app, ver);
    snprintf(vdir, sizeof(vdir), "%s/%s", repo, where);
    if (!valid_version(ver)) { problem("%s: not a valid version folder name", where); return 0; }

    char **files = 0;
    int nf = 0;
    collect(vdir, "", &files, &nf, 0);
    if (nf > MAX_FILES) problem("%s: more than %d files", where, MAX_FILES);
    qsort(files, (size_t)nf, sizeof(char *), file_order);
    if (nf == 0 || strcmp(files[0], "manifest.json")) { problem("%s: manifest.json is missing", where); return 0; }

    char mpath[1100];
    snprintf(mpath, sizeof(mpath), "%s/manifest.json", vdir);
    size_t mlen;
    char *mtext = slurp(mpath, &mlen);
    char err[100];
    JNode *m = mtext ? json_parse(mtext, err, sizeof(err)) : 0;
    if (!m) { problem("%s/manifest.json: %s", where, mtext ? err : "cannot read"); return 0; }

    int before = errors;
    if (json_num(m, "format", 0) != 1) problem("%s: manifest \"format\" must be 1", where);
    const char *mname = short_string(m, "name", 32, where, 1), *mver = short_string(m, "version", 16, where, 1),
               *mcat = short_string(m, "category", 32, where, 1);
    short_string(m, "title", 60, where, 1);
    short_string(m, "description", 200, where, 1);
    short_string(m, "author", 60, where, 0);
    short_string(m, "license", 40, where, 0);
    if (mname && (strcmp(mname, app) || !valid_name(mname))) problem("%s: \"name\" must be \"%s\" (the folder name) in lower case", where, app);
    if (mver && strcmp(mver, ver)) problem("%s: \"version\" must be \"%s\" (the folder name)", where, ver);
    if (mcat && strcmp(mcat, cat)) problem("%s: \"category\" must be \"%s\" (the folder name)", where, cat);
    const char *mainf = json_str(m, "main"), *outn = json_str(m, "output");
    if (!mainf || !valid_path(mainf)) problem("%s: manifest needs a valid \"main\" source file", where);
    else {
        int found = 0;
        for (int i = 0; i < nf; i++) if (!strcmp(files[i], mainf)) found = 1;
        if (!found) problem("%s: main file '%s' does not exist", where, mainf);
    }
    if (outn && !valid_name(outn)) problem("%s: \"output\" is not a valid program name", where);
    if (errors != before) return 0;

    out_put(o, "        { \"version\": ");
    out_str(o, ver);
    out_put(o, ", \"dir\": ");
    out_str(o, where);
    out_put(o, ",\n          \"files\": [\n");
    for (int i = 0; i < nf; i++) {
        char fp[1200];
        snprintf(fp, sizeof(fp), "%s/%s", vdir, files[i]);
        size_t len;
        char *data = slurp(fp, &len);
        if (!data) { problem("%s/%s: cannot read", where, files[i]); continue; }
        if (!valid_path(files[i])) problem("%s/%s: file names may only use letters, digits, '.', '_' and '-'", where, files[i]);
        if ((long)len > MAX_FILE) problem("%s/%s: larger than 4 MB", where, files[i]);
        uint8_t h[32];
        sha256(data, len, h);
        out_put(o, "            { \"path\": ");
        out_str(o, files[i]);
        out_put(o, ", \"size\": %zu, \"sha256\": \"", len);
        for (int k = 0; k < 32; k++) out_put(o, "%02x", h[k]);
        out_put(o, "\" }%s\n", i + 1 < nf ? "," : "");
        free(data);
    }
    out_put(o, "          ] }");
    return m;
}

static void generate(const char *repo, Out *o) {
    int nc;
    char **cats = list_dir(repo, &nc);
    int first_app = 1;
    out_put(o, "{\n  \"format\": 1,\n  \"apps\": [\n");
    for (int c = 0; c < nc; c++) {
        char cpath[1024];
        snprintf(cpath, sizeof(cpath), "%s/%s", repo, cats[c]);
        if (!is_dir(cpath)) continue;                                   /* README and friends */
        if (!valid_name(cats[c])) { problem("%s: category folders use lower case letters, digits, '-' and '_'", cats[c]); continue; }
        int na;
        char **apps = list_dir(cpath, &na);
        for (int a = 0; a < na; a++) {
            char apath[1100];
            snprintf(apath, sizeof(apath), "%s/%s", cpath, apps[a]);
            if (!is_dir(apath)) {
                if (!strcmp(apps[a], "README.md")) continue;
                problem("%s/%s: only package folders belong in a category", cats[c], apps[a]);
                continue;
            }
            if (!valid_name(apps[a])) { problem("%s/%s: package folders use lower case letters, digits, '-' and '_'", cats[c], apps[a]); continue; }
            int nv;
            char **vers = list_dir(apath, &nv);
            if (nv == 0) { problem("%s/%s: no version folder", cats[c], apps[a]); continue; }
            qsort(vers, (size_t)nv, sizeof(char *), ver_order);

            Out vo = {0};
            JNode *latest = 0;
            int good = 0;
            for (int v = 0; v < nv; v++) {
                char vpath[1200];
                snprintf(vpath, sizeof(vpath), "%s/%s", apath, vers[v]);
                if (!is_dir(vpath)) {
                    if (!strcmp(vers[v], "README.md")) continue;
                    problem("%s/%s/%s: unexpected file next to the version folders", cats[c], apps[a], vers[v]);
                    continue;
                }
                Out one = {0};
                JNode *m = do_version(repo, cats[c], apps[a], vers[v], &one);
                if (!m) continue;
                out_put(&vo, "%s%s", good ? ",\n" : "", one.p);
                latest = m;
                good++;
            }
            if (!good) continue;
            out_put(o, "%s    {\n      \"name\": ", first_app ? "" : ",\n");
            first_app = 0;
            out_str(o, apps[a]);
            out_put(o, ",\n      \"category\": ");
            out_str(o, cats[c]);
            out_put(o, ",\n      \"title\": ");
            out_str(o, json_str(latest, "title"));
            out_put(o, ",\n      \"description\": ");
            out_str(o, json_str(latest, "description"));
            out_put(o, ",\n      \"latest\": ");
            out_str(o, json_str(latest, "version"));
            out_put(o, ",\n      \"versions\": [\n%s\n      ]\n    }", vo.p);
        }
    }
    out_put(o, "\n  ]\n}\n");
}

int main(int argc, char **argv) {
    int check = 0, i = 1;
    if (i < argc && !strcmp(argv[i], "--check")) { check = 1; i++; }
    if (i + 1 != argc) { fprintf(stderr, "usage: bndl-index [--check] REPO_DIR\n"); return 2; }
    const char *repo = argv[i];
    if (!is_dir(repo)) { fprintf(stderr, "bndl-index: %s is not a folder\n", repo); return 2; }

    Out o = {0};
    generate(repo, &o);
    if (errors) { fprintf(stderr, "bndl-index: %d problem(s); index.json not written\n", errors); return 1; }

    char path[1100];
    snprintf(path, sizeof(path), "%s/index.json", repo);
    size_t oldlen = 0;
    char *old = slurp(path, &oldlen);
    int same = old && oldlen == o.n && !memcmp(old, o.p, o.n);
    if (check) {
        if (!same) { fprintf(stderr, "bndl-index: index.json is out of date - run tools/bndl-index %s and commit the result\n", repo); return 1; }
        printf("index.json is up to date\n");
        return 0;
    }
    if (same) { printf("index.json is already up to date\n"); return 0; }
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(o.p, 1, o.n, f) != o.n) { fprintf(stderr, "bndl-index: cannot write %s\n", path); return 1; }
    fclose(f);
    printf("wrote %s\n", path);
    return 0;
}
