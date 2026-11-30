/* Platform layer for building and testing bcc on a Unix host. */
#define _GNU_SOURCE
#include "bcc.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

void *os_alloc(size_t n) { return calloc(1, n ? n : 1); }

char *os_read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    for (;;) {
        size_t r = fread(buf + n, 1, cap - n - 1, f);
        n += r;
        if (r == 0) break;
        if (n + 1 >= cap) { cap *= 2; buf = realloc(buf, cap); }
    }
    fclose(f);
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

int os_write_file(const char *path, const void *d, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (fwrite(d, 1, n, f) != n) { fclose(f); return -1; }
    fclose(f);
    chmod(path, 0755);
    return 0;
}

void os_write_err(const char *s, size_t n) { if (write(2, s, n) < 0) { } }
void os_exit(int code) { exit(code); }

int bcc_main(int argc, char **argv);
int main(int argc, char **argv) { return bcc_main(argc, argv); }
