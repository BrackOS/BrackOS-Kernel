#include "bootlog.h"
#include "vga.h"
#include "serial.h"
#include "multiboot.h"
#include "fb.h"
#include "io.h"
#include "heap.h"
#include <stdint.h>

#define MB_TAG_CMDLINE     1
#define MB_TAG_BOOTLOADER  2
#define MB_TAG_EFI64       12
#define MB_TAG_EFI32       11
#define MB_TAG_EFI_NOEXIT  18

static int stage_no = 0;
static int pause_stages = -1;       /* -1 = not looked at the command line yet */

static void print_dec(uint64_t v) {
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) { vga_print("0"); return; }
    while (v && i > 0) { buf[--i] = (char)('0' + (v % 10)); v /= 10; }
    vga_print(&buf[i]);
}

/* Fixed delay using PIT channel 2 in one-shot mode: no interrupts needed.
 * Bounded, so a missing PIT cannot hang the boot. */
void boot_delay_ms(unsigned ms) {
    while (ms) {
        unsigned chunk = ms > 40 ? 40 : ms;
        uint16_t count = (uint16_t)((1193182u * chunk) / 1000u);
        uint8_t gate = (uint8_t)(inb(0x61) & 0xFC);      /* gate off, speaker off */
        outb(0x61, gate);
        outb(0x43, 0xB0);                                /* ch 2, lobyte/hibyte, mode 0 */
        outb(0x42, (uint8_t)(count & 0xFF));
        outb(0x42, (uint8_t)(count >> 8));
        outb(0x61, (uint8_t)(gate | 1));                 /* start counting */
        for (unsigned t = 0; t < 4000000 && !(inb(0x61) & 0x20); t++) { }
        ms -= chunk;
    }
}

void boot_stage(const char *name) {
    if (pause_stages < 0) pause_stages = multiboot_cmdline_has("debug") ? 1 : 0;
    stage_no++;
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_print("[boot ");
    print_dec((uint64_t)stage_no);
    vga_print("] ");
    vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_print(name);
    vga_print("\n");
    if (pause_stages) boot_delay_ms(1200);
}

static const char *tag_string(uint32_t type) {
    const uint32_t *t = (const uint32_t *)multiboot_find_tag(type);
    return t ? (const char *)(t + 2) : (const char *)0;     /* text follows type and size */
}

void boot_report(void) {
    const char *s;
    int efi = multiboot_find_tag(MB_TAG_EFI64) || multiboot_find_tag(MB_TAG_EFI32);

    vga_print("Firmware:   ");
    vga_print(efi ? (multiboot_find_tag(MB_TAG_EFI64) ? "UEFI (64-bit)" : "UEFI (32-bit)") : "BIOS");
    vga_print("\n");
    if ((s = tag_string(MB_TAG_BOOTLOADER))) { vga_print("Bootloader: "); vga_print(s); vga_print("\n"); }
    if ((s = tag_string(MB_TAG_CMDLINE)) && *s) { vga_print("Cmdline:    "); vga_print(s); vga_print("\n"); }

    vga_print("Display:    ");
    if (fb.available) {
        print_dec(fb.width); vga_print("x"); print_dec(fb.height);
        vga_print("x"); print_dec(fb.bpp);
        vga_print(", pitch "); print_dec(fb.pitch);
        vga_print(", at "); vga_print_hex((uintptr_t)fb.buffer);
        vga_print(", R"); print_dec(fb.red_pos);
        vga_print(" G"); print_dec(fb.green_pos);
        vga_print(" B"); print_dec(fb.blue_pos);
        vga_print("\n");
    } else {
        vga_print("VGA text mode (no framebuffer from the boot loader)\n");
    }

    const mb_mmap_tag_t *mm = (const mb_mmap_tag_t *)multiboot_find_tag(MB_TAG_MMAP);
    vga_print("Memory:     ");
    if (!mm || mm->entry_size == 0) {
        vga_print("no memory map!\n");
    } else {
        uint32_t count = (mm->size - sizeof(mb_mmap_tag_t)) / mm->entry_size;
        const uint8_t *base = (const uint8_t *)mm + sizeof(mb_mmap_tag_t);
        uint64_t usable = 0, high = 0;
        for (uint32_t i = 0; i < count; i++) {
            const mb_mmap_entry_t *e = (const mb_mmap_entry_t *)(base + i * mm->entry_size);
            if (e->type != MB_MEM_AVAILABLE) continue;
            usable += e->length;
            if (e->base + e->length > 0x100000000ULL) {
                uint64_t lo = e->base < 0x100000000ULL ? 0x100000000ULL : e->base;
                high += e->base + e->length - lo;
            }
        }
        print_dec(usable >> 20); vga_print(" MB usable in "); print_dec(count); vga_print(" regions");
        if (high) { vga_print(" ("); print_dec(high >> 20); vga_print(" MB above 4 GB, not used yet)"); }
        vga_print("\n");
    }
    vga_print("ACPI:       ");
    vga_print(multiboot_find_tag(MB_TAG_ACPI_NEW) ? "RSDP 2.0+ from firmware"
              : multiboot_find_tag(MB_TAG_ACPI_OLD) ? "RSDP 1.0 from firmware" : "no RSDP passed by the boot loader");
    vga_print("\n");
}

void boot_dmesg(void) {
    const size_t cap = 32768;
    char *buf = (char *)kmalloc(cap);
    if (!buf) { vga_print("dmesg: out of memory\n"); return; }
    klog_snapshot(buf, cap);
    klog_enable(0);                 /* do not log the dump into the log */
    vga_print(buf);
    klog_enable(1);
    kfree(buf);
}
