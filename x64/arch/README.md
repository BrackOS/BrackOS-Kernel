# Architecture

Contains the Multiboot2 entry and 32-to-64-bit transition, linker layout, descriptor tables and interrupt stubs, CPU port I/O helpers, paging bootstrap, and shared trap/task definitions. `boot.s`, `idt_stubs.s`, and `linker.ld` are selected explicitly by the root Makefile.
