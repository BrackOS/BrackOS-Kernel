#ifndef SERIAL_H
#define SERIAL_H

/* COM1 (0x3F8) debug output, 115200 8N1. Everything printed through the VGA
 * driver is mirrored here, so `make run` shows it in the host terminal. */
void serial_init(void);
void serial_putc(char c);
void serial_print(const char *s);

/* In-memory copy of everything printed (for the `dmesg` command) */
#include <stddef.h>
size_t klog_snapshot(char *dst, size_t max);   /* copy the newest text, NUL-terminated */
void   klog_enable(int on);                    /* pause logging while dumping the log */

#endif
