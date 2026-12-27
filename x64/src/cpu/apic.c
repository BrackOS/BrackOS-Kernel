#include "apic.h"
#include "acpi.h"
#include "paging.h"
#include "timer.h"
#include "vga.h"
#include "serial.h"
#include "io.h"
#include "vmm.h"
#include "irqflags.h"
#include "multiboot.h"

/* Local APIC registers (byte offsets) */
#define LAPIC_ID        0x020
#define LAPIC_TPR       0x080
#define LAPIC_EOI       0x0B0
#define LAPIC_SVR       0x0F0
#define LAPIC_LVT_TIMER 0x320
#define LAPIC_LVT_LINT0 0x350
#define LAPIC_LVT_LINT1 0x360
#define LAPIC_LVT_ERROR 0x370
#define LAPIC_TIMER_INIT 0x380
#define LAPIC_TIMER_CUR  0x390
#define LAPIC_TIMER_DIV  0x3E0

#define LVT_MASKED      (1u << 16)
#define LVT_PERIODIC    (1u << 17)
#define MSR_APIC_BASE   0x1B

/* I/O APIC registers */
#define IOAPIC_REGSEL   0x00
#define IOAPIC_WIN      0x10
#define IOAPIC_VER      0x01
#define IOAPIC_REDTBL   0x10

#define TIMER_VECTOR    32            /* the existing IRQ 0 vector: timer_irq_handler runs for it */

static int active = 0;
static const char *status = "not started";
static acpi_info_t acpi;
static volatile uint32_t *lapic = 0;
static uint32_t ticks_per_10ms = 0;

/* Two ways to reach the local APIC registers. Firmware on newer machines often
 * leaves the CPU in x2APIC mode, where the memory-mapped page does not exist and
 * every register is an MSR (0x800 + offset/16) instead. */
static int x2 = 0;               /* 1 = x2APIC mode (MSR access) */
static int lapic_ok = 0;         /* register access is set up */
static uint64_t lapic_phys = 0;
static const char *cal_note = "";

static inline uint32_t lapic_read(uint32_t reg) {
    return x2 ? (uint32_t)read_msr64(0x800 + (reg >> 4)) : lapic[reg / 4];
}
static inline void lapic_write(uint32_t reg, uint32_t value) {
    if (x2) write_msr(0x800 + (reg >> 4), value);
    else lapic[reg / 4] = value;
}
static uint32_t lapic_id(void) {
    uint32_t v = lapic_read(LAPIC_ID);
    return x2 ? v : (v >> 24);
}

int apic_is_active(void) { return active; }

void lapic_eoi(void) {
    if (lapic_ok) lapic_write(LAPIC_EOI, 0);
}

/* ---- I/O APIC ---- */

static uint32_t ioapic_read(int n, uint32_t reg) {
    volatile uint32_t *base = (volatile uint32_t *)PHYS_TO_VIRT(acpi.ioapic[n].addr);
    base[IOAPIC_REGSEL / 4] = reg;
    return base[IOAPIC_WIN / 4];
}

static void ioapic_write(int n, uint32_t reg, uint32_t value) {
    volatile uint32_t *base = (volatile uint32_t *)PHYS_TO_VIRT(acpi.ioapic[n].addr);
    base[IOAPIC_REGSEL / 4] = reg;
    base[IOAPIC_WIN / 4] = value;
}

/* Which I/O APIC input (global system interrupt) does an ISA IRQ arrive on? */
static uint32_t irq_to_gsi(int irq, uint16_t *flags) {
    *flags = 0;
    for (int i = 0; i < acpi.iso_count; i++) {
        if (acpi.iso[i].source == irq) { *flags = acpi.iso[i].flags; return acpi.iso[i].gsi; }
    }
    return (uint32_t)irq;
}

static int find_ioapic(uint32_t gsi) {
    for (int i = 0; i < acpi.ioapic_count; i++) {
        uint32_t max = (ioapic_read(i, IOAPIC_VER) >> 16) & 0xFF;
        if (gsi >= acpi.ioapic[i].gsi_base && gsi <= acpi.ioapic[i].gsi_base + max) return i;
    }
    return -1;
}

static void ioapic_set_irq(int irq, int enable, int pci) {
    uint16_t flags;
    uint32_t gsi;
    if (pci) { gsi = (uint32_t)irq; flags = 0x0F; }   /* PCI INTx: GSI = IRQ line, level triggered, active low */
    else gsi = irq_to_gsi(irq, &flags);
    int io = find_ioapic(gsi);
    if (io < 0) return;
    uint32_t pin = gsi - acpi.ioapic[io].gsi_base;

    /* ISA defaults: active high, edge triggered. "conforms" (0) means the default. */
    uint32_t low = (uint32_t)(32 + irq);
    if ((flags & 3) == 3) low |= (1u << 13);          /* active low */
    if (((flags >> 2) & 3) == 3) low |= (1u << 15);   /* level triggered */
    if (!enable) low |= LVT_MASKED;

    ioapic_write(io, IOAPIC_REDTBL + 2 * pin + 1, (lapic_id() & 0xFF) << 24);  /* to this CPU (8-bit destination) */
    ioapic_write(io, IOAPIC_REDTBL + 2 * pin, low);
}

