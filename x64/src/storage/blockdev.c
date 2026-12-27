#include "blockdev.h"
#include "nvme.h"
#include "io.h"
#include "serial.h"
#include "vga.h"
#include "multiboot.h"
#include "pci.h"
#include "string.h"
#include <stdint.h>

/* ---------------------------------------------------------------------- */
/* The disk table                                                         */
/* ---------------------------------------------------------------------- */

typedef struct {
    int         present;
    uint64_t    sectors;
    const char *kind;
    char        name[44];
    blk_rw_fn   rd, wr;
    void       *ctx;
    int         writable;
} blk_dev_t;

static blk_dev_t devs[BLK_MAX];

int blk_register(int slot, const char *kind, const char *name, uint64_t sectors,
                 blk_rw_fn rd, blk_rw_fn wr, void *ctx, int writable) {
    if (slot < 0) {
        for (int i = 2; i < BLK_MAX; i++) if (!devs[i].present) { slot = i; break; }
    }
    if (slot < 0 || slot >= BLK_MAX || devs[slot].present || sectors == 0) return -1;
    blk_dev_t *d = &devs[slot];
    d->kind = kind;
    size_t n = 0;
    while (name && name[n] && n < sizeof(d->name) - 1) { d->name[n] = name[n]; n++; }
    d->name[n] = 0;
    d->sectors = sectors; d->rd = rd; d->wr = wr; d->ctx = ctx; d->writable = writable;
    d->present = 1;
    return slot;
}

int blk_present(int drive)        { return drive >= 0 && drive < BLK_MAX && devs[drive].present; }
uint64_t blk_sectors(int drive)   { return blk_present(drive) ? devs[drive].sectors : 0; }
const char *blk_kind(int drive)   { return blk_present(drive) ? devs[drive].kind : ""; }
const char *blk_name(int drive)   { return blk_present(drive) ? devs[drive].name : ""; }
int blk_writable(int drive)       { return blk_present(drive) && devs[drive].writable; }

int blk_read(int d, uint64_t lba, uint32_t count, void *buf) {
    if (!blk_present(d) || count == 0 || count > 255 || lba >= devs[d].sectors || count > devs[d].sectors - lba) return -1;
    return devs[d].rd(devs[d].ctx, lba, count, buf);
}

int blk_write(int d, uint64_t lba, uint32_t count, const void *buf) {
    if (!blk_present(d) || count == 0 || count > 255 || lba + count > devs[d].sectors) return -1;
    if (!devs[d].writable || !devs[d].wr) return -1;
    return devs[d].wr(devs[d].ctx, lba, count, (void *)buf);
}

/* ---------------------------------------------------------------------- */
/* IDE (ATA PIO) on the legacy primary channel                            */
/* ---------------------------------------------------------------------- */

#define ATA_DATA       0x1F0
#define ATA_COUNT      0x1F2
#define ATA_LBA_LOW    0x1F3
#define ATA_LBA_MID    0x1F4
#define ATA_LBA_HIGH   0x1F5
#define ATA_DRIVE      0x1F6
#define ATA_STATUS     0x1F7
#define ATA_COMMAND    0x1F7
#define ATA_ALT_STATUS 0x3F6

#define ST_ERR 0x01
#define ST_DRQ 0x08
#define ST_DF  0x20
#define ST_BSY 0x80

#define CMD_READ        0x20
#define CMD_WRITE       0x30
#define CMD_READ_EXT    0x24
#define CMD_WRITE_EXT   0x34
#define CMD_FLUSH       0xE7
#define CMD_FLUSH_EXT   0xEA
#define CMD_IDENTIFY    0xEC

static int ata_lba48[2];

static void delay400ns(void) {
    for (int i = 0; i < 4; i++) (void)inb(ATA_ALT_STATUS);
}

/* Real drives can need seconds to spin up or recover, but must never hang the
 * kernel: poll for roughly 5 s (each port read takes about a microsecond). */
#define ATA_POLLS 5000000

static int wait_not_busy(void) {
    for (int t = ATA_POLLS; t > 0; t--) {
        uint8_t s = inb(ATA_STATUS);
        if (s == 0xFF) return -1;                         /* the drive vanished */
        if (!(s & ST_BSY)) return 0;
    }
    return -1;
}

