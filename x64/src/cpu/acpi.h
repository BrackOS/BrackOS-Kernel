#ifndef ACPI_H
#define ACPI_H

#include <stdint.h>

#define ACPI_MAX_IOAPICS 4
#define ACPI_MAX_ISO     16

typedef struct {
    uint32_t lapic_addr;             /* physical address of the local APIC registers */
    int      pcat_compat;            /* the board also has the legacy 8259 PICs */
    int      cpu_count;              /* enabled processors listed in the MADT */
    int      ioapic_count;
    struct { uint8_t id; uint32_t addr; uint32_t gsi_base; } ioapic[ACPI_MAX_IOAPICS];
    int      iso_count;              /* interrupt source overrides (ISA IRQ -> GSI) */
    struct { uint8_t source; uint32_t gsi; uint16_t flags; } iso[ACPI_MAX_ISO];
    uint64_t hpet_addr;              /* HPET register block (0 = no HPET table) */
    int      x2apic_cpus;            /* enabled processors listed with x2APIC ids */
} acpi_info_t;

/* Find an ACPI table by its 4-letter signature ("FACP", "HPET", ...). The
 * table is mapped (also when firmware put it above 4 GB) and its checksum
 * verified. Returns a pointer to its header, or NULL. */
const void *acpi_find_table(const char *signature, uint32_t *length);

/* RTC century register from the FADT, or 0 if the firmware does not say */
int acpi_rtc_century_register(void);

/* FADT "IA-PC boot architecture flags" (bit 1: an 8042 is present), or -1 if unknown */
int acpi_iapc_boot_flags(void);

/* Read the ACPI tables (RSDP -> RSDT/XSDT -> MADT). Returns 0 on success,
 * negative if there is no usable ACPI or MADT; `why` names the problem. */
int acpi_init(acpi_info_t *info, const char **why);

#endif
