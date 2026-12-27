#include "idt.h"
#include <stdint.h>
#include "io.h"
#include "vga.h"
#include "timer.h"
#include "gdt.h"
#include "keyboard.h"
#include "mouse.h"
#include "apic.h"
#include "sched.h"
#include "process.h"
#include "fb.h"
#include "serial.h"

#define IDT_ENTRIES 256

static idt_entry_t idt[IDT_ENTRIES] __attribute__((aligned(16)));
static idt_ptr_t idt_ptr;

// PIC (Programmable Interrupt Controller) ports
#define PIC1_CMD   0x20
#define PIC1_DATA  0x21
#define PIC2_CMD   0xA0
#define PIC2_DATA  0xA1

#define PIC_EOI    0x20

// CPU exception names, indexed by vector
static const char *const exception_names[32] = {
    "Divide error", "Debug", "Non-maskable interrupt", "Breakpoint",
    "Overflow", "Bound range exceeded", "Invalid opcode", "Device not available",
    "Double fault", "Coprocessor segment overrun", "Invalid TSS", "Segment not present",
    "Stack-segment fault", "General protection fault", "Page fault", "Reserved",
    "x87 floating-point error", "Alignment check", "Machine check", "SIMD floating-point error",
    "Virtualization", "Control protection", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "VMM communication", "Security", "Reserved"
};

static void dump_reg(const char *name, uint64_t v) {
    vga_print(name);
    vga_print("=");
    vga_print_hex(v);
    vga_print("  ");
}

// Called from isr_common. Prints what happened and halts.
void exception_handler(uintptr_t vector, uintptr_t error_code, uintptr_t ip, trap_frame_t *frame) {
    static volatile int in_exception = 0;

    /* A user program misbehaved: stop that process, keep the system running */
    if (frame && TRAP_FROM_USER(frame)) proc_user_fault(frame, vector, error_code);

    /* From here on the system is going down. Draw straight to the screen (the
     * back buffer or heap may be the thing that is broken). */
    fb_panic_mode();
    if (in_exception) {
        serial_print("\nNESTED EXCEPTION while reporting a crash, vector ");
        vga_print_int((int)vector);
        vga_print(" at ");
        vga_print_hex(ip);
        vga_print("\nSystem halted.\n");
        for (;;) asm volatile("cli; hlt");
    }
    in_exception = 1;

    vga_set_color(12, 0);  // Red text
    vga_print("\n*** KERNEL EXCEPTION ");
    vga_print_int((int)vector);
    vga_print(": ");
    vga_print(vector < 32 ? exception_names[vector] : "Unknown");
    vga_print(" ***\n  Error code: ");
    vga_print_hex(error_code);
    vga_print("\n  At address: ");
    vga_print_hex(ip);
    vga_print("\n");
    if (vector == 14) {
        uintptr_t cr2;
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
        vga_print("  Fault address (CR2): ");
        vga_print_hex(cr2);
        vga_print("\n");
        extern char stack_guard[];
        if (cr2 >= (uintptr_t)stack_guard && cr2 < (uintptr_t)stack_guard + 4096) {
            vga_print("  Kernel stack overflow (guard page hit)\n");
        } else if (cr2 < 4096) {
            vga_print("  Null pointer access\n");
        } else if (error_code & 0x10) {
            vga_print("  Tried to run non-executable memory\n");
        } else if ((error_code & 0x3) == 0x3) {
            vga_print("  Write to read-only memory\n");
        }
    }
    if (vector == 8) {
        vga_print("  Most likely a kernel stack overflow (the guard page was hit)\n");
    }

    /* Registers, so a photo of the screen is enough to debug from */
    vga_set_color(14, 0);
    if (frame) {
        dump_reg("RAX", frame->rax); dump_reg("RBX", frame->rbx); dump_reg("RCX", frame->rcx); vga_print("\n");
        dump_reg("RDX", frame->rdx); dump_reg("RSI", frame->rsi); dump_reg("RDI", frame->rdi); vga_print("\n");
        dump_reg("RBP", frame->rbp); dump_reg("RSP", frame->rsp); dump_reg("R8 ", frame->r8);  vga_print("\n");
        dump_reg("R9 ", frame->r9);  dump_reg("R10", frame->r10); dump_reg("R11", frame->r11); vga_print("\n");
        dump_reg("R12", frame->r12); dump_reg("R13", frame->r13); dump_reg("R14", frame->r14); vga_print("\n");
        dump_reg("R15", frame->r15); dump_reg("RIP", frame->rip); dump_reg("FLG", frame->rflags); vga_print("\n");
        dump_reg("CS ", frame->cs);  dump_reg("SS ", frame->ss);  vga_print("\n");
    }
    {
        uintptr_t cr0, cr3, cr4;
        __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
        __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
        __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
        dump_reg("CR0", cr0); dump_reg("CR3", cr3); dump_reg("CR4", cr4); vga_print("\n");
    }
    if (frame) {
        /* Call chain from the frame-pointer links (kernel is built without
         * -fomit-frame-pointer). Only follow pointers into low memory. */
        vga_print("Call chain: ");
        vga_print_hex(frame->rip);
        uintptr_t bp = (uintptr_t)frame->rbp;
        for (int depth = 0; depth < 8; depth++) {
            if (bp < 0x100000 || bp >= 0x100000000ULL || (bp & 7)) break;
            uintptr_t ret = ((uintptr_t *)bp)[1];
            if (ret < 0x100000 || ret >= 0x10000000) break;
            vga_print(" <- ");
            vga_print_hex(ret);
            uintptr_t next = ((uintptr_t *)bp)[0];
            if (next <= bp) break;
            bp = next;
        }
        vga_print("\n  (resolve with: addr2line -f -e kernel.elf <address>)\n");
    }
    vga_set_color(7, 0);
    vga_print("System halted.\n");
    for (;;) {
        asm volatile("cli; hlt");
    }
}