void ioapic_enable_irq(int irq)     { if (active) ioapic_set_irq(irq, 1, 0); }
void ioapic_disable_irq(int irq)    { if (active) ioapic_set_irq(irq, 0, 0); }
void ioapic_enable_irq_pci(int irq) { if (active) ioapic_set_irq(irq, 1, 1); }

/* ---- Bring-up ---- */

static int cpu_has_apic(void) {
    uint32_t a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (d >> 9) & 1;
}

static int cpu_has_x2apic(void) {
    uint32_t a = 1, b, c, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    return (c >> 21) & 1;
}

static int fail(const char *why) {
    status = why;
    vga_print("APIC: not used: ");
    vga_print(why);
    vga_print("\n");
    return 0;
}

/* Get register access going, in whichever mode firmware left the APIC in.
 * Returns NULL on success or the reason it cannot be used. */
static const char *lapic_setup(void) {
    if (lapic_ok) return NULL;
    if (!cpu_has_apic()) return "CPU has no local APIC";

    uint64_t msr = read_msr64(MSR_APIC_BASE);
    if (!(msr & (1ULL << 11))) {                              /* hardware-enable it */
        write_msr(MSR_APIC_BASE, msr | (1ULL << 11));
        msr = read_msr64(MSR_APIC_BASE);
    }
    /* "x2apic" on the GRUB command line switches to x2APIC mode (for testing it) */
    if (!(msr & (1ULL << 10)) && cpu_has_x2apic() && multiboot_cmdline_has("x2apic")) {
        write_msr(MSR_APIC_BASE, msr | (1ULL << 10));
        msr = read_msr64(MSR_APIC_BASE);
    }
    x2 = (int)((msr >> 10) & 1);

    if (!x2) {
        lapic_phys = msr & 0x000FFFFFFFFFF000ULL;             /* where the CPU decodes it: authoritative */
        if (lapic_phys < 0x400000) return "local APIC address out of range";
        if (paging_map_mmio(lapic_phys, 4096, MMIO_UC) != 0) return "cannot map the local APIC";
        lapic = (volatile uint32_t *)PHYS_TO_VIRT(lapic_phys);
    }
    lapic_ok = 1;
    return NULL;
}

/* Early step, before the 8259 is relied on: make sure its interrupts can still
 * reach the CPU. Firmware may leave LINT0 masked, in which case no PIT or
 * keyboard interrupt would ever arrive in legacy (and "noapic") mode. LINT0 as
 * ExtINT is the standard "virtual wire". NMI input stays masked. */
void apic_prepare(void) {
    if (!cpu_has_apic()) return;
    if (!(read_msr64(MSR_APIC_BASE) & (1ULL << 11))) return;     /* APIC off: the 8259 is wired to the CPU */
    if (lapic_setup() != NULL) return;
    lapic_write(LAPIC_SVR, 0x100 | APIC_SPURIOUS_VECTOR);
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_LVT_LINT0, 0x700);                          /* ExtINT, unmasked */
    lapic_write(LAPIC_LVT_LINT1, LVT_MASKED);
    lapic_write(LAPIC_LVT_ERROR, LVT_MASKED | 0xFE);
    serial_print(x2 ? "APIC: x2APIC mode, virtual wire on\n" : "APIC: xAPIC mode, virtual wire on\n");
}

/* ---- Timer calibration ----
 * The local APIC timer's speed is unknown, so measure it against something
 * with a known rate. Three independent references; all are polled, so none
 * needs a working interrupt path. Each returns APIC timer counts per 10 ms
 * (divide-by-16), or 0 if that reference is not available. */

#define PIT_HZ 1193182u

static void lapic_timer_arm(void) {
    lapic_write(LAPIC_TIMER_DIV, 0x3);                        /* divide by 16 */
    lapic_write(LAPIC_LVT_TIMER, LVT_MASKED | TIMER_VECTOR);  /* one-shot, not delivered */
    lapic_write(LAPIC_TIMER_INIT, 0xFFFFFFFFu);
}

/* PIT channel 2 (the PC speaker timer) counts 30 ms with its gate controlled
 * through port 0x61, and its output can be read back from the same port. */