static int wait_drq(void) {
    for (int t = ATA_POLLS; t > 0; t--) {
        uint8_t s = inb(ATA_STATUS);
        if (s == 0xFF) return -1;
        if (s & (ST_ERR | ST_DF)) return -1;
        if (!(s & ST_BSY) && (s & ST_DRQ)) return 0;
    }
    return -1;
}

static void ata_recover(void) {
    /* After an error or timeout: soft reset of the channel so the next command starts clean */
    outb(ATA_ALT_STATUS, 0x06);
    for (int i = 0; i < 20; i++) (void)inb(ATA_ALT_STATUS);
    outb(ATA_ALT_STATUS, 0x02);
    for (int i = 0; i < 2000; i++) (void)inb(ATA_ALT_STATUS);
    wait_not_busy();
}

static int select_drive(int d) {
    outb(ATA_DRIVE, (uint8_t)(0xA0 | (d << 4)));
    delay400ns();
    return wait_not_busy();
}

static int ata_setup(int d, uint64_t lba, uint32_t count) {
    int ext = ata_lba48[d] && (lba + count > 0x0FFFFFFFULL);
    if (ext) {
        outb(ATA_DRIVE, (uint8_t)(0x40 | (d << 4)));
        outb(ATA_COUNT, 0);
        outb(ATA_LBA_LOW, (uint8_t)(lba >> 24));
        outb(ATA_LBA_MID, (uint8_t)(lba >> 32));
        outb(ATA_LBA_HIGH, (uint8_t)(lba >> 40));
        outb(ATA_COUNT, (uint8_t)count);
        outb(ATA_LBA_LOW, (uint8_t)lba);
        outb(ATA_LBA_MID, (uint8_t)(lba >> 8));
        outb(ATA_LBA_HIGH, (uint8_t)(lba >> 16));
    } else {
        outb(ATA_COUNT, (uint8_t)count);
        outb(ATA_LBA_LOW, (uint8_t)lba);
        outb(ATA_LBA_MID, (uint8_t)(lba >> 8));
        outb(ATA_LBA_HIGH, (uint8_t)(lba >> 16));
        outb(ATA_DRIVE, (uint8_t)(0xE0 | (d << 4) | ((lba >> 24) & 0x0F)));
    }
    return ext;
}

static int ata_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    int d = (int)(uintptr_t)ctx;
    if (select_drive(d) != 0) { ata_recover(); return -1; }
    int ext = ata_setup(d, lba, count);
    delay400ns();
    outb(ATA_COMMAND, ext ? CMD_READ_EXT : CMD_READ);

    uint16_t *p = (uint16_t *)buf;
    for (uint32_t s = 0; s < count; s++) {
        if (wait_drq() != 0) { ata_recover(); return -1; }
        for (int i = 0; i < 256; i++) *p++ = inw(ATA_DATA);
    }
    return 0;
}

static int ata_write(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    int d = (int)(uintptr_t)ctx;
    if (select_drive(d) != 0) { ata_recover(); return -1; }
    int ext = ata_setup(d, lba, count);
    delay400ns();
    outb(ATA_COMMAND, ext ? CMD_WRITE_EXT : CMD_WRITE);

    const uint16_t *p = (const uint16_t *)buf;
    for (uint32_t s = 0; s < count; s++) {
        if (wait_drq() != 0) { ata_recover(); return -1; }
        for (int i = 0; i < 256; i++) outw(ATA_DATA, *p++);
    }
    delay400ns();
    if (wait_not_busy() != 0) { ata_recover(); return -1; }       /* the drive is still committing the last sector */
    if (inb(ATA_STATUS) & (ST_ERR | ST_DF)) { ata_recover(); return -1; }
    outb(ATA_COMMAND, ext ? CMD_FLUSH_EXT : CMD_FLUSH);           /* make sure it is on the platter */
    delay400ns();
    if (wait_not_busy() != 0) { ata_recover(); return -1; }
    return (inb(ATA_STATUS) & (ST_ERR | ST_DF)) ? -1 : 0;
}