// Read the In-Service Register of one PIC (used to spot spurious IRQs)
static uint8_t pic_read_isr(uint16_t cmd_port) {
    outb(cmd_port, 0x0B);   // OCW3: read ISR
    return inb(cmd_port);
}

/* Tell the interrupt controller we are done with this interrupt */
static void send_eoi(int irq) {
    if (apic_is_active()) {
        lapic_eoi();
        return;
    }
    if (irq >= 8) outb(PIC2_CMD, PIC_EOI);    /* the slave PIC needs one too for IRQs 8-15 */
    outb(PIC1_CMD, PIC_EOI);
}

static irq_fn_t irq_table[16];

void irq_register(int irq, irq_fn_t fn) {
    if (irq >= 0 && irq < 16) irq_table[irq] = fn;
}

/* Unmask a PCI interrupt line: level triggered, so also tell the PIC's ELCR when no APIC is used */
void irq_enable_pci(int irq) {
    if (irq < 0 || irq >= 16) return;
    if (apic_is_active()) { ioapic_enable_irq_pci(irq); return; }
    uint16_t elcr = (uint16_t)(inb(0x4D0) | (inb(0x4D1) << 8));
    elcr |= (uint16_t)(1u << irq);
    outb(0x4D0, (uint8_t)elcr);
    outb(0x4D1, (uint8_t)(elcr >> 8));
    pic_enable_irq(irq);
}

void irq_handler(uintptr_t vector, trap_frame_t *frame) {
    /* The PIC is remapped so hardware IRQ n arrives as vector 32 + n */
    int irq = (int)vector - 32;

    if (apic_is_active()) {
        /* The local APIC's spurious vector needs no acknowledgement */
        if (vector == APIC_SPURIOUS_VECTOR) return;
    } else {
        /* Spurious IRQ 7 / 15: the PIC raised the line but nothing is in
         * service. Do not acknowledge IRQ 7; for IRQ 15 only the master
         * (which saw the cascade line) needs an EOI. */
        if (irq == 7 && !(pic_read_isr(PIC1_CMD) & 0x80)) {
            return;
        }
        if (irq == 15 && !(pic_read_isr(PIC2_CMD) & 0x80)) {
            outb(PIC1_CMD, PIC_EOI);
            return;
        }
    }

    switch (irq) {
        case IRQ_TIMER:
            timer_irq_handler();
            if (keyboard_irq_active()) keyboard_irq_handler();   /* catches lost keyboard/mouse interrupts */
            send_eoi(irq);               /* before the scheduler: it may switch tasks */
            sched_tick(frame);
            return;
        case IRQ_KEYBOARD:
            keyboard_irq_handler();
            break;
        case IRQ_MOUSE:
            mouse_irq_handler();
            break;
        case IRQ_ATA_DISK1:
        case IRQ_ATA_DISK2:
            /* The disk is still polled; nothing to do yet */
            break;
        default:
            if (irq >= 0 && irq < 16 && irq_table[irq]) irq_table[irq]();
            break;
    }
    send_eoi(irq);
}

// Set an IDT entry
void idt_set_entry(int index, uintptr_t handler, uint16_t selector, uint8_t type) {
    idt[index].offset_low = handler & 0xFFFF;
    idt[index].offset_mid = (handler >> 16) & 0xFFFF;
    idt[index].offset_high = (handler >> 32) & 0xFFFFFFFF;
    idt[index].selector = selector;
    idt[index].ist = 0;
    idt[index].type_attr = handler ? (type | 0x80) : 0;  // Present only if used
    idt[index].reserved = 0;
}

