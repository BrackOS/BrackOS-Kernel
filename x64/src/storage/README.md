# Storage

| File | Purpose |
| --- | --- |
| `blockdev.c` | The disk table (slots), IDE (ATA PIO) driver with error recovery, RAM disks from boot-loader modules, and the `disks` / `blkread` / `blkwrite` shell commands |
| `nvme.c` | NVMe driver: polled, one I/O queue, 512/4096-byte logical blocks, **read-only unless `nvmewrite`** is on the kernel command line |
| `fat32.c`, `brkf_*.c`, `vfs.c` | Filesystems and the virtual file system |

Slot 0 is the FAT32 disk and slot 1 the BRKF disk; a RAM disk loaded by GRUB (`module2 ... fat` or `... brkf`) fills a slot only when no real IDE disk does. NVMe namespaces take slots 2 and up.
