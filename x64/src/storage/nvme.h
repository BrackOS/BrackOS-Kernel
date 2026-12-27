#ifndef NVME_H
#define NVME_H

/* NVMe SSD driver (polled, one admin and one I/O queue, PRP transfers).
 * Namespaces appear as block devices. They are READ-ONLY unless "nvmewrite" is
 * on the GRUB command line: the SSD in a laptop usually holds someone's OS. */
void nvme_init(void);     /* call after pci_init() */

#endif
