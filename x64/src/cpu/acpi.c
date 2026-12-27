#include "acpi.h"
#include "multiboot.h"
#include "vmm.h"
#include "string.h"
#include "paging.h"

typedef struct {
    char     signature[8];
    uint8_t  checksum;
    char     oem[6];
    uint8_t  revision;
    uint32_t rsdt_addr;
    /* ACPI 2.0+ */
    uint32_t length;
    uint64_t xsdt_addr;
    uint8_t  ext_checksum;
    uint8_t  reserved[3];
} __attribute__((packed)) rsdp_t;

typedef struct {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem[6];
    char     oem_table[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} __attribute__((packed)) sdt_header_t;

#define PHYS_LIMIT 0x100000000ULL      /* the kernel identity-maps the first 4 GB */

static int checksum_ok(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint8_t sum = 0;
    for (size_t i = 0; i < n; i++) sum = (uint8_t)(sum + b[i]);
    return sum == 0;
}

/* Firmware may put tables anywhere, including above 4 GB where the boot page
 * tables do not reach. Map them (cached, read-only use) before touching them. */
static int ensure_mapped(uint64_t phys, uint64_t len) {
    if (phys + len <= PHYS_LIMIT) return 0;
    return paging_map_mmio(phys, len, MMIO_WB);
}

static const sdt_header_t *map_table(uint64_t phys) {
    if (phys == 0) return NULL;
    if (ensure_mapped(phys, sizeof(sdt_header_t)) != 0) return NULL;
    const sdt_header_t *h = (const sdt_header_t *)PHYS_TO_VIRT(phys);
    if (h->length < sizeof(sdt_header_t) || h->length > 16u * 1024 * 1024) return NULL;
    if (ensure_mapped(phys, h->length) != 0) return NULL;
    if (!checksum_ok(h, h->length)) return NULL;
    return h;
}

/* GRUB hands us a copy of the RSDP; otherwise search the BIOS area */
static const rsdp_t *find_rsdp(void) {
    const uint8_t *tag = (const uint8_t *)multiboot_find_tag(MB_TAG_ACPI_NEW);
    if (!tag) tag = (const uint8_t *)multiboot_find_tag(MB_TAG_ACPI_OLD);
    if (tag) {
        const rsdp_t *r = (const rsdp_t *)(tag + 8);       /* after the tag's type and size */
        if (memcmp(r->signature, "RSD PTR ", 8) == 0 && checksum_ok(r, 20)) return r;
    }
    for (uint64_t a = 0xE0000; a < 0x100000; a += 16) {
        const rsdp_t *r = (const rsdp_t *)PHYS_TO_VIRT(a);
        if (memcmp(r->signature, "RSD PTR ", 8) == 0 && checksum_ok(r, 20)) return r;
    }
    return NULL;
}

static const sdt_header_t *root_table = NULL;
static int root_wide = 0;
static int root_tried = 0;

/* Locate the RSDT/XSDT once */
static int acpi_root(const char **why) {
    if (root_table) return 0;
    if (root_tried) { *why = "bad RSDT/XSDT"; return -1; }
    root_tried = 1;
    const rsdp_t *rsdp = find_rsdp();
    if (!rsdp) { *why = "no ACPI RSDP"; return -1; }
    if (rsdp->revision >= 2 && rsdp->xsdt_addr) {
        root_table = map_table(rsdp->xsdt_addr);
        root_wide = (root_table != NULL);
    }
    if (!root_table) root_table = map_table(rsdp->rsdt_addr);
    if (!root_table) { *why = "bad RSDT/XSDT"; return -1; }
    return 0;
}

const void *acpi_find_table(const char *signature, uint32_t *length) {
    const char *why;
    if (acpi_root(&why) != 0) return NULL;
    size_t entry_size = root_wide ? 8 : 4;
    size_t count = (root_table->length - sizeof(sdt_header_t)) / entry_size;
    const uint8_t *entries = (const uint8_t *)root_table + sizeof(sdt_header_t);
    for (size_t i = 0; i < count; i++) {
        uint64_t p = 0;
        memcpy(&p, entries + i * entry_size, entry_size);   /* little endian: low bytes first */
        const sdt_header_t *h = map_table(p);
        if (h && memcmp(h->signature, signature, 4) == 0) {
            if (length) *length = h->length;
            return h;
        }
    }
    return NULL;
}

/* FADT (signature "FACP"): the century register is a byte at offset 108 */
int acpi_rtc_century_register(void) {
    uint32_t len = 0;
    const uint8_t *f = (const uint8_t *)acpi_find_table("FACP", &len);
    if (!f || len < 109) return 0;
    uint8_t reg = f[108];
    return (reg >= 0x0E && reg < 0x80) ? reg : 0;     /* 0..0x0D are the clock registers themselves */
}

int acpi_iapc_boot_flags(void) {
    uint32_t len = 0;
    const uint8_t *f = (const uint8_t *)acpi_find_table("FACP", &len);
    if (!f || len < 111 || f[8] < 2) return -1;            /* field exists from FADT revision 2 */
    return (int)(f[109] | (f[110] << 8));
}

int acpi_init(acpi_info_t *info, const char **why) {
    memset(info, 0, sizeof(*info));
    const char *dummy;
    if (!why) why = &dummy;
    if (acpi_root(why) != 0) return -1;

    uint32_t madt_len = 0;
    const sdt_header_t *madt = (const sdt_header_t *)acpi_find_table("APIC", &madt_len);
    if (!madt) { *why = "no MADT"; return -1; }
    if (madt->length < sizeof(sdt_header_t) + 8) { *why = "short MADT"; return -1; }

    /* HPET (optional): a second time source for calibrating the APIC timer */
    {
        uint32_t hlen = 0;
        const uint8_t *h = (const uint8_t *)acpi_find_table("HPET", &hlen);
        if (h && hlen >= 56 && h[40] == 0) {                  /* address space 0 = system memory */
            uint64_t a; memcpy(&a, h + 44, 8);
            info->hpet_addr = a;
        }
    }

    const uint8_t *m = (const uint8_t *)madt;
    uint32_t lapic, flags;
    memcpy(&lapic, m + 36, 4);
    memcpy(&flags, m + 40, 4);
    info->lapic_addr = lapic;
    info->pcat_compat = flags & 1;

    for (uint32_t off = 44; off + 2 <= madt->length; ) {
        uint8_t type = m[off], len = m[off + 1];
        if (len < 2 || off + len > madt->length) break;
        if (type == 0 && len >= 8) {                         /* processor local APIC */
            if (m[off + 4] & 1) info->cpu_count++;           /* enabled */
        } else if (type == 9 && len >= 16) {                 /* processor local x2APIC */
            if (m[off + 8] & 1) { info->cpu_count++; info->x2apic_cpus++; }
        } else if (type == 1 && len >= 12) {                 /* I/O APIC */
            if (info->ioapic_count < ACPI_MAX_IOAPICS) {
                int k = info->ioapic_count++;
                info->ioapic[k].id = m[off + 2];
                memcpy(&info->ioapic[k].addr, m + off + 4, 4);
                memcpy(&info->ioapic[k].gsi_base, m + off + 8, 4);
            }
        } else if (type == 2 && len >= 10) {                 /* interrupt source override */
            if (info->iso_count < ACPI_MAX_ISO) {
                int k = info->iso_count++;
                info->iso[k].source = m[off + 3];
                memcpy(&info->iso[k].gsi, m + off + 4, 4);
                memcpy(&info->iso[k].flags, m + off + 8, 2);
            }
        } else if (type == 5 && len >= 12) {                 /* local APIC address override (64-bit) */
            uint64_t a; memcpy(&a, m + off + 4, 8);
            if (a < PHYS_LIMIT) info->lapic_addr = (uint32_t)a;
        }
        off += len;
    }

    if (info->ioapic_count == 0) { *why = "no I/O APIC in the MADT"; return -1; }
    if (info->lapic_addr == 0) { *why = "no local APIC address"; return -1; }
    return 0;
}
