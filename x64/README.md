# BrackOS v1.8.0

BrackOS is an experimental 64-bit x86 hobby operating system. It boots through GRUB's Multiboot2 interface and includes a freestanding kernel, a text/graphics console, PS/2 input, process and memory-management experiments, FAT32 and BRKF storage, and a small network stack.

## Build and run

Build on Linux or WSL2 with GCC, GNU binutils, NASM, GRUB utilities, xorriso, mtools, dosfstools, and QEMU installed:

```sh
make                 # kernel.bin and user programs
make iso             # bootable kernel.iso
make run             # QEMU with FAT32 and BRKF test disks
make run-nodisk      # QEMU without test disks
```

`make -C tools` builds the host-side BRKF utilities. `make clean` preserves disk images, while `make distclean` removes them.

## Project map

| Path | Purpose |
| --- | --- |
| `src/` | Kernel source, grouped by subsystem; see [`src/README.md`](src/README.md) |
| `brkf/`, `tools/` | Portable BRKF filesystem and host utilities |
| `bcc/` | Small self-hosting C compiler and runtime |
| `bndl/`, `bndl-repo/` | Package manager and the (empty) package repository skeleton |
| `settings/` | Default settings files, installed to `/Settings` on the disk; see [`docs/OS_API.md`](docs/OS_API.md) |
| `third_party/` | Unmodified third-party code: Lua 5.5.1 (MIT license, see its `COPYRIGHT`) |
| `libc/`, `apps/` | C library for gcc-built programs (`libbrack`) and the programs that use it, including the windowed apps Pong and Calculator (installed in `/apps`); see [`docs/OS_API.md`](docs/OS_API.md) |
| `grub/` | GRUB Multiboot2 menu |
| `docs/` | Specifications and release history |

The 8x16 font is derived from DejaVu Sans Mono; its licence is in [`docs/FONT_LICENSE.txt`](docs/FONT_LICENSE.txt).

The kernel release string is defined once in `src/core/version.h`. Build support is currently documented for Linux/WSL2; QEMU and real-hardware boot should be treated as experimental and verified on the target machine.

For bndl's purpose, setup, commands, and security limitations, see [`bndl/README.md`](bndl/README.md).
