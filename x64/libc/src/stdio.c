#include "internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

static struct __FILE f_in  = { .fd = 0, .flags = F_READ | F_STATIC,  .bufmode = _IOFBF, .ungot = -1 };
static struct __FILE f_out = { .fd = 1, .flags = F_WRITE | F_STATIC, .bufmode = _IOFBF, .ungot = -1 };
static struct __FILE f_err = { .fd = 2, .flags = F_WRITE | F_STATIC, .bufmode = _IONBF, .ungot = -1 };
FILE *stdin = &f_in, *stdout = &f_out, *stderr = &f_err;
static FILE *open_files;                               /* every FILE that is not static */

void __stdio_init(void) {
    struct { long a[9]; } scratch;                     /* termios-sized: isatty() test */
    if (__sc3(SYS_ioctl, 1, 0x5401, &scratch) == 0) f_out.bufmode = _IOLBF;
}

static int ensure_buf(FILE *f) {
    if (f->buf) return 0;
    if (f->bufmode == _IONBF) return 0;                /* unbuffered: reads and writes bypass the buffer */
    f->buf = malloc(BUFSIZ);
    if (!f->buf) return -1;
    f->bufsize = BUFSIZ;
    f->own_buf = 1;
    return 0;
}

static int write_all(int fd, const void *p, size_t n) {
    const char *s = p;
    while (n) {
        long r = __sc3(SYS_write, fd, s, n);
        if (r == -EINTR) continue;
        if (r <= 0) { errno = r < 0 ? (int)-r : EIO; return -1; }
        s += r; n -= (size_t)r;
    }
    return 0;
}

static int flush_w(FILE *f) {
    if (!(f->flags & F_LASTW) || !f->wpos) { f->wpos = 0; return 0; }
    size_t n = f->wpos;
    f->wpos = 0;
    if (write_all(f->fd, f->buf, n) != 0) { f->flags |= F_ERR; return -1; }
    return 0;
}

/* Before reading from a file that was written to: push out what is pending */
static int to_read(FILE *f) {
    if (!(f->flags & F_READ)) { errno = EBADF; f->flags |= F_ERR; return -1; }
    if (f->flags & F_LASTW) { if (flush_w(f)) return -1; f->flags &= ~F_LASTW; f->rpos = f->rend = 0; }
    return 0;
}
static int to_write(FILE *f) {
    if (!(f->flags & F_WRITE)) { errno = EBADF; f->flags |= F_ERR; return -1; }
    if (!(f->flags & F_LASTW)) {
        if (f->rend > f->rpos) __sc3(SYS_lseek, f->fd, -(long)(f->rend - f->rpos), 1);   /* give back read-ahead */
        f->rpos = f->rend = 0;
        f->ungot = -1;
        f->flags |= F_LASTW;
    }
    return ensure_buf(f);
}

int fflush(FILE *f) {
    if (!f) {
        int r = 0;
        if (flush_w(&f_out)) r = -1;
        if (flush_w(&f_err)) r = -1;
        for (FILE *p = open_files; p; p = p->next) if (flush_w(p)) r = -1;
        return r;
    }
    return flush_w(f);
}
void __stdio_flush_all(void) { fflush(NULL); }

static int fill(FILE *f) {
    if (f == &f_in) flush_w(&f_out);                  /* show the prompt before waiting for input */
    if (ensure_buf(f)) return -1;
    long r = __sc3(SYS_read, f->fd, f->buf, f->bufsize);
    if (r < 0) { errno = (int)-r; f->flags |= F_ERR; return -1; }
    if (r == 0) { f->flags |= F_EOF; return -1; }
    f->rpos = 0; f->rend = (size_t)r;
    return 0;
}

int fgetc(FILE *f) {
    if (to_read(f)) return EOF;
    if (f->ungot >= 0 && f->bufmode != _IONBF) { int c = f->ungot; f->ungot = -1; return c; }
    if (f->bufmode == _IONBF) {                       /* one byte at a time */
        if (f->ungot >= 0) { int c = f->ungot; f->ungot = -1; return c; }
        unsigned char c;
        long r = __sc3(SYS_read, f->fd, &c, 1);
        if (r == 1) return c;
        if (r == 0) f->flags |= F_EOF; else { errno = (int)-r; f->flags |= F_ERR; }
        return EOF;
    }
    if (f->rpos >= f->rend && fill(f)) return EOF;
    return f->buf[f->rpos++];
}

int ungetc(int c, FILE *f) {
    if (c == EOF || f->ungot >= 0) return EOF;
    if (f->bufmode != _IONBF && f->rpos > 0 && f->rpos <= f->rend && !(f->flags & F_LASTW)) { f->buf[--f->rpos] = (unsigned char)c; f->flags &= ~F_EOF; return c; }
    f->ungot = (unsigned char)c;
    f->flags &= ~F_EOF;
    return c;
}

