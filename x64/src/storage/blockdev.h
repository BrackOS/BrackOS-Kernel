#ifndef BLOCKDEV_H
#define BLOCKDEV_H

#include <stdint.h>

/* Raw sector access (512-byte sectors) to every disk the kernel found.
 *
 * Slot 0 is the FAT32 disk and slot 1 the BRKF disk. They are normally the IDE
 * master and slave, but on a machine without IDE a RAM disk loaded by the boot
 * loader ("module2 ... fat" / "module2 ... brkf") fills the slot instead.
 * NVMe namespaces take the following slots. */
#define BLK_SECTOR_SIZE 512
#define BLK_MAX         8

int      blk_init(void);                   /* find all disks; returns how many */
int      blk_present(int drive);
uint64_t blk_sectors(int drive);
int      blk_read(int drive, uint64_t lba, uint32_t count, void *buf);         /* count 1..255 */
int      blk_write(int drive, uint64_t lba, uint32_t count, const void *buf);  /* 0 or -1 */

const char *blk_kind(int drive);           /* "IDE", "NVMe", "RAM" */
const char *blk_name(int drive);           /* model or module name */
int      blk_writable(int drive);

/* For drivers: add a disk. `slot` < 0 means the next free slot after the two
 * reserved ones. Returns the slot or -1. */
typedef int (*blk_rw_fn)(void *ctx, uint64_t lba, uint32_t count, void *buf);
int blk_register(int slot, const char *kind, const char *name, uint64_t sectors,
                 blk_rw_fn rd, blk_rw_fn wr, void *ctx, int writable);

/* Shell commands: disks, blkread DEV LBA, blkwrite DEV LBA HEXBYTE.
 * Returns 1 if `cmd` was one of them. */
int blk_shell(const char *cmd);

#endif