static void ata_identify(int d) {
    outb(ATA_DRIVE, (uint8_t)(0xA0 | (d << 4)));
    delay400ns();
    outb(ATA_COUNT, 0); outb(ATA_LBA_LOW, 0); outb(ATA_LBA_MID, 0); outb(ATA_LBA_HIGH, 0);
    outb(ATA_COMMAND, CMD_IDENTIFY);
    delay400ns();

    uint8_t s = inb(ATA_STATUS);
    if (s == 0 || s == 0xFF) return;                      /* no drive (or a floating bus: no IDE ports at all) */
    if (wait_not_busy() != 0) return;
    if (inb(ATA_LBA_MID) != 0 || inb(ATA_LBA_HIGH) != 0) return;   /* ATAPI or SATA signature: not a plain disk */
    if (wait_drq() != 0) return;

    uint16_t id[256];
    for (int i = 0; i < 256; i++) id[i] = inw(ATA_DATA);
    uint64_t lba28 = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
    ata_lba48[d] = (id[83] & (1u << 10)) != 0;
    uint64_t lba48 = (uint64_t)id[100] | ((uint64_t)id[101] << 16) | ((uint64_t)id[102] << 32) | ((uint64_t)id[103] << 48);
    uint64_t sectors = (ata_lba48[d] && lba48) ? lba48 : lba28;

    char model[41];                                       /* words 27..46, two characters per word, high byte first */
    for (int i = 0; i < 20; i++) { model[2 * i] = (char)(id[27 + i] >> 8); model[2 * i + 1] = (char)(id[27 + i] & 0xFF); }
    model[40] = 0;
    for (int i = 39; i >= 0 && (model[i] == ' ' || model[i] == 0); i--) model[i] = 0;

    blk_register(d, "IDE", model, sectors, ata_read, ata_write, (void *)(uintptr_t)d, 1);
}

/* ---------------------------------------------------------------------- */
/* RAM disks handed over by the boot loader                               */
/* ---------------------------------------------------------------------- */

typedef struct { uint8_t *base; } ram_t;
static ram_t rams[2];

static int ram_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    memcpy(buf, ((ram_t *)ctx)->base + lba * 512, (size_t)count * 512);
    return 0;
}
static int ram_write(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    memcpy(((ram_t *)ctx)->base + lba * 512, buf, (size_t)count * 512);
    return 0;
}

/* "module2 /boot/brkf.img brkf" in grub.cfg gives slot 1, "... fat" slot 0 -
 * but only when no real IDE disk already holds that slot. */
static void ram_probe(void) {
    uint32_t start, end;
    const char *name;
    for (int m = 0; multiboot_module(m, &start, &end, &name); m++) {
        int slot = -1;
        if (strcmp(name, "fat") == 0) slot = 0;
        else if (strcmp(name, "brkf") == 0) slot = 1;
        if (slot < 0 || devs[slot].present || end <= start) continue;
        rams[slot].base = (uint8_t *)(uintptr_t)start;
        blk_register(slot, "RAM", name, (uint64_t)(end - start) / 512, ram_read, ram_write, &rams[slot], 1);
    }
}

/* ---------------------------------------------------------------------- */
/* Probe everything                                                       */
/* ---------------------------------------------------------------------- */

int blk_init(void) {
    for (int i = 0; i < BLK_MAX; i++) devs[i].present = 0;

    outb(ATA_ALT_STATUS, 0x02);                           /* nIEN: no interrupts, we poll */
    ata_identify(0);
    ata_identify(1);
    nvme_init();                                          /* NVMe namespaces (needs the PCI list) */
    ram_probe();

    int n = 0;
    for (int i = 0; i < BLK_MAX; i++) n += devs[i].present;

    /* Explain what is missing: controllers we can see but have no driver for */
    int sata = 0, raid = 0;
    for (int i = 0; i < pci_count(); i++) {
        const pci_dev_t *p = pci_get(i);
        if (p->class_code == 0x01 && p->subclass == 0x06) sata++;
        if (p->class_code == 0x01 && p->subclass == 0x04) raid++;
    }
    if (sata) vga_print("Disks: SATA (AHCI) controller present; AHCI disks are not supported yet\n");
    if (raid) vga_print("Disks: RAID/RST controller present; if no NVMe disk shows up, set the BIOS storage mode to AHCI/NVMe\n");
    return n;
}

