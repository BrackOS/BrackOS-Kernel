#ifndef PCI_H
#define PCI_H

#include <stdint.h>

/* PCI bus enumeration (configuration mechanism #1, ports 0xCF8/0xCFC). */

typedef struct {
    uint8_t  bus, dev, fn;
    uint16_t vendor, device;
    uint8_t  class_code, subclass, prog_if;
    uint8_t  irq_line;                 /* legacy interrupt line from config space */
} pci_dev_t;

void pci_init(void);                   /* scan every bus reachable from bus 0 */
int  pci_count(void);
const pci_dev_t *pci_get(int index);
const pci_dev_t *pci_find(uint16_t vendor, uint16_t device);

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
uint8_t  pci_read8 (uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off);
void     pci_write32(uint8_t bus, uint8_t dev, uint8_t fn, uint8_t off, uint32_t v);

/* Turn on memory-space decoding and/or bus mastering (DMA) for a device */
void pci_enable(const pci_dev_t *d, int mem_space, int bus_master);

void pci_print_list(void);             /* the "lspci" command */

#endif