int fputc(int c, FILE *f) {
    unsigned char ch = (unsigned char)c;
    return fwrite(&ch, 1, 1, f) == 1 ? ch : EOF;
}

size_t fwrite(const void *p, size_t sz, size_t n, FILE *f) {
    size_t total = sz * n;
    if (!total) return 0;
    if (to_write(f)) return 0;
    const char *s = p;
    if (f->bufmode == _IONBF) {
        if (write_all(f->fd, s, total)) { f->flags |= F_ERR; return 0; }
        return n;
    }
    size_t left = total;
    while (left) {
        size_t room = f->bufsize - f->wpos;
        if (room == 0) { if (flush_w(f)) return (total - left) / sz; f->flags |= F_LASTW; room = f->bufsize; }
        size_t c = left < room ? left : room;
        memcpy(f->buf + f->wpos, s, c);
        f->wpos += c; s += c; left -= c;
    }
    if (f->bufmode == _IOLBF && memchr(p, '\n', total)) { if (flush_w(f)) return 0; f->flags |= F_LASTW; }
    return n;
}

size_t fread(void *p, size_t sz, size_t n, FILE *f) {
    size_t total = sz * n, got = 0;
    if (!total) return 0;
    char *d = p;
    while (got < total) {
        int c;
        if (f->ungot >= 0 || f->rpos < f->rend) {
            if (f->ungot >= 0) { c = f->ungot; f->ungot = -1; d[got++] = (char)c; continue; }
            size_t avail = f->rend - f->rpos, c2 = total - got < avail ? total - got : avail;
            memcpy(d + got, f->buf + f->rpos, c2);
            f->rpos += c2; got += c2;
            continue;
        }
        if (to_read(f)) break;
        if (total - got >= BUFSIZ && f->bufmode != _IONBF) {      /* big request: read straight into the caller's buffer */
            if (f == &f_in) flush_w(&f_out);
            long r = __sc3(SYS_read, f->fd, d + got, total - got);
            if (r < 0) { errno = (int)-r; f->flags |= F_ERR; break; }
            if (r == 0) { f->flags |= F_EOF; break; }
            got += (size_t)r;
            continue;
        }
        c = fgetc(f);
        if (c == EOF) break;
        d[got++] = (char)c;
    }
    return got / sz;
}

