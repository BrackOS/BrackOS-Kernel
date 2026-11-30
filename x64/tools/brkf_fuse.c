/* mount.brkf - mount a BRKF image or partition on Linux (and FreeBSD, or macOS
 * with macFUSE) using FUSE 3. The filesystem code is the same BRKF core that
 * runs inside BrackOS.
 *
 *   make -C tools mount.brkf         (needs libfuse3-dev and pkg-config)
 *   mount.brkf disk.img /mnt/brkf     [-f foreground] [-o ro]
 *   fusermount3 -u /mnt/brkf          (unmounts and marks the volume clean)
 *
 * NOT YET COMPILED OR TESTED: this file was written against the libfuse 3 low-level
 * API but the machine it was written on had no FUSE headers. Expect to fix a typo
 * or two on the first build. The core library underneath is tested.
 */
#define FUSE_USE_VERSION 31
#include <fuse3/fuse_lowlevel.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include "hostio.h"

static brkf_t *g_fs;

static void fill_stat(const brkf_stat_t *s, struct stat *st) {
    memset(st, 0, sizeof(*st));
    st->st_ino = s->ino;
    st->st_mode = s->mode;
    st->st_nlink = s->nlink;
    st->st_uid = s->uid;
    st->st_gid = s->gid;
    st->st_size = (off_t)s->size;
    st->st_blocks = (blkcnt_t)(s->blocks * (BRKF_BLOCK_SIZE / 512));
    st->st_blksize = BRKF_BLOCK_SIZE;
    st->st_atim.tv_sec = (time_t)(s->atime_ns / 1000000000ULL); st->st_atim.tv_nsec = (long)(s->atime_ns % 1000000000ULL);
    st->st_mtim.tv_sec = (time_t)(s->mtime_ns / 1000000000ULL); st->st_mtim.tv_nsec = (long)(s->mtime_ns % 1000000000ULL);
    st->st_ctim.tv_sec = (time_t)(s->ctime_ns / 1000000000ULL); st->st_ctim.tv_nsec = (long)(s->ctime_ns % 1000000000ULL);
}

static int reply_entry(fuse_req_t req, uint32_t ino) {
    brkf_stat_t s;
    int r = brkf_getattr(g_fs, ino, &s);
    if (r != 0) return fuse_reply_err(req, -r);
    struct fuse_entry_param e;
    memset(&e, 0, sizeof(e));
    e.ino = ino;
    e.attr_timeout = 1.0;
    e.entry_timeout = 1.0;
    fill_stat(&s, &e.attr);
    return fuse_reply_entry(req, &e);
}

static void op_lookup(fuse_req_t req, fuse_ino_t parent, const char *name) {
    uint32_t ino;
    int r = brkf_lookup(g_fs, (uint32_t)parent, name, &ino);
    if (r != 0) { fuse_reply_err(req, -r); return; }          /* ENOENT is cached by the kernel as a negative entry */
    reply_entry(req, ino);
}

static void op_forget(fuse_req_t req, fuse_ino_t ino, uint64_t nlookup) { (void)ino; (void)nlookup; fuse_reply_none(req); }

static void op_getattr(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi) {
    (void)fi;
    brkf_stat_t s;
    int r = brkf_getattr(g_fs, (uint32_t)ino, &s);
    if (r != 0) { fuse_reply_err(req, -r); return; }
    struct stat st;
    fill_stat(&s, &st);
    fuse_reply_attr(req, &st, 1.0);
}

