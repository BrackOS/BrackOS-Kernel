/* File- or device-backed BRKF block I/O for the command line tools
 * (Linux, macOS, Windows). Part of the BRKF host tools. */
#ifndef HOSTIO_H
#define HOSTIO_H

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include "../brkf/brkf.h"

#ifdef _WIN32
#define seek64(f, off) _fseeki64((f), (__int64)(off), SEEK_SET)
#define seek_end64(f)  _fseeki64((f), 0, SEEK_END)
#define tell64(f)      ((uint64_t)_ftelli64(f))
#else
#define _FILE_OFFSET_BITS 64
#define seek64(f, off) fseeko((f), (off_t)(off), SEEK_SET)
#define seek_end64(f)  fseeko((f), 0, SEEK_END)
#define tell64(f)      ((uint64_t)ftello(f))
#endif

typedef struct { FILE *f; uint64_t blocks; } hostdisk_t;

static int host_read(void *c, uint64_t b, void *buf) {
    hostdisk_t *d = (hostdisk_t *)c;
    if (seek64(d->f, b * BRKF_BLOCK_SIZE) != 0) return -1;
    return fread(buf, 1, BRKF_BLOCK_SIZE, d->f) == BRKF_BLOCK_SIZE ? 0 : -1;
}
static int host_write(void *c, uint64_t b, const void *buf) {
    hostdisk_t *d = (hostdisk_t *)c;
    if (seek64(d->f, b * BRKF_BLOCK_SIZE) != 0) return -1;
    return fwrite(buf, 1, BRKF_BLOCK_SIZE, d->f) == BRKF_BLOCK_SIZE ? 0 : -1;
}
static void *host_alloc(void *c, size_t n) { (void)c; return malloc(n); }
static void host_release(void *c, void *p) { (void)c; free(p); }
static uint64_t host_now(void *c) { (void)c; return (uint64_t)time(NULL) * 1000000000ULL; }

/* Open an image file or block device. Returns 0 or -1 (message printed). */
static int host_open(hostdisk_t *d, brkf_io_t *io, const char *path, int writable) {
    d->f = fopen(path, writable ? "r+b" : "rb");
    if (!d->f) { fprintf(stderr, "cannot open %s\n", path); return -1; }
    seek_end64(d->f);
    d->blocks = tell64(d->f) / BRKF_BLOCK_SIZE;
    io->read_block = host_read;
    io->write_block = host_write;
    io->alloc = host_alloc;
    io->release = host_release;
    io->now_ns = host_now;
    io->ctx = d;
    return 0;
}

static const char *brkf_strerror(int err) {
    switch (err) {
        case BRKF_ENOENT: return "no such file or directory";
        case BRKF_EEXIST: return "already exists";
        case BRKF_ENOTDIR: return "not a directory";
        case BRKF_EISDIR: return "is a directory";
        case BRKF_ENOSPC: return "no space left on the volume";
        case BRKF_ENOTEMPTY: return "directory not empty";
        case BRKF_ENAMETOOLONG: return "name too long";
        case BRKF_EINVAL: return "invalid argument (or not a BRKF volume)";
        case BRKF_EUCLEAN: return "filesystem structure is damaged (run fsck.brkf)";
        case BRKF_EIO: return "I/O error";
        case BRKF_EROFS: return "read-only volume";
        case BRKF_ELOOP: return "too many symbolic links";
        case BRKF_ENOMEM: return "out of memory";
        default: return "error";
    }
}

#endif