/* ---------------------------------------------------------------------- */
/* Shell: disks / blkread / blkwrite                                      */
/* ---------------------------------------------------------------------- */

static int parse_num(const char **sp, uint64_t *out) {
    const char *s = *sp;
    while (*s == ' ') s++;
    if (!*s) return 0;
    uint64_t v = 0;
    int base = 10;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
    int any = 0;
    for (;; s++) {
        int dgt;
        if (*s >= '0' && *s <= '9') dgt = *s - '0';
        else if (base == 16 && *s >= 'a' && *s <= 'f') dgt = *s - 'a' + 10;
        else if (base == 16 && *s >= 'A' && *s <= 'F') dgt = *s - 'A' + 10;
        else break;
        v = v * (uint64_t)base + (uint64_t)dgt;
        any = 1;
    }
    if (!any) return 0;
    *sp = s;
    *out = v;
    return 1;
}

static void dump_sector(const uint8_t *b, int bytes) {
    static const char hex[] = "0123456789ABCDEF";
    for (int row = 0; row < bytes; row += 16) {
        char line[96]; int n = 0;
        line[n++] = hex[(row >> 8) & 15]; line[n++] = hex[(row >> 4) & 15]; line[n++] = hex[row & 15]; line[n++] = ':'; line[n++] = ' ';
        for (int i = 0; i < 16; i++) { line[n++] = hex[b[row + i] >> 4]; line[n++] = hex[b[row + i] & 15]; line[n++] = ' '; }
        line[n++] = ' ';
        for (int i = 0; i < 16; i++) { uint8_t c = b[row + i]; line[n++] = (c >= 32 && c < 127) ? (char)c : '.'; }
        line[n++] = '\n'; line[n] = 0;
        vga_print(line);
    }
}

int blk_shell(const char *cmd) {
    if (strcmp(cmd, "disks") == 0) {
        vga_print("Slot  Kind  Size       Access  Name\n");
        int any = 0;
        for (int i = 0; i < BLK_MAX; i++) {
            if (!devs[i].present) continue;
            any = 1;
            vga_print_int(i); vga_print("     ");
            vga_print(devs[i].kind); vga_print(strlen(devs[i].kind) < 4 ? "   " : "  ");
            vga_print_int((int)(devs[i].sectors / 2048)); vga_print(" MB");
            vga_print("     ");
            vga_print(devs[i].writable ? "rw      " : "read-only  ");
            vga_print(devs[i].name); vga_print("\n");
        }
        if (!any) vga_print("(no disks)\n");
        return 1;
    }
    if (strncmp(cmd, "blkread ", 8) == 0 || strncmp(cmd, "blkwrite ", 9) == 0) {
        int wr = cmd[3] == 'w';
        const char *s = cmd + (wr ? 9 : 8);
        uint64_t dev, lba, val = 0;
        if (!parse_num(&s, &dev) || !parse_num(&s, &lba) || (wr && !parse_num(&s, &val))) {
            vga_print(wr ? "Usage: blkwrite DEV LBA BYTE   (fills the sector with BYTE)\n" : "Usage: blkread DEV LBA\n");
            return 1;
        }
        if (!blk_present((int)dev)) { vga_print("No such disk (see: disks)\n"); return 1; }
        static uint8_t sec[512];
        if (wr) {
            if (!blk_writable((int)dev)) { vga_print("That disk is read-only (NVMe needs 'nvmewrite' on the GRUB command line)\n"); return 1; }
            memset(sec, (int)(val & 0xFF), 512);
            vga_print(blk_write((int)dev, lba, 1, sec) == 0 ? "written\n" : "write failed\n");
        } else {
            if (blk_read((int)dev, lba, 1, sec) != 0) { vga_print("read failed\n"); return 1; }
            dump_sector(sec, 128);
            vga_print("(first 128 of 512 bytes)\n");
        }
        return 1;
    }
    return 0;
}