static void op_setattr(fuse_req_t req, fuse_ino_t ino, struct stat *attr, int to_set, struct fuse_file_info *fi) {
    (void)fi;
    int r = 0;
    if (to_set & FUSE_SET_ATTR_SIZE) r = brkf_truncate(g_fs, (uint32_t)ino, (uint64_t)attr->st_size);
    if (r == 0) {
        brkf_stat_t in; memset(&in, 0, sizeof(in));
        uint32_t valid = 0;
        if (to_set & FUSE_SET_ATTR_MODE) { in.mode = attr->st_mode; valid |= BRKF_SET_MODE; }
        if (to_set & FUSE_SET_ATTR_UID)  { in.uid = attr->st_uid;   valid |= BRKF_SET_UID; }
        if (to_set & FUSE_SET_ATTR_GID)  { in.gid = attr->st_gid;   valid |= BRKF_SET_GID; }
        uint64_t now = host_now(NULL);
        if (to_set & FUSE_SET_ATTR_ATIME)     { in.atime_ns = (uint64_t)attr->st_atim.tv_sec * 1000000000ULL + (uint64_t)attr->st_atim.tv_nsec; valid |= BRKF_SET_ATIME; }
        if (to_set & FUSE_SET_ATTR_ATIME_NOW) { in.atime_ns = now; valid |= BRKF_SET_ATIME; }
        if (to_set & FUSE_SET_ATTR_MTIME)     { in.mtime_ns = (uint64_t)attr->st_mtim.tv_sec * 1000000000ULL + (uint64_t)attr->st_mtim.tv_nsec; valid |= BRKF_SET_MTIME; }
        if (to_set & FUSE_SET_ATTR_MTIME_NOW) { in.mtime_ns = now; valid |= BRKF_SET_MTIME; }
        if (valid) r = brkf_setattr(g_fs, (uint32_t)ino, &in, valid);
    }
    if (r != 0) { fuse_reply_err(req, -r); return; }
    op_getattr(req, ino, NULL);
}

static void op_readlink(fuse_req_t req, fuse_ino_t ino) {
    char buf[BRKF_SYMLINK_MAX + 1];
    int n = brkf_readlink(g_fs, (uint32_t)ino, buf, BRKF_SYMLINK_MAX);
    if (n < 0) { fuse_reply_err(req, -n); return; }
    buf[n] = '\0';
    fuse_reply_readlink(req, buf);
}

static void op_mknod(fuse_req_t req, fuse_ino_t parent, const char *name, mode_t mode, dev_t rdev) {
    (void)rdev;
    if (!S_ISREG(mode)) { fuse_reply_err(req, EPERM); return; }          /* only regular files */
    const struct fuse_ctx *c = fuse_req_ctx(req);
    uint32_t ino;
    int r = brkf_create(g_fs, (uint32_t)parent, name, (uint16_t)(mode & 07777), c->uid, c->gid, &ino);
    if (r != 0) fuse_reply_err(req, -r); else reply_entry(req, ino);
}

static void op_mkdir(fuse_req_t req, fuse_ino_t parent, const char *name, mode_t mode) {
    const struct fuse_ctx *c = fuse_req_ctx(req);
    uint32_t ino;
    int r = brkf_mkdir(g_fs, (uint32_t)parent, name, (uint16_t)(mode & 07777), c->uid, c->gid, &ino);
    if (r != 0) fuse_reply_err(req, -r); else reply_entry(req, ino);
}

static void op_unlink(fuse_req_t req, fuse_ino_t parent, const char *name) { fuse_reply_err(req, -brkf_unlink(g_fs, (uint32_t)parent, name)); }
static void op_rmdir(fuse_req_t req, fuse_ino_t parent, const char *name)  { fuse_reply_err(req, -brkf_rmdir(g_fs, (uint32_t)parent, name)); }

static void op_symlink(fuse_req_t req, const char *link, fuse_ino_t parent, const char *name) {
    const struct fuse_ctx *c = fuse_req_ctx(req);
    uint32_t ino;
    int r = brkf_symlink(g_fs, (uint32_t)parent, name, link, c->uid, c->gid, &ino);
    if (r != 0) fuse_reply_err(req, -r); else reply_entry(req, ino);
}

static void op_rename(fuse_req_t req, fuse_ino_t parent, const char *name, fuse_ino_t newparent, const char *newname, unsigned int flags) {
    if (flags) { fuse_reply_err(req, EINVAL); return; }                  /* RENAME_EXCHANGE and friends: not in v1 */
    fuse_reply_err(req, -brkf_rename(g_fs, (uint32_t)parent, name, (uint32_t)newparent, newname));
}

