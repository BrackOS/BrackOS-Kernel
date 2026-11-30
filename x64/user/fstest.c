#include "ulib.h"
/* Exercises the file system calls against the BRKF volume mounted at / */
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR   2
#define O_CREAT  0x40
#define O_TRUNC  0x200
#define O_APPEND 0x400
#define SYS_open 2
#define SYS_close 3
#define SYS_fstat 5
#define SYS_lseek 8
#define SYS_getcwd 79
#define SYS_chdir 80
#define SYS_mkdir 83
#define SYS_unlink 87
#define SYS_getdents64 217

static long open_(const char *p, int fl, int mode) { return sys3(SYS_open, p, fl, mode); }
static long close_(int fd) { return sys1(SYS_close, fd); }
static long lseek_(int fd, long off, int wh) { return sys3(SYS_lseek, fd, off, wh); }

static int check(const char *what, long got, long want) {
    if (got == want) { puts_("  ok:   "); puts_(what); puts_("\n"); return 0; }
    puts_("  FAIL: "); puts_(what); puts_("  (got "); put_num(got); puts_(", wanted "); put_num(want); puts_(")\n");
    return 1;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int bad = 0;
    puts_("fstest: file system calls on /\n");

    bad += check("mkdir /fstest", sys2(SYS_mkdir, "/fstest", 0755), 0);
    long fd = open_("/fstest/a.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    bad += check("create /fstest/a.txt", fd >= 3, 1);
    bad += check("write 11 bytes", write((int)fd, "hello brkf\n", 11), 11);
    bad += check("append", (close_((int)fd), fd = open_("/fstest/a.txt", O_WRONLY | O_APPEND, 0), write((int)fd, "more\n", 5)), 5);
    close_((int)fd);

    fd = open_("/fstest/a.txt", O_RDONLY, 0);
    char buf[64];
    long n = read((int)fd, buf, sizeof buf);
    bad += check("read it back (16 bytes)", n, 16);
    buf[n > 0 ? n : 0] = 0;
    puts_("  contents: "); puts_(buf);
    bad += check("lseek to 6", lseek_((int)fd, 6, 0), 6);
    bad += check("read 4 bytes at 6", read((int)fd, buf, 4), 4);
    buf[4] = 0; bad += check("they are 'brkf'", buf[0] == 'b' && buf[3] == 'f', 1);
    bad += check("lseek to end", lseek_((int)fd, 0, 2), 16);

    unsigned char st[144];
    bad += check("fstat", sys2(SYS_fstat, fd, st), 0);
    bad += check("  size from fstat", *(long *)(st + 48), 16);
    close_((int)fd);

    bad += check("open missing file", open_("/fstest/nope", O_RDONLY, 0), -2);

    /* a bigger file: 40 KB written in 1 KB pieces, then verified */
    fd = open_("/fstest/big.bin", O_RDWR | O_CREAT | O_TRUNC, 0644);
    char piece[1024];
    long total = 0;
    for (int i = 0; i < 40; i++) {
        for (int k = 0; k < 1024; k++) piece[k] = (char)(i * 7 + k);
        total += write((int)fd, piece, 1024);
    }
    bad += check("write 40 KB", total, 40960);
    lseek_((int)fd, 0, 0);
    int wrong = 0;
    for (int i = 0; i < 40; i++) {
        read((int)fd, piece, 1024);
        for (int k = 0; k < 1024; k++) if (piece[k] != (char)(i * 7 + k)) wrong++;
    }
    bad += check("read it all back, mismatches", wrong, 0);
    close_((int)fd);

    /* directory listing */
    fd = open_("/fstest", O_RDONLY, 0);
    char dents[512];
    long len = sys3(SYS_getdents64, fd, dents, sizeof dents);
    puts_("  /fstest contains:");
    for (long off = 0; off < len; ) {
        unsigned short reclen = *(unsigned short *)(dents + off + 16);
        puts_(" "); puts_(dents + off + 19);
        off += reclen;
    }
    puts_("\n");
    bad += check("getdents returned data", len > 0, 1);
    close_((int)fd);

    bad += check("chdir /fstest", sys1(SYS_chdir, "/fstest"), 0);
    char cwd[64];
    sys2(SYS_getcwd, cwd, sizeof cwd);
    puts_("  cwd is "); puts_(cwd); puts_("\n");
    fd = open_("a.txt", O_RDONLY, 0);
    bad += check("open relative name", fd >= 3, 1);
    close_((int)fd);

    bad += check("unlink a.txt", sys1(SYS_unlink, "a.txt"), 0);
    bad += check("unlink big.bin", sys1(SYS_unlink, "big.bin"), 0);
    bad += check("chdir /", sys1(SYS_chdir, "/"), 0);
    bad += check("rmdir /fstest", sys1(84, "/fstest"), 0);

    puts_(bad ? "fstest: SOME TESTS FAILED\n" : "fstest: all passed\n");
    return bad ? 1 : 0;
}