static uint32_t cal_pit(void) {
    uintptr_t fl = irq_save();
    uint8_t gate = (uint8_t)(inb(0x61) & 0xFC);              /* gate off, speaker off */
    outb(0x61, gate);
    outb(0x43, 0xB0);                                        /* channel 2, lo/hi byte, mode 0 */
    uint16_t count = (uint16_t)(PIT_HZ * 30 / 1000);
    outb(0x42, (uint8_t)(count & 0xFF));
    outb(0x42, (uint8_t)(count >> 8));
    lapic_timer_arm();
    outb(0x61, (uint8_t)(gate | 1));                         /* start */
    uint32_t start = lapic_read(LAPIC_TIMER_CUR), end = start;
    int ok = 0;
    for (uint32_t t = 0; t < 5000000; t++) {
        if (inb(0x61) & 0x20) { end = lapic_read(LAPIC_TIMER_CUR); ok = 1; break; }
    }
    lapic_write(LAPIC_TIMER_INIT, 0);
    outb(0x61, gate);
    irq_restore(fl);
    if (!ok || end >= start) return 0;
    return (start - end) / 3;
}

/* HPET main counter: its tick length (femtoseconds) is in the capabilities register */
static uint32_t cal_hpet(void) {
    if (!acpi.hpet_addr) return 0;
    if (paging_map_mmio(acpi.hpet_addr, 4096, MMIO_UC) != 0) return 0;
    volatile uint64_t *h = (volatile uint64_t *)PHYS_TO_VIRT(acpi.hpet_addr);
    uint64_t cap = h[0];
    uint32_t period_fs = (uint32_t)(cap >> 32);
    if (period_fs == 0 || period_fs > 100000000u) return 0;   /* spec: at most 100 ns */
    uint64_t mask = (cap & (1ULL << 13)) ? ~0ULL : 0xFFFFFFFFULL;   /* 64-bit counter or 32-bit */
    uint64_t cfg = h[0x10 / 8];
    /* Counter on; legacy-replacement off so IRQ 0/8 stay with the PIT and RTC */
    h[0x10 / 8] = (cfg | 1) & ~2ULL;

    uint64_t wait_ticks = 20000000000000ULL / period_fs;      /* 20 ms */
    uintptr_t fl = irq_save();
    lapic_timer_arm();
    uint64_t c0 = h[0xF0 / 8] & mask, c1 = c0;
    uint32_t start = lapic_read(LAPIC_TIMER_CUR), end = start;
    int ok = 0;
    for (uint32_t t = 0; t < 5000000; t++) {
        c1 = h[0xF0 / 8] & mask;
        if (((c1 - c0) & mask) >= wait_ticks) { end = lapic_read(LAPIC_TIMER_CUR); ok = 1; break; }
    }
    lapic_write(LAPIC_TIMER_INIT, 0);
    irq_restore(fl);
    if (!ok || end >= start) return 0;
    uint64_t elapsed_ns = ((c1 - c0) & mask) * period_fs / 1000000ULL;
    if (elapsed_ns == 0) return 0;
    return (uint32_t)((uint64_t)(start - end) * 10000000ULL / elapsed_ns);
}

/* CPUID leaf 0x15 gives the core crystal frequency, which is what the local
 * APIC timer counts (before the divider) on CPUs that report it */
static uint32_t cal_cpuid(void) {
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
    if (a < 0x15) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x15u), "c"(0u));
    if (a == 0 || b == 0 || c == 0) return 0;
    return c / 16 / 100;
}

static int close_enough(uint32_t x, uint32_t y) {
    if (!x || !y) return 0;
    uint32_t hi = x > y ? x : y, lo = x > y ? y : x;
    return (hi - lo) * 20 <= hi;                              /* within 5 % */
}

static void print_cal(const char *name, uint32_t v) {
    vga_print(name);
    if (v) vga_print_int((int)v); else vga_print("n/a");
}

/* Measure with every available reference and pick a result they agree on.
 * "calpit", "calhpet" or "calcpuid" on the command line restricts it to one. */
static uint32_t calibrate_lapic_timer(void) {
    int only_pit = multiboot_cmdline_has("calpit");
    int only_hpet = multiboot_cmdline_has("calhpet");
    int only_cpuid = multiboot_cmdline_has("calcpuid");
    int any_only = only_pit || only_hpet || only_cpuid;

    uint32_t pit = (!any_only || only_pit) ? cal_pit() : 0;
    uint32_t hpet = (!any_only || only_hpet) ? cal_hpet() : 0;
    uint32_t cpuid_v = (!any_only || only_cpuid) ? cal_cpuid() : 0;

    uint32_t pick = 0;
    cal_note = "";
    if (close_enough(pit, hpet))        { pick = pit;  cal_note = "pit+hpet agree"; }
    else if (close_enough(pit, cpuid_v)) { pick = pit;  cal_note = "pit+cpuid agree"; }
    else if (close_enough(hpet, cpuid_v)){ pick = hpet; cal_note = "hpet+cpuid agree"; }
    else if (hpet)                       { pick = hpet; cal_note = pit ? "WARNING: sources disagree, using hpet" : "hpet only"; }
    else if (pit)                        { pick = pit;  cal_note = cpuid_v ? "WARNING: sources disagree, using pit" : "pit only"; }
    else if (cpuid_v)                    { pick = cpuid_v; cal_note = "cpuid only"; }

    print_cal("APIC timer counts per 10 ms: pit ", pit);
    print_cal(", hpet ", hpet);
    print_cal(", cpuid ", cpuid_v);
    vga_print(pick ? " -> " : " -> none");
    if (pick) vga_print(cal_note);
    vga_print("\n");
    return pick;
}