static void op_link(fuse_req_t req, fuse_ino_t ino, fuse_ino_t newparent, const char *newname) {
    int r = brkf_link(g_fs, (uint32_t)newparent, newname, (uint32_t)ino);
    if (r != 0) fuse_reply_err(req, -r); else reply_entry(req, (uint32_t)ino);
}

static void op_open(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi) {
    brkf_stat_t s;
    int r = brkf_getattr(g_fs, (uint32_t)ino, &s);
    if (r != 0) { fuse_reply_err(req, -r); return; }
    if (BRKF_S_ISDIR(s.mode)) { fuse_reply_err(req, EISDIR); return; }
    fuse_reply_open(req, fi);
}

static void op_create(fuse_req_t req, fuse_ino_t parent, const char *name, mode_t mode, struct fuse_file_info *fi) {
    const struct fuse_ctx *c = fuse_req_ctx(req);
    uint32_t ino;
    int r = brkf_create(g_fs, (uint32_t)parent, name, (uint16_t)(mode & 07777), c->uid, c->gid, &ino);
    if (r != 0) { fuse_reply_err(req, -r); return; }
    brkf_stat_t s; brkf_getattr(g_fs, ino, &s);
    struct fuse_entry_param e; memset(&e, 0, sizeof(e));
    e.ino = ino; e.attr_timeout = 1.0; e.entry_timeout = 1.0;
    fill_stat(&s, &e.attr);
    fuse_reply_create(req, &e, fi);
}

static void op_read(fuse_req_t req, fuse_ino_t ino, size_t size, off_t off, struct fuse_file_info *fi) {
    (void)fi;
    char *buf = (char *)malloc(size ? size : 1);
    if (!buf) { fuse_reply_err(req, ENOMEM); return; }
    int64_t n = brkf_read(g_fs, (uint32_t)ino, (uint64_t)off, buf, size);
    if (n < 0) fuse_reply_err(req, (int)-n); else fuse_reply_buf(req, buf, (size_t)n);
    free(buf);
}

static void op_write(fuse_req_t req, fuse_ino_t ino, const char *buf, size_t size, off_t off, struct fuse_file_info *fi) {
    (void)fi;
    int64_t n = brkf_write(g_fs, (uint32_t)ino, (uint64_t)off, buf, size);
    if (n < 0) fuse_reply_err(req, (int)-n); else fuse_reply_write(req, (size_t)n);
}

static void op_opendir(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi) {
    brkf_stat_t s;
    int r = brkf_getattr(g_fs, (uint32_t)ino, &s);
    if (r != 0) { fuse_reply_err(req, -r); return; }
    if (!BRKF_S_ISDIR(s.mode)) { fuse_reply_err(req, ENOTDIR); return; }
    fuse_reply_open(req, fi);
}

static void op_readdir(fuse_req_t req, fuse_ino_t ino, size_t size, off_t off, struct fuse_file_info *fi) {
    (void)fi;
    char *buf = (char *)malloc(size);
    if (!buf) { fuse_reply_err(req, ENOMEM); return; }
    size_t used = 0;
    uint64_t pos = (uint64_t)off;
    brkf_dirent_t e;
    int r;
    while ((r = brkf_readdir(g_fs, (uint32_t)ino, &pos, &e)) == 1) {
        struct stat st; memset(&st, 0, sizeof(st));
        st.st_ino = e.ino;
        st.st_mode = e.type == BRKF_FT_DIR ? S_IFDIR : e.type == BRKF_FT_LNK ? S_IFLNK : S_IFREG;
        size_t need = fuse_add_direntry(req, NULL, 0, e.name, NULL, 0);
        if (used + need > size) break;                                   /* the next call resumes at `pos` of the last entry */
        fuse_add_direntry(req, buf + used, size - used, e.name, &st, (off_t)pos);
        used += need;
    }
    if (r < 0) fuse_reply_err(req, -r); else fuse_reply_buf(req, buf, used);
    free(buf);
}

