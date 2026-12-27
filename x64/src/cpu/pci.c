#include "pci.h"
#include "io.h"
#include "vga.h"

#define MAX_PCI 256

static pci_dev_t devs[MAX_PCI];
static int ndev;
static uint8_t bus_seen[256];

static uint32_t cfg_addr(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    return 0x80000000u | ((uint32_t)b << 16) | ((uint32_t)d << 11) | ((uint32_t)f << 8) | (off & 0xFC);
}

uint32_t pci_read32(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    outl(0xCF8, cfg_addr(b, d, f, off));
    return inl(0xCFC);
}
uint16_t pci_read16(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    return (uint16_t)(pci_read32(b, d, f, off) >> ((off & 2) * 8));
}
uint8_t pci_read8(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    return (uint8_t)(pci_read32(b, d, f, off) >> ((off & 3) * 8));
}
void pci_write32(uint8_t b, uint8_t d, uint8_t f, uint8_t off, uint32_t v) {
    outl(0xCF8, cfg_addr(b, d, f, off));
    outl(0xCFC, v);
}

static void scan_bus(int bus) {
    if (bus_seen[bus]) return;                       /* also stops bridge loops */
    bus_seen[bus] = 1;
    for (int dev = 0; dev < 32; dev++) {
        int multi = 0;
        for (int fn = 0; fn < 8; fn++) {
            uint16_t vendor = pci_read16((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x00);
            if (vendor == 0xFFFF) { if (fn == 0) break; continue; }
            if (fn == 0) multi = pci_read8((uint8_t)bus, (uint8_t)dev, 0, 0x0E) & 0x80;

            uint32_t cls = pci_read32((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x08);
            if (ndev < MAX_PCI) {
                pci_dev_t *p = &devs[ndev++];
                p->bus = (uint8_t)bus; p->dev = (uint8_t)dev; p->fn = (uint8_t)fn;
                p->vendor = vendor;
                p->device = pci_read16((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x02);
                p->class_code = (uint8_t)(cls >> 24);
                p->subclass   = (uint8_t)(cls >> 16);
                p->prog_if    = (uint8_t)(cls >> 8);
                p->irq_line   = pci_read8((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x3C);
            }
            /* PCI-to-PCI bridge: follow it to the bus behind it */
            if ((cls >> 24) == 0x06 && ((cls >> 16) & 0xFF) == 0x04)
                scan_bus(pci_read8((uint8_t)bus, (uint8_t)dev, (uint8_t)fn, 0x19));

            if (fn == 0 && !multi) break;
        }
    }
}

void pci_init(void) {
    ndev = 0;
    for (int i = 0; i < 256; i++) bus_seen[i] = 0;
    scan_bus(0);
}

int pci_count(void) { return ndev; }
const pci_dev_t *pci_get(int i) { return (i >= 0 && i < ndev) ? &devs[i] : 0; }

const pci_dev_t *pci_find(uint16_t vendor, uint16_t device) {
    for (int i = 0; i < ndev; i++)
        if (devs[i].vendor == vendor && devs[i].device == device) return &devs[i];
    return 0;
}

void pci_enable(const pci_dev_t *d, int mem_space, int bus_master) {
    uint32_t cmd = pci_read32(d->bus, d->dev, d->fn, 0x04) & 0xFFFF;   /* status half = 0: writes of 1 clear bits */
    if (mem_space)  cmd |= 1u << 1;
    if (bus_master) cmd |= 1u << 2;
    pci_write32(d->bus, d->dev, d->fn, 0x04, cmd);
}

static void put_hex(uint32_t v, int digits) {
    char s[9];
    for (int i = 0; i < digits; i++) s[i] = "0123456789ABCDEF"[(v >> ((digits - 1 - i) * 4)) & 15];
    s[digits] = 0;
    vga_print(s);
}

static const char *class_name(uint8_t c, uint8_t s) {
    switch (c) {
        case 0x01: return s == 0x01 ? "IDE controller" : s == 0x06 ? "SATA controller" : "Storage controller";
        case 0x02: return "Network controller";
        case 0x03: return "Display controller";
        case 0x04: return "Multimedia device";
        case 0x06: return s == 0x00 ? "Host bridge" : s == 0x01 ? "ISA bridge" : s == 0x04 ? "PCI bridge" : "Bridge";
        case 0x0C: return "Serial bus controller";
        default:   return "Other device";
    }
}

void pci_print_list(void) {
    if (ndev == 0) { vga_print("No PCI devices found\n"); return; }
    for (int i = 0; i < ndev; i++) {
        const pci_dev_t *p = &devs[i];
        put_hex(p->bus, 2); vga_print(":"); put_hex(p->dev, 2); vga_print("."); put_hex(p->fn, 1);
        vga_print("  "); put_hex(p->vendor, 4); vga_print(":"); put_hex(p->device, 4);
        vga_print("  "); vga_print(class_name(p->class_code, p->subclass));
        if (p->irq_line != 0 && p->irq_line != 0xFF) { vga_print("  irq "); vga_print_int(p->irq_line); }
        vga_print("\n");
    }
}