int apic_init(void) {
    if (active) return 1;
    const char *err = lapic_setup();
    if (err) return fail(err);

    const char *why;
    if (acpi_init(&acpi, &why) != 0) return fail(why);

    if (acpi.lapic_addr && !x2 && acpi.lapic_addr != lapic_phys) {
        vga_print("APIC: note: the ACPI table says the local APIC is at ");
        vga_print_hex(acpi.lapic_addr);
        vga_print(", the CPU says ");
        vga_print_hex((uintptr_t)lapic_phys);
        vga_print(" (using the CPU's)\n");
    }
    if (x2 && lapic_id() > 0xFE) return fail("x2APIC id too large for the I/O APIC (needs interrupt remapping)");

    /* Device registers must not be cached */
    for (int i = 0; i < acpi.ioapic_count; i++) {
        if (paging_make_uncached(acpi.ioapic[i].addr) != 0) return fail("cannot map an I/O APIC");
    }

    lapic_write(LAPIC_SVR, 0x100 | APIC_SPURIOUS_VECTOR);     /* software enable */
    lapic_write(LAPIC_TPR, 0);
    /* Keep the PIC "virtual wire" (LINT0 as ExtINT) open until the switch-over
     * below, so the 8259 keeps working while we calibrate. */
    lapic_write(LAPIC_LVT_LINT0, 0x700);
    lapic_write(LAPIC_LVT_LINT1, LVT_MASKED);
    lapic_write(LAPIC_LVT_ERROR, LVT_MASKED | 0xFE);

    ticks_per_10ms = calibrate_lapic_timer();
    if (ticks_per_10ms < 1000) return fail("local APIC timer calibration failed");

    if (acpi.pcat_compat) {                                   /* route interrupts through the APIC */
        outb(0x22, 0x70);
        outb(0x23, inb(0x23) | 1);
    }

    /* Switch over with interrupts off: the APIC timer replaces the PIT, and the
     * 8259s are silenced so nothing arrives twice. */
    uintptr_t flags = irq_save();
    lapic_write(LAPIC_LVT_TIMER, LVT_PERIODIC | TIMER_VECTOR);
    lapic_write(LAPIC_TIMER_INIT, ticks_per_10ms);
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);
    lapic_write(LAPIC_LVT_LINT0, LVT_MASKED);
    active = 1;
    status = "active";
    irq_restore(flags);

    serial_print(x2 ? "APIC: active (x2APIC)\n" : "APIC: active (xAPIC)\n");
    return 1;
}

void apic_print_info(void) {
    vga_print("Interrupt controller: ");
    vga_print(active ? "APIC (local APIC + I/O APIC)\n" : "legacy 8259 PIC\n");
    vga_print("  Status: ");
    vga_print(status);
    vga_print("\n");
    if (active) {
        vga_print(x2 ? "  Mode: x2APIC (registers are MSRs)\n  Local APIC id " : "  Mode: xAPIC (memory mapped)\n  Local APIC at ");
        if (!x2) vga_print_hex((uintptr_t)lapic_phys);
        vga_print(x2 ? "" : ", id ");
        vga_print_int((int)lapic_id());
        vga_print(", timer ");
        vga_print_int((int)ticks_per_10ms);
        vga_print(" counts per 10 ms (");
        vga_print(cal_note);
        vga_print(")\n");
        for (int i = 0; i < acpi.ioapic_count; i++) {
            vga_print("  I/O APIC ");
            vga_print_int(acpi.ioapic[i].id);
            vga_print(" at ");
            vga_print_hex(acpi.ioapic[i].addr);
            vga_print(", inputs from ");
            vga_print_int((int)acpi.ioapic[i].gsi_base);
            vga_print("\n");
        }
        vga_print("  Processors listed: ");
        vga_print_int(acpi.cpu_count);
        vga_print(" (only the boot processor is used)\n");
        for (int i = 0; i < acpi.iso_count; i++) {
            vga_print("  IRQ ");
            vga_print_int(acpi.iso[i].source);
            vga_print(" -> input ");
            vga_print_int((int)acpi.iso[i].gsi);
            vga_print("\n");
        }
    }
}