static void op_releasedir(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi) { (void)ino; (void)fi; fuse_reply_err(req, 0); }
static void op_release(fuse_req_t req, fuse_ino_t ino, struct fuse_file_info *fi)    { (void)ino; (void)fi; fuse_reply_err(req, 0); }
static void op_fsync(fuse_req_t req, fuse_ino_t ino, int datasync, struct fuse_file_info *fi) {
    (void)ino; (void)datasync; (void)fi;
    fuse_reply_err(req, -brkf_sync(g_fs));
}

static void op_statfs(fuse_req_t req, fuse_ino_t ino) {
    (void)ino;
    brkf_statfs_t s; brkf_statfs(g_fs, &s);
    struct statvfs v; memset(&v, 0, sizeof(v));
    v.f_bsize = v.f_frsize = BRKF_BLOCK_SIZE;
    v.f_blocks = s.block_count; v.f_bfree = v.f_bavail = s.free_blocks;
    v.f_files = s.inode_count; v.f_ffree = v.f_favail = s.free_inodes;
    v.f_namemax = BRKF_NAME_MAX;
    fuse_reply_statfs(req, &v);
}

static const struct fuse_lowlevel_ops ops = {
    .lookup = op_lookup, .forget = op_forget, .getattr = op_getattr, .setattr = op_setattr,
    .readlink = op_readlink, .mknod = op_mknod, .mkdir = op_mkdir, .unlink = op_unlink,
    .rmdir = op_rmdir, .symlink = op_symlink, .rename = op_rename, .link = op_link,
    .open = op_open, .create = op_create, .read = op_read, .write = op_write,
    .release = op_release, .fsync = op_fsync, .opendir = op_opendir, .readdir = op_readdir,
    .releasedir = op_releasedir, .statfs = op_statfs,
};

int main(int argc, char *argv[]) {
    if (argc < 3) { fprintf(stderr, "usage: mount.brkf image mountpoint [-f] [-o ro]\n"); return 2; }
    const char *image = argv[1];
    int readonly = 0;
    for (int i = 3; i < argc; i++) if (!strcmp(argv[i], "-o") && i + 1 < argc && strstr(argv[i + 1], "ro")) readonly = 1;

    hostdisk_t d; brkf_io_t io;
    if (host_open(&d, &io, image, !readonly) != 0) return 1;
    int r = readonly ? brkf_mount_ro(&g_fs, &io) : brkf_mount(&g_fs, &io);
    if (r != 0) { fprintf(stderr, "mount.brkf: %s: %s\n", image, brkf_strerror(r)); return 1; }

    /* hand FUSE everything except the image name */
    char *fargv[64]; int fargc = 0;
    fargv[fargc++] = argv[0];
    for (int i = 2; i < argc && fargc < 62; i++) fargv[fargc++] = argv[i];
    fargv[fargc] = NULL;
    struct fuse_args args = FUSE_ARGS_INIT(fargc, fargv);

    struct fuse_cmdline_opts opts;
    int rc = 1;
    if (fuse_parse_cmdline(&args, &opts) == 0 && opts.mountpoint) {
        struct fuse_session *se = fuse_session_new(&args, &ops, sizeof(ops), NULL);
        if (se) {
            if (fuse_set_signal_handlers(se) == 0) {
                if (fuse_session_mount(se, opts.mountpoint) == 0) {
                    fuse_daemonize(opts.foreground);
                    rc = fuse_session_loop(se);               /* single threaded: the core has no locks */
                    fuse_session_unmount(se);
                }
                fuse_remove_signal_handlers(se);
            }
            fuse_session_destroy(se);
        }
    }
    free(opts.mountpoint);
    fuse_opt_free_args(&args);
    brkf_unmount(g_fs);
    fclose(d.f);
    return rc ? 1 : 0;
}
