/* mkfs.brkf - create a BRKF filesystem in an image file or on a device.
 *   mkfs.brkf [-L label] [-N inodes] [-s size] image
 * With -s (for example 64M or 1G) the image file is created or resized first. */
#include "hostio.h"

static uint64_t parse_size(const char *s) {
    char *end;
    double v = strtod(s, &end);
    uint64_t mul = 1;
    if (*end == 'k' || *end == 'K') mul = 1024ULL;
    else if (*end == 'm' || *end == 'M') mul = 1024ULL * 1024;
    else if (*end == 'g' || *end == 'G') mul = 1024ULL * 1024 * 1024;
    else if (*end == 't' || *end == 'T') mul = 1024ULL * 1024 * 1024 * 1024;
    return (uint64_t)(v * (double)mul);
}

int main(int argc, char **argv) {
    const char *label = "";
    uint32_t inodes = 0;
    uint64_t size = 0;
    const char *path = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-L") && i + 1 < argc) label = argv[++i];
        else if (!strcmp(argv[i], "-N") && i + 1 < argc) inodes = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) size = parse_size(argv[++i]);
        else if (argv[i][0] != '-') path = argv[i];
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    if (!path) {
        fprintf(stderr, "usage: mkfs.brkf [-L label] [-N inodes] [-s size] image-or-device\n");
        return 2;
    }

    if (size) {                                   /* make (or extend) a sparse image file */
        FILE *f = fopen(path, "ab");
        if (!f) { fprintf(stderr, "cannot create %s\n", path); return 1; }
        fclose(f);
        f = fopen(path, "r+b");
        if (!f) return 1;
        seek64(f, size - 1);
        fputc(0, f);
        fclose(f);
    }

    hostdisk_t d; brkf_io_t io;
    if (host_open(&d, &io, path, 1) != 0) return 1;
    if (d.blocks < 64) { fprintf(stderr, "%s is too small (needs at least 256 KB)\n", path); return 1; }

    uint8_t uuid[16];
    srand((unsigned)time(NULL) ^ (unsigned)(uintptr_t)&d);
    for (int i = 0; i < 16; i++) uuid[i] = (uint8_t)(rand() >> 3);
    uuid[6] = (uint8_t)((uuid[6] & 0x0F) | 0x40);       /* version 4 style */
    uuid[8] = (uint8_t)((uuid[8] & 0x3F) | 0x80);

    int r = brkf_mkfs(&io, d.blocks, label, inodes, uuid);
    fclose(d.f);
    if (r != 0) { fprintf(stderr, "mkfs.brkf: %s\n", brkf_strerror(r)); return 1; }
    printf("BRKF volume created on %s: %llu blocks (%llu MB)\n", path,
           (unsigned long long)d.blocks, (unsigned long long)(d.blocks * 4096 / (1024 * 1024)));
    return 0;
}
