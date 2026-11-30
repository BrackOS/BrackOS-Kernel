#ifndef _SYS_UIO_H
#define _SYS_UIO_H
#include <sys/types.h>
struct iovec { void *iov_base; size_t iov_len; };
ssize_t readv(int fd, const struct iovec *iov, int cnt);    /* at most 64 vectors per call */
ssize_t writev(int fd, const struct iovec *iov, int cnt);
#endif
