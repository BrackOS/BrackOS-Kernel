#ifndef _SYS_RANDOM_H
#define _SYS_RANDOM_H
#include <stddef.h>
#include <sys/types.h>
ssize_t getrandom(void *buf, size_t len, unsigned flags);
#endif
