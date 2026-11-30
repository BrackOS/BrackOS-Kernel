/* brkf - copy files in and out of a BRKF image without mounting it.
 * Works the same on Linux, macOS and Windows.
 *   brkf image info
 *   brkf image ls [path]        brkf image tree [path]
 *   brkf image cat path         brkf image put localfile path
 *   brkf image get path localfile
 *   brkf image mkdir path       brkf image rm path        brkf image rmdir path
 *   brkf image mv old new       brkf image ln -s target path
 */
#include "hostio.h"

static brkf_t *fs;

static int fail(const char *what, int err) {
    fprintf(stderr, "brkf: %s: %s\n", what, brkf_strerror(err));
    return 1;
}

static void list_dir(uint32_t dir, const char *prefix, int recurse, int depth) {
    uint64_t pos = 0; brkf_dirent_t e;
    while (brkf_readdir(fs, dir, &pos, &e) == 1) {
        if (!strcmp(e.name, ".") || !strcmp(e.name, "..")) continue;
        brkf_stat_t st; brkf_getattr(fs, e.ino, &st);
        if (recurse) {
            for (int i = 0; i < depth; i++) printf("  ");
            printf("%s%s\n", e.name, e.type == BRKF_FT_DIR ? "/" : "");
            if (e.type == BRKF_FT_DIR && depth < 32) list_dir(e.ino, prefix, 1, depth + 1);
        } else {
            printf("%c%04o %5u %10llu  %s%s\n", e.type == BRKF_FT_DIR ? 'd' : e.type == BRKF_FT_LNK ? 'l' : '-',
                   st.mode & 07777, st.uid, (unsigned long long)st.size, e.name, e.type == BRKF_FT_DIR ? "/" : "");
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: brkf image {info|ls|tree|cat|put|get|mkdir|rm|rmdir|mv|ln} ...\n");
        return 2;
    }
    const char *cmd = argv[2];
    int writes = strcmp(cmd, "ls") && strcmp(cmd, "tree") && strcmp(cmd, "cat") && strcmp(cmd, "get") && strcmp(cmd, "info");
    hostdisk_t d; brkf_io_t io;
    if (host_open(&d, &io, argv[1], writes) != 0) return 1;
    int r = writes ? brkf_mount(&fs, &io) : brkf_mount_ro(&fs, &io);
    if (r != 0) { fclose(d.f); return fail("mount", r); }

    int rc = 0;
    uint32_t ino, dir; char name[BRKF_NAME_MAX + 1];

    if (!strcmp(cmd, "info")) {
        brkf_statfs_t s; brkf_statfs(fs, &s);
        printf("label: %s\nblocks: %llu (%llu free)\ninodes: %u (%u free)\n", s.label,
               (unsigned long long)s.block_count, (unsigned long long)s.free_blocks, s.inode_count, s.free_inodes);
    } else if (!strcmp(cmd, "ls") || !strcmp(cmd, "tree")) {
        const char *p = argc > 3 ? argv[3] : "/";
        if ((r = brkf_resolve(fs, BRKF_ROOT_INO, p, 1, &ino)) != 0) rc = fail(p, r);
        else list_dir(ino, p, !strcmp(cmd, "tree"), 0);
    } else if (!strcmp(cmd, "cat") && argc > 3) {
        static uint8_t buf[65536]; uint64_t off = 0; int64_t n;
        if ((r = brkf_resolve(fs, BRKF_ROOT_INO, argv[3], 1, &ino)) != 0) rc = fail(argv[3], r);
        else while ((n = brkf_read(fs, ino, off, buf, sizeof buf)) > 0) { fwrite(buf, 1, (size_t)n, stdout); off += (uint64_t)n; }
    } else if (!strcmp(cmd, "get") && argc > 4) {
        static uint8_t buf[65536]; uint64_t off = 0; int64_t n;
        FILE *out = fopen(argv[4], "wb");
        if (!out) rc = fail(argv[4], BRKF_EIO);
        else if ((r = brkf_resolve(fs, BRKF_ROOT_INO, argv[3], 1, &ino)) != 0) rc = fail(argv[3], r);
        else { while ((n = brkf_read(fs, ino, off, buf, sizeof buf)) > 0) { fwrite(buf, 1, (size_t)n, out); off += (uint64_t)n; } }
        if (out) fclose(out);
    } else if (!strcmp(cmd, "put") && argc > 4) {
        FILE *in = fopen(argv[3], "rb");
        if (!in) rc = fail(argv[3], BRKF_ENOENT);
        else if ((r = brkf_resolve_parent(fs, BRKF_ROOT_INO, argv[4], &dir, name)) != 0) rc = fail(argv[4], r);
        else {
            r = brkf_lookup(fs, dir, name, &ino);
            if (r == BRKF_ENOENT) r = brkf_create(fs, dir, name, 0644, 0, 0, &ino);
            else if (r == 0) r = brkf_truncate(fs, ino, 0);
            if (r != 0) rc = fail(argv[4], r);
            else {
                static uint8_t buf[65536]; uint64_t off = 0; size_t n;
                while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
                    int64_t w = brkf_write(fs, ino, off, buf, n);
                    if (w != (int64_t)n) { rc = fail(argv[4], w < 0 ? (int)w : BRKF_EIO); break; }
                    off += n;
                }
            }
        }
        if (in) fclose(in);
    } else if (!strcmp(cmd, "mkdir") && argc > 3) {
        if ((r = brkf_resolve_parent(fs, BRKF_ROOT_INO, argv[3], &dir, name)) != 0 ||
            (r = brkf_mkdir(fs, dir, name, 0755, 0, 0, NULL)) != 0) rc = fail(argv[3], r);
    } else if ((!strcmp(cmd, "rm") || !strcmp(cmd, "rmdir")) && argc > 3) {
        if ((r = brkf_resolve_parent(fs, BRKF_ROOT_INO, argv[3], &dir, name)) != 0) rc = fail(argv[3], r);
        else if ((r = cmd[2] == 'd' ? brkf_rmdir(fs, dir, name) : brkf_unlink(fs, dir, name)) != 0) rc = fail(argv[3], r);
    } else if (!strcmp(cmd, "mv") && argc > 4) {
        uint32_t d2; char n2[BRKF_NAME_MAX + 1];
        if ((r = brkf_resolve_parent(fs, BRKF_ROOT_INO, argv[3], &dir, name)) != 0 ||
            (r = brkf_resolve_parent(fs, BRKF_ROOT_INO, argv[4], &d2, n2)) != 0 ||
            (r = brkf_rename(fs, dir, name, d2, n2)) != 0) rc = fail("mv", r);
    } else if (!strcmp(cmd, "ln") && argc > 5 && !strcmp(argv[3], "-s")) {
        if ((r = brkf_resolve_parent(fs, BRKF_ROOT_INO, argv[5], &dir, name)) != 0 ||
            (r = brkf_symlink(fs, dir, name, argv[4], 0, 0, NULL)) != 0) rc = fail(argv[5], r);
    } else {
        fprintf(stderr, "brkf: unknown or incomplete command '%s'\n", cmd);
        rc = 2;
    }

    brkf_unmount(fs);
    fclose(d.f);
    return rc;
}