char *fgets(char *s, int n, FILE *f) {
    if (n <= 0) return NULL;
    int i = 0;
    while (i < n - 1) {
        int c = fgetc(f);
        if (c == EOF) break;
        s[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    s[i] = 0;
    return s;
}
int fputs(const char *s, FILE *f) { size_t l = strlen(s); return fwrite(s, 1, l, f) == l ? 1 : EOF; }
int puts(const char *s) { return (fputs(s, stdout) == EOF || fputc('\n', stdout) == EOF) ? EOF : 1; }
int getchar(void) { return fgetc(stdin); }
int putchar(int c) { return fputc(c, stdout); }

ssize_t getdelim(char **line, size_t *cap, int delim, FILE *f) {
    if (!line || !cap) { errno = EINVAL; return -1; }
    if (!*line || *cap < 16) { char *n = realloc(*line, 128); if (!n) return -1; *line = n; *cap = 128; }
    size_t len = 0;
    for (;;) {
        int c = fgetc(f);
        if (c == EOF) { if (len == 0) return -1; break; }
        if (len + 2 > *cap) { char *n = realloc(*line, *cap * 2); if (!n) return -1; *line = n; *cap *= 2; }
        (*line)[len++] = (char)c;
        if (c == delim) break;
    }
    (*line)[len] = 0;
    return (ssize_t)len;
}
ssize_t getline(char **line, size_t *cap, FILE *f) { return getdelim(line, cap, '\n', f); }

int fseek(FILE *f, long off, int whence) {
    if (flush_w(f)) return -1;
    if (whence == SEEK_CUR) off -= (long)(f->rend - f->rpos) + (f->ungot >= 0 ? 1 : 0);
    f->rpos = f->rend = 0;
    f->ungot = -1;
    f->flags &= ~(F_EOF | F_LASTW);
    long r = __sc3(SYS_lseek, f->fd, off, whence);
    if (r < 0) { errno = (int)-r; return -1; }
    return 0;
}
long ftell(FILE *f) {
    long r = __sc3(SYS_lseek, f->fd, 0, SEEK_CUR);
    if (r < 0) { errno = (int)-r; return -1; }
    return r - (long)(f->rend - f->rpos) - (f->ungot >= 0 ? 1 : 0) + (long)((f->flags & F_LASTW) ? f->wpos : 0);
}
void rewind(FILE *f) { fseek(f, 0, SEEK_SET); f->flags &= ~F_ERR; }
int fgetpos(FILE *f, fpos_t *p) { long v = ftell(f); if (v < 0) return -1; *p = v; return 0; }
int fsetpos(FILE *f, const fpos_t *p) { return fseek(f, *p, SEEK_SET); }
int feof(FILE *f) { return (f->flags & F_EOF) != 0; }
int ferror(FILE *f) { return (f->flags & F_ERR) != 0; }
void clearerr(FILE *f) { f->flags &= ~(F_EOF | F_ERR); }
int fileno(FILE *f) { return f->fd; }

int setvbuf(FILE *f, char *buf, int mode, size_t size) {
    if (mode != _IOFBF && mode != _IOLBF && mode != _IONBF) return -1;
    flush_w(f);
    if (f->own_buf && f->buf) free(f->buf);
    f->buf = NULL; f->own_buf = 0; f->rpos = f->rend = 0;
    f->bufmode = mode;
    if (buf && size && mode != _IONBF) { f->buf = (unsigned char *)buf; f->bufsize = size; }
    return 0;
}
void setbuf(FILE *f, char *buf) { setvbuf(f, buf, buf ? _IOFBF : _IONBF, BUFSIZ); }

static int parse_mode(const char *m, int *flags, int *ff) {
    int plus = strchr(m, '+') != NULL;
    switch (m[0]) {
    case 'r': *flags = plus ? O_RDWR : O_RDONLY; *ff = F_READ | (plus ? F_WRITE : 0); break;
    case 'w': *flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC; *ff = F_WRITE | (plus ? F_READ : 0); break;
    case 'a': *flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND; *ff = F_WRITE | F_APPEND | (plus ? F_READ : 0); break;
    default: errno = EINVAL; return -1;
    }
    if (strchr(m, 'x')) *flags |= O_EXCL;
    return 0;
}

static FILE *new_file(int fd, int ff) {
    FILE *f = calloc(1, sizeof(*f));
    if (!f) { errno = ENOMEM; return NULL; }
    f->fd = fd; f->flags = ff; f->bufmode = _IOFBF; f->ungot = -1;
    f->next = open_files; open_files = f;
    return f;
}

FILE *fopen(const char *path, const char *mode) {
    int of, ff;
    if (parse_mode(mode, &of, &ff)) return NULL;
    int fd = open(path, of, 0666);
    if (fd < 0) return NULL;
    FILE *f = new_file(fd, ff);
    if (!f) { close(fd); return NULL; }
    return f;
}
FILE *fdopen(int fd, const char *mode) {
    int of, ff;
    if (parse_mode(mode, &of, &ff)) return NULL;
    return new_file(fd, ff);
}
int fclose(FILE *f) {
    int r = flush_w(f);
    if (__sc1(SYS_close, f->fd) < 0) r = -1;
    if (f->own_buf && f->buf) free(f->buf);
    if (f->flags & F_STATIC) { f->fd = -1; f->flags = 0; return r; }
    for (FILE **pp = &open_files; *pp; pp = &(*pp)->next) if (*pp == f) { *pp = f->next; break; }
    free(f);
    return r;
}
FILE *freopen(const char *path, const char *mode, FILE *f) {
    int of, ff;
    if (parse_mode(mode, &of, &ff)) return NULL;
    flush_w(f);
    int fd = open(path, of, 0666);
    if (fd < 0) return NULL;
    __sc1(SYS_close, f->fd);
    f->fd = fd; f->flags = (f->flags & F_STATIC) | ff; f->rpos = f->rend = f->wpos = 0; f->ungot = -1;
    return f;
}
FILE *tmpfile(void) {
    char name[] = "/tmp/tmpXXXXXX";
    int fd = mkstemp(name);
    if (fd < 0) return NULL;
    unlink(name);                                      /* best effort: the file goes away when closed */
    FILE *f = new_file(fd, F_READ | F_WRITE);
    if (!f) close(fd);
    return f;
}
char *tmpnam(char *s) {
    static char buf[L_tmpnam];
    static const char cs[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    unsigned char r[8];
    if (__sc3(SYS_getrandom, r, 8, 0) != 8) for (int i = 0; i < 8; i++) r[i] = (unsigned char)rand();
    char *d = s ? s : buf;
    strcpy(d, "/tmp/t");
    for (int i = 0; i < 8; i++) d[6 + i] = cs[r[i] % (sizeof(cs) - 1)];
    d[14] = 0;
    return d;
}
int remove(const char *path) {
    int r = unlink(path);
    if (r < 0 && (errno == EISDIR || errno == EPERM)) return rmdir(path);
    return r;
}
void perror(const char *s) {
    if (s && *s) { fputs(s, stderr); fputs(": ", stderr); }
    fputs(strerror(errno), stderr);
    fputc('\n', stderr);
}