// Initialize PIC (Programmable Interrupt Controller)
static void pic_init(void) {
    // ICW1: Start initialization
    outb(PIC1_CMD, 0x11);
    outb(PIC2_CMD, 0x11);
    
    // ICW2: Set interrupt offsets
    outb(PIC1_DATA, 0x20);  // Master PIC: interrupts 32-39
    outb(PIC2_DATA, 0x28);  // Slave PIC: interrupts 40-47
    
    // ICW3: Set cascading
    outb(PIC1_DATA, 0x04);  // Master: slave at IRQ2
    outb(PIC2_DATA, 0x02);  // Slave: cascaded to master
    
    // ICW4: Set 8086 mode
    outb(PIC1_DATA, 0x01);
    outb(PIC2_DATA, 0x01);
    
    // Mask all interrupts for now
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

// Enable specific IRQ
void pic_enable_irq(int irq) {
    if (apic_is_active()) {                 // legacy interrupts go through the I/O APIC now
        ioapic_enable_irq(irq);
        return;
    }
    uint16_t port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    uint8_t mask = inb(port);
    mask &= ~(1 << (irq % 8));  // Clear bit to enable
    outb(port, mask);
    if (irq >= 8) {
        // Slave IRQs reach the CPU through the master's cascade line (IRQ 2)
        outb(PIC1_DATA, inb(PIC1_DATA) & ~(1 << 2));
    }
}

// Disable specific IRQ
void pic_disable_irq(int irq) {
    if (apic_is_active()) {                 // legacy interrupts go through the I/O APIC now
        ioapic_disable_irq(irq);
        return;
    }
    uint16_t port = (irq < 8) ? PIC1_DATA : PIC2_DATA;
    uint8_t mask = inb(port);
    mask |= (1 << (irq % 8));   // Set bit to disable
    outb(port, mask);
}

/* Exceptions only: no PIC, no interrupts enabled. Installed as early as
 * possible so a fault during boot is reported instead of silently rebooting
 * (a triple fault). Call again with use_ist=1 once the TSS is loaded. */
void idt_early_init(int use_ist) {
    for (int i = 0; i < 32; i++) {
        idt_set_entry(i, isr_stub_table[i], 0x08, IDT_GATE_INTERRUPT);
    }
    if (use_ist) {
        idt[8].ist = IST_DOUBLE_FAULT;
        idt[2].ist = IST_CRASH;
        idt[18].ist = IST_CRASH;
    }
    idt_ptr.limit = (sizeof(idt) - 1);
    idt_ptr.base = (uintptr_t)&idt[0];
    asm volatile("lidt %0" : : "m"(idt_ptr));
}

// Initialize IDT and PIC
void idt_init(void) {
    // Clear IDT
    for (int i = 0; i < IDT_ENTRIES; i++) {
        idt_set_entry(i, 0, 0, 0);
    }
    
    // CPU exceptions (vectors 0-31): report and halt instead of triple-faulting
    for (int i = 0; i < 32; i++) {
        idt_set_entry(i, isr_stub_table[i], 0x08, IDT_GATE_INTERRUPT);
    }

    // Double fault, NMI and machine check run on their own stacks (see gdt.c).
    // A kernel stack overflow hits the guard page, faults, and escalates to a
    // double fault that is still reported. #PF and #GP stay on the normal
    // kernel stack so a faulting user process can be stopped and the
    // scheduler can run.
    idt[8].ist = IST_DOUBLE_FAULT;
    static const int crash_vectors[] = { 2, 18 };   // NMI, #MC
    for (unsigned i = 0; i < sizeof(crash_vectors) / sizeof(crash_vectors[0]); i++) {
        idt[crash_vectors[i]].ist = IST_CRASH;
    }

    // Hardware IRQs 0-15 (vectors 32-47), including spurious IRQ 7 / 15
    for (int i = 0; i < 16; i++) {
        idt_set_entry(32 + i, irq_stub_table[i], 0x08, IDT_GATE_INTERRUPT);
    }

    // Initialize PIC
    pic_init();
    
    // Load IDT
    idt_ptr.limit = (sizeof(idt) - 1);
    idt_ptr.base = (uintptr_t)&idt[0];
    
    asm volatile("lidt %0" : : "m"(idt_ptr));
    
    // Enable interrupts
    asm volatile("sti");
    
    vga_print("IDT: Initialized\n");
}

// Disable interrupts
void interrupts_disable(void) {
    asm volatile("cli");
}

// Enable interrupts
void interrupts_enable(void) {
    asm volatile("sti");
}
