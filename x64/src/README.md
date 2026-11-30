# Kernel source

Kernel code is organized by subsystem. The top-level Makefile discovers C sources in each module directory, includes each module directory for headers, and keeps the entry point and boot assembly explicit.

| Directory | Responsibility |
| --- | --- |
| `arch/` | Multiboot2 entry, linker script, interrupt tables, low-level CPU interfaces |
| `core/` | Kernel entry, scheduling, process/syscall glue, console utilities, version |
| `cpu/` | CPU features, ACPI, APIC, PCI, and FPU setup |
| `display/` | VGA/framebuffer console, fonts, cursor, windows, and GUI |
| `input/` | Keyboard, shared event queue, line editor; the mouse driver is isolated in `input/mouse/` |
| `memory/` | Heap, physical/virtual memory, and memory reporting |
| `net/` | Ethernet, IP protocols, DNS/DHCP, HTTP/TLS, crypto |
| `storage/` | Block devices, FAT32, VFS, BRKF integration, filesystem shell |

Add new `.c` files to the appropriate directory; the Makefile picks them up automatically. Keep headers beside their implementation and include cross-subsystem headers by their existing short names, resolved through the Makefile include paths.
