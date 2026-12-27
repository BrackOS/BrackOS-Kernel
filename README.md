# BrackOS 1.8.1

**A small, readable 64-bit x86 operating system, written from scratch in C and assembly.**

BrackOS boots through GRUB (Multiboot2) into long mode and brings up a graphics console, a text shell, a mouse-driven desktop, a preemptive multitasking kernel with user-mode processes, two filesystems, a TCP/IP stack with HTTPS, a C compiler that runs *inside* the OS, and a Lua interpreter. The whole system is small enough to read in a weekend.

![The BrackOS desktop with the Calculator and About windows open](x64/docs/desktop.png)

> **Status: experimental hobby project.** BrackOS is developed mainly in QEMU (BIOS and UEFI). Booting and keyboard input have also been confirmed on a real PC. It has no users, no permissions, and its HTTPS client does not validate certificates, so do not use it for anything that needs security. See [Known limitations](#known-limitations).

**Try it now:**

```sh
qemu-system-x86_64 -cdrom kernel.iso -boot order=d -m 512
```

Then type `gui` at the prompt.

## New in 1.8.1

* **Desktop freeze fixed.** Two faults could leave the desktop stuck with a dead keyboard: an unread PS/2 mouse byte blocking the controller, and a timer that never ticks. Both are now handled.
* **Arrow-key mouse.** Move and click the pointer from the keyboard, so the desktop is usable without a working mouse.
* **Mouse acceleration** setting.
* Fixed a false "Keyboard not ready" warning at boot.

---

## Table of contents

0. [New in 1.8.1](#new-in-181)
1. [Highlights](#highlights)
2. [What you need to boot](#what-you-need-to-boot)
3. [Quick start: boot the ISO in QEMU](#quick-start-boot-the-iso-in-qemu)
4. [QEMU recipes](#qemu-recipes)
5. [The GRUB menu](#the-grub-menu)
6. [Running on real hardware](#running-on-real-hardware)
7. [First steps in the shell](#first-steps-in-the-shell)
8. [Shell command reference](#shell-command-reference)
9. [The graphical desktop](#the-graphical-desktop)
10. [Settings](#settings)
11. [Bundled programs](#bundled-programs)
12. [Filesystems and storage](#filesystems-and-storage)
13. [Networking](#networking)
14. [Programming on BrackOS](#programming-on-brackos)
15. [Architecture overview](#architecture-overview)
16. [Building from source](#building-from-source)
17. [Repository layout](#repository-layout)
18. [Troubleshooting](#troubleshooting)
19. [Known limitations](#known-limitations)
20. [Licenses and credits](#licenses-and-credits)

---

## Highlights

| Area | What BrackOS provides |
| --- | --- |
| **Boot** | GRUB 2 with Multiboot2 on **BIOS and UEFI**, 64-bit long mode, a framebuffer at the display's native resolution (falls back to a text console on BIOS) |
| **Kernel** | Preemptive scheduler, user mode, `fork`/`execve`/`wait`, ELF loader, Linux-compatible system-call numbers, per-process address spaces |
| **Memory** | Physical page allocator, virtual-memory manager, kernel heap, 256 KB process stacks, up to 256 MB heap per process; device memory mapped uncached or write-combining, including PCI BARs above 4 GB |
| **CPU** | ACPI tables, local APIC (xAPIC and x2APIC) with I/O APIC, timer calibration against the PIT, HPET and CPUID, PCI enumeration, FPU/SSE state saved per process |
| **Input** | 8042 controller initialisation, PS/2 keyboard with line editing and history, PS/2 mouse, arrow-key mouse in the desktop, shared interrupt-safe event queue (no USB input yet) |
| **Display** | Framebuffer console with a crisp 8x16 font, double-buffered drawing with dirty-region updates |
| **Desktop** | Taskbar, Start menu, draggable windows, pinned apps, tooltips, toast messages, a Settings window with on/off switches |
| **Storage** | Block layer over IDE, **NVMe** (read-only by default) and a **RAM disk** loaded by the boot loader; FAT32 (drive `A:`) and **BRKF**, the native checksummed filesystem |
| **Network** | Intel e1000, Realtek RTL8139 and RTL8168/8111 drivers; Ethernet/ARP, IPv4, ICMP, UDP, TCP, DHCP, DNS, HTTP and HTTPS (TLS) |
| **Languages** | `cc` (a C compiler written for BrackOS that compiles itself), Lua 5.5.1, and a libc for gcc-built programs |
| **Packages** | `bndl`, a package manager that downloads, verifies, compiles and installs C-source packages |
| **Editor** | `paper`, a small built-in text editor |
| **Apps** | Pong and Calculator as windowed programs |
| **Diagnostics** | A numbered boot-stage log, a full register dump on kernel crashes, `dmesg`, `bootinfo`, `mmio` and `disks` commands |

---

## What you need to boot

### Hardware or virtual machine

| Requirement | Details |
| --- | --- |
| **CPU** | 64-bit x86 (x86-64) with long-mode support. 32-bit-only CPUs cannot run BrackOS |
| **Memory** | 512 MB is the tested configuration; less may work but is untested |
| **Firmware** | BIOS **or UEFI** (64-bit). The ISO is a hybrid GRUB 2 image: boot it as a CD/DVD or write it to a USB stick. With UEFI, Secure Boot must be off |
| **Display** | A 32-bit linear framebuffer provided by GRUB: the VBE graphics modes on BIOS, the firmware's GOP on UEFI. QEMU's default `std` VGA works |
| **Keyboard / mouse** | PS/2 (QEMU emulates both; most laptops wire the internal keyboard this way). USB and I2C input devices are **not** supported by the kernel |
| **Disk (optional)** | Two IDE disks: a FAT32 disk (`A:`) and a BRKF disk that holds `/bin`, `/apps`, `/Settings`, and the compiler. Without them the ISO's built-in 16 MB RAM disk provides the BRKF volume. NVMe SSDs are visible read-only |
| **Network (optional)** | An Intel e1000 (QEMU's default), a Realtek RTL8139 (`-nic user,model=rtl8139`) or a Realtek RTL8168/8111 Ethernet card. No Wi-Fi |

### On the host computer (to run it in QEMU)

| Tool | Notes |
| --- | --- |
| **QEMU** with `qemu-system-x86_64` | Version 6.0 or newer is recommended. Install it from your package manager or from <https://www.qemu.org/download/> |
| **The ISO** | The pre-configured ISO image provided with this release (referred to below as `kernel.iso`; use your actual file name) |
| **BRKF disk image (optional)** | `brkf.img`, if you want the desktop apps, Lua, the C compiler and `bndl`. See [Filesystems and storage](#filesystems-and-storage) |

You do **not** need GCC, NASM, GRUB tools or `make` just to run the ISO. Those are only needed to [build from source](#building-from-source).

Installing QEMU:

```sh
# Debian / Ubuntu / WSL2
sudo apt install qemu-system-x86

# Fedora
sudo dnf install qemu-system-x86

# Arch Linux
sudo pacman -S qemu-system-x86

# macOS (Homebrew)
brew install qemu

# Windows: download the installer from https://www.qemu.org/download/#windows
# and add its install folder to your PATH
```

---

## Quick start: boot the ISO in QEMU

Put `kernel.iso` in a folder, open a terminal there, and run:

```sh
qemu-system-x86_64 -cdrom kernel.iso -boot order=d -m 512 -serial stdio
```

What the options mean:

| Option | Purpose |
| --- | --- |
| `-cdrom kernel.iso` | Attach the BrackOS ISO as the CD-ROM |
| `-boot order=d` | Boot from the CD first |
| `-m 512` | Give the virtual machine 512 MB of RAM |
| `-serial stdio` | Mirror the kernel's serial log to your terminal (useful for diagnosing problems; safe to omit) |

You should see GRUB's menu, then the BrackOS console. Press **Enter** at the GRUB menu (or wait five seconds) to boot the default entry. When the `>` prompt appears, type `help`.

**Mouse and keyboard capture in QEMU.** Click inside the QEMU window to give it your mouse. Press **Ctrl + Alt + G** to release it again (GTK display) or **Ctrl + Alt** on SDL displays.

**Starting the desktop.** At the shell prompt, type:

```text
gui
```

---

## QEMU recipes

### 1. Minimal: ISO only

```sh
qemu-system-x86_64 -cdrom kernel.iso -boot order=d -m 512
```

Gives you the kernel and shell. Without a BRKF disk there is no `/bin`, no Settings folder, no Pong, no Calculator, no Lua, no compiler.

### 2. Full system: ISO, both disks and networking

This mirrors `make run` from the source tree:

```sh
qemu-system-x86_64 \
  -cdrom kernel.iso -boot order=d \
  -drive file=disk.img,format=raw,if=ide,index=0 \
  -drive file=brkf.img,format=raw,if=ide,index=1 \
  -m 512 -serial stdio \
  -netdev user,id=n0 -device e1000,netdev=n0
```

* `disk.img` is the FAT32 disk, mounted as `A:`.
* `brkf.img` is the BRKF disk with the programs and settings.
* **Always use `-boot order=d`.** The FAT32 image has its own boot sector; without this option QEMU may try to boot it first.
* Do not forget `index=0` and `index=1`. The kernel expects the FAT32 disk first and the BRKF disk second.

### 3. ISO and BRKF disk only

```sh
qemu-system-x86_64 -cdrom kernel.iso -boot order=d \
  -drive file=brkf.img,format=raw,if=ide,index=1 -m 512 \
  -netdev user,id=n0 -device e1000,netdev=n0
```

### 4. Hardware acceleration (faster)

| Host | Add this option |
| --- | --- |
| Linux | `-enable-kvm` |
| macOS (Apple silicon or Intel) | `-accel hvf` (Intel hosts only; Apple-silicon Macs run the x86-64 guest by emulation, which is slower but works) |
| Windows | `-accel whpx` (enable "Windows Hypervisor Platform" first) or leave the default software emulation |

### 5. Capture network traffic for debugging

```sh
... -object filter-dump,id=f0,netdev=n0,file=net.pcap
```

Open `net.pcap` in Wireshark.

### 6. Creating the two disk images yourself

If you were not given disk images, create a blank FAT32 disk (needs `dosfstools`) and format a BRKF disk with the host tools from the source tree:

```sh
mkfs.fat -F 32 -s 1 -C disk.img 65536        # 64 MB FAT32 test disk
make brkfdisk                                # builds brkf.img with the programs installed
```

---

## The GRUB menu

| Entry | When to use it |
| --- | --- |
| **BrackOS v1.8.1** | The normal boot. Uses the local APIC and the display's native resolution |
| **BrackOS v1.8.1 (debug: slow boot, stage pauses)** | Pauses about 1.2 seconds after each numbered boot stage so you can read or photograph it. The last stage shown is where a machine stopped |
| **BrackOS v1.8.1 (no APIC)** | Passes `noapic`, keeping the legacy 8259 interrupt controller. Use it if the normal entry hangs or misbehaves on a particular machine |
| **BrackOS v1.8.1 (debug + no APIC)** | Both of the above |
| **BrackOS v1.8.1 (safe video 1024x768)** | Forces a 1024x768 graphics mode. Try it if the normal entry gives a black screen after GRUB |

Every entry also loads the 16 MB BRKF image from the ISO as the `brkf` RAM disk (it is used only when no real second IDE disk is attached).

The menu waits five seconds, then boots the first entry. Press **e** in GRUB to edit an entry and add kernel options to the `multiboot2` line:

| Option | Effect |
| --- | --- |
| `debug` | Pause after each boot stage |
| `noapic` | Use the legacy 8259 interrupt controller instead of the APIC |
| `x2apic` | Switch the local APIC to x2APIC mode (for testing; needs a CPU that supports it) |
| `calpit`, `calhpet`, `calcpuid` | Calibrate the APIC timer against only that reference. By default all three are measured and a value they agree on is used |
| `nvmewrite` | Allow **writes** to NVMe disks. Without it NVMe disks are read-only |

---

## Running on real hardware

> **Experimental.** So far only booting and keyboard input are confirmed on physical hardware. Expect problems, and use the diagnostics described here to report them. The first target is a UEFI-only laptop (13th-generation Intel Core, NVMe SSD, PS/2 internal keyboard).

### Before you start

* **Your data is safe by default.** BrackOS never writes to NVMe disks unless you add `nvmewrite`. It does, however, mount and write FAT32/BRKF volumes it finds on the first two IDE slots (this matters only on older PCs with IDE or "compatibility mode" SATA). If in doubt, unplug other disks.
* You need a USB stick whose contents you do not mind losing, and a way to reach the firmware's boot menu.
* **Turn Secure Boot off.** The GRUB in the image is not signed.

### Writing the USB stick

The ISO is a hybrid image, so it can be written to a stick directly (this erases the stick):

```sh
sudo dd if=kernel.iso of=/dev/sdX bs=4M conv=fsync status=progress   # sdX = the stick: check with lsblk
```

On Windows use Rufus and choose **DD Image mode** when asked. Then boot from the stick through the firmware's one-time boot menu (often F9, F12 or Esc at power-on).

### What you should see

Boot is verbose on purpose. After GRUB, the screen shows a report (firmware, boot loader, display mode, memory, ACPI), then a numbered `[boot N]` line before each initialisation step. If the machine stops, **the last `[boot N]` line is where**. Choose the **debug** menu entry to slow it down enough to photograph.

Useful facts printed during boot: whether the APIC timer calibration sources agreed (`pit`, `hpet`, `cpuid`), whether an 8042 keyboard controller was found, the NVMe controller and whether it is read-only, and the network card or the IDs of unsupported ones.

If the kernel crashes, it prints the exception, all registers, the control registers and a call chain on screen, and halts. Photograph it; `addr2line -f -e kernel.elf <address>` turns the addresses into function names.

### Diagnostic commands

`bootinfo` (the boot report again), `dmesg` (everything printed so far), `apic` (interrupt mode and timer calibration), `mmio` (device mappings and cache types), `disks`, `lspci`, `ifconfig`, `cpu`, `mem`. A serial port, if the machine has one, receives a copy of everything the screen shows (115200 baud, 8N1).

### What is supported

| Area | Support on real hardware |
| --- | --- |
| Firmware | UEFI or BIOS via GRUB; Secure Boot off |
| Display | The firmware's framebuffer at its current mode (typically native resolution), 32 bits per pixel, mapped write-combining; framebuffers above 4 GB work |
| Memory | Up to 4 GB used; more is detected but left alone |
| Interrupts and timers | Local APIC in xAPIC or x2APIC mode, I/O APIC, ACPI MADT with overrides; falls back to the 8259 (`noapic`). Timer calibrated against PIT, HPET and CPUID |
| Keyboard | PS/2 (8042) with controller and keyboard initialisation, including the translation mode the key tables need |
| Mouse | PS/2 only, and not yet confirmed working on hardware. Laptop touchpads are often I2C or USB and will not work. The [arrow-key mouse](#arrow-key-mouse) works without one |
| Storage | NVMe (read-only unless `nvmewrite`), legacy IDE, and the ISO's RAM disk. No AHCI/SATA, no USB storage |
| Network | Intel e1000, Realtek RTL8139, Realtek RTL8168 family (experimental). No Wi-Fi |
| Not supported | USB devices, Wi-Fi, audio, GPU acceleration, power management, suspend, SMP (one CPU is used) |

### Reporting a problem

Note the model of the machine and the firmware settings you changed, then capture:

1. A photo of the last screen, with the `[boot N]` line or the crash dump visible (use the **debug** entry).
2. If the system reaches the shell: the output of `bootinfo`, `apic`, `mmio`, `disks`, `lspci` and `dmesg`.
3. Which GRUB entry you used, and whether **(no APIC)** or **(safe video)** changes anything.

### Verification status

| Piece | Checked in QEMU | Checked on hardware |
| --- | --- | --- |
| Booting to the shell | Yes (OVMF and SeaBIOS) | Yes (one PC) |
| Keyboard input | Yes | Yes (one PC) |
| Lost mouse interrupt and dead timer handling | Yes (faults forced) | Not confirmed |
| NVMe reads, writes, 4096-byte blocks, high BAR | Yes | No |
| RAM disk from the ISO | Yes | No |
| e1000, RTL8139 networking | Yes (DHCP, ping) | No |
| x2APIC mode | **No** (QEMU's software CPU lacks it) | No |
| RTL8168 | Driver logic against a software model only | No |
| Framebuffer above 4 GB | Mapping code only | No |

---

## First steps in the shell

After boot you land at a text shell on the framebuffer console. Commands are line-edited (arrow keys, Backspace, history).

```text
help                  list every command
ver                   print the version
info                  system summary
cpu                   CPU details
mem                   memory layout
lspci                 list PCI devices
ls                    list the current directory on A:
brkf help             commands for the BRKF disk
gui                   start the graphical desktop
```

Typical first session with the full-system disk set:

```text
> gui                    # opens the desktop; click Start, try Pong or Calculator
> settings OS/desktop    # show the desktop settings file
> run lua                # start the Lua prompt (type  os.exit()  or press Ctrl-D to leave)
> dhcp                   # request a network address
> nslookup example.org   # resolve a name
> http http://example.org
```

---

## Shell command reference

### System

| Command | Description |
| --- | --- |
| `help` | List all commands |
| `ver` | Print the BrackOS version |
| `info` | System information |
| `cpu` | CPU vendor, features and identification |
| `mem` | Memory layout from the Multiboot memory map |
| `heap` | Kernel heap statistics |
| `pmm` | Physical page-frame statistics |
| `apic` | Local APIC / interrupt controller information |
| `lspci` | Enumerate PCI devices |
| `bootinfo` | Firmware type (UEFI or BIOS), boot loader, display mode, memory and ACPI as seen at boot |
| `dmesg` | Everything the console has printed since boot (also after the screen scrolled or the desktop covered it) |
| `mmio` | Device memory mappings: framebuffer, APIC, NVMe registers, and their cache types |
| `mmiotest` | Check memory mapping above 4 GB (needs a machine or VM with more than 4 GB of RAM) |
| `disks` | List disks: slot, kind (IDE, NVMe, RAM), size, read-only or read-write, model |
| `blkread DEV LBA` | Hex dump of the first 128 bytes of a sector (DEV is the slot from `disks`) |
| `blkwrite DEV LBA BYTE` | Fill a sector with a byte value. Refused on read-only disks. A diagnostic: it destroys data |
| `time`, `date`, `uptime` | Clock and uptime |
| `sleep` | Pause for a number of seconds |
| `mouse` | Mouse driver information |
| `credits` | Project credits |
| `history`, `history clear` | Show or clear the command history |
| `repeat N CMD` | Run a command *N* times |
| `echo TEXT` | Print text |
| `clear` | Clear the screen |
| `shutdown` | Halt the machine |
| `reboot` | Restart |

### Processes and programs

| Command | Description |
| --- | --- |
| `NAME args` | Any unrecognised command is run as a program from `/bin` or `/apps/bin`, e.g. `lua`, `cc`, `bndl` (Ctrl-C stops it) |
| `run NAME args` | The same, explicit form |
| `progs` | List programs built into the kernel image (none in this release; installed programs live on the BRKF disk) |
| `ps` | List processes |
| `kill PID` | Terminate a user process |
| `crashtest KIND` | Deliberately crash a user process (`null`, `stack`, `write`, `exec`) to check that the kernel survives |

### Files (FAT32 drive `A:`)

| Command | Description |
| --- | --- |
| `fs` | Filesystem information |
| `ls [PATH]` | List a directory |
| `cd DIR` | Change directory |
| `mkdir NAME`, `rmdir DIR` | Create or remove a directory |
| `nf NAME` | Create a new empty file |
| `rm FILE` | Delete a file |
| `paper FILE` | Edit a file with the built-in editor (**Esc** saves and exits) |
| `cache`, `cache clear` | FAT32 sector-cache statistics, or empty the cache |

### BRKF disk

| Command | Description |
| --- | --- |
| `brkf help` | List the BRKF subcommands for browsing and managing the second disk |
| `brkf ...` | Operate on the BRKF volume (list, read, write, create, delete) |

### Network

| Command | Description |
| --- | --- |
| `ifconfig` | Interface status and addresses |
| `dhcp` | Obtain an address from a DHCP server |
| `ping HOST` | Send ICMP echo requests (Ctrl-C stops) |
| `nslookup HOST` | Resolve a host name |
| `http URL` | Fetch an `http://` or `https://` URL and print it |

### Settings

| Command | Description |
| --- | --- |
| `settings` | List settings files |
| `settings FILE` | Show one file, e.g. `settings OS/desktop` |
| `settings FILE NAME` | Show one value |
| `settings FILE NAME VALUE` | Change a value (saved immediately) |
| `gui` | Start the desktop (reads the settings when it starts) |

---

## The graphical desktop

Start it from the shell with `gui`. The desktop draws at the framebuffer's resolution with 32-bit colour (1024x768 in QEMU by default; larger sizes follow the display but have not been tested) and uses a PS/2 mouse and keyboard.

### Arrow-key mouse

While the desktop is running, the arrow keys drive the pointer:

| Keys | Action |
| --- | --- |
| **Arrow keys** | Move the pointer; hold to speed up |
| **Shift + arrows** | Move one pixel at a time |
| **Right Ctrl** or **Right Alt** | Left mouse button: tap to click, hold with arrows to drag |

This is on by default. While it is on, programs in desktop windows do not receive the arrow keys. Turn it off in **Settings**, or from the shell with `settings OS/desktop mouse_keys n`.

**Mouse acceleration** (0 is off, 5 is fastest, default 2) applies to both a real mouse and the arrow keys.

### Elements

| Element | Behaviour |
| --- | --- |
| **Taskbar** | At the bottom; height is configurable (24 to 64 px, default 40). Shows the Start button, pinned apps, one button per open window, and the clock |
| **Start menu** | Click **BrackOS**. Lists pinned apps, About BrackOS, System Info, Settings, and *Exit to text shell* |
| **Pinned apps** | Icon buttons next to Start. Click to launch; a bar under the icon shows the program is running; click again to show, hide or focus its window. Hover for the name |
| **Windows** | Drag by the title bar, minimise (`_`), close (`x`), click to focus. Up to 8 windows at once |
| **Task buttons** | Click to raise a window, restore a minimised one, or minimise the focused one |
| **Clock** | Time and date at the right edge; 12 or 24-hour; the date sits under the time on taller bars and beside it on shorter ones |
| **Toasts** | Brief messages above the taskbar, for example when a program cannot start or a setting cannot be saved |
| **Keyboard** | Typing goes to the focused window. **Esc** closes the Start menu, then a focused system window; with nothing open it leaves the desktop (a focused program receives Esc itself) |

### Built-in windows

* **About BrackOS**: version, short description, included third-party software and font credits.
* **System Info**: system version, display size, memory used and total, uptime, mouse driver, and whether a BRKF volume is mounted.
* **Settings**: change every desktop setting with the mouse (see below).

### Windowed programs

Programs built with libbrack can open their own windows (system calls 510 to 515). The two sample apps, **Pong** and **Calculator**, are installed in `/apps` on the BRKF disk and pinned to the taskbar by default. If a program stops before opening a window, the desktop tells you why, with the program's exit code.

---

## Settings

Settings are plain text files in `/Settings` on the BRKF disk, one `name=value` per line. Lines starting with `#` are comments. Colours are `RRGGBB` hex; yes/no values are `y` or `n`. You can edit them by hand, with the `settings` command, or through the desktop's Settings window; changes made in the window take effect immediately and are saved.

### The Settings window

| Control | Setting |
| --- | --- |
| Colour palette (ten swatches) | Background, Accent colour, Taskbar colour, Taskbar text colour |
| **-** / **+** | Taskbar height (steps of 4, range 24-64) |
| **-** / **+** | Mouse acceleration (0-5) |
| **On/off switches** | Show clock, Show date, 24-hour clock, Open at startup, Arrow-key mouse |
| **Reset to defaults** | Restore every desktop setting |

### Settings files

| File | Keys |
| --- | --- |
| `/Settings/OS/desktop.txt` | `desktop_bg_color`, `accent_color`, `taskbar_color`, `taskbar_text_color`, `taskbar_height`, `show_clock`, `show_date`, `clock_24h`, `mouse_accel`, `mouse_keys` |
| `/Settings/OS/system.txt` | `boot_to_desktop` (open the desktop right after boot) |
| `/Settings/OS/taskbar.txt` | `pinned_apps` (comma-separated list of app folder names, default `pong,calculator`) |

Example:

```text
> settings OS/desktop taskbar_height 48
> settings OS/system boot_to_desktop y
```

### Adding a pinned app

An app lives in `/apps/NAME/` and contains the program plus an `app.txt`:

```text
# Shown in the taskbar. exec is the program, icon names a built-in icon.
name=Pong
exec=/apps/pong/pong
icon=pong
```

Add `NAME` to `pinned_apps` in `taskbar.txt`. Apps without a built-in icon get a letter tile in the accent colour.

---

## Bundled programs

### Pong

A windowed single-player game against the computer. Move the paddle with the mouse or the **W/S** keys (Up/Down also work when the arrow-key mouse is off). **Space** serves, **Esc** pauses, **R** restarts, and **1 2 3** choose Easy, Normal or Hard. First to seven wins.

### Calculator

A windowed four-function calculator with percent and sign-change, operated by mouse or keyboard.

### Lua 5.5.1

The unmodified Lua interpreter, built against libbrack.

```text
> lua                   # interactive prompt (line editing is done by the kernel)
> lua script.lua a b    # run a script; arguments go to arg[1], arg[2], ...
```

`require` searches `/lib/lua/?.lua`, `/lib/lua/?/init.lua`, then the current directory. There is no `popen`, `dlopen`, or POSIX-only library support; see [`docs/OS_API.md`](docs/OS_API.md), section 11 for what works.

### cc: the BrackOS C compiler

`cc` compiles one C file (plus `#include`s) directly to a static x86-64 ELF program, with no assembler or linker. It runs on BrackOS and can compile itself.

```text
> cc /src/hello.c -o /bin/hello
> hello
```

Examples `hello.c` and `primes.c` are installed in `/src`, and the compiler's own source is in `/src/bcc`. Supported: all integer types, pointers, arrays, structs, unions, enums, typedefs, function pointers, the full statement set, the preprocessor, and a small C runtime (`stdio.h`, `stdlib.h`, `string.h`, `ctype.h`, `stdint.h`, `stdarg.h`, `stdbool.h`, `unistd.h`, `limits.h`, `assert.h`). Not supported yet: `float`/`double`, bit-fields, struct passing by value, compound literals, VLAs. Details: [`bcc/README.md`](bcc/README.md).

### bndl: the package manager

`bndl` downloads a catalogue of C-source packages, verifies every file against the catalogue's size and SHA-256 digest, compiles with `cc`, and installs the result.

```text
> bndl repo https://your.repository.example/path/
> bndl update
> bndl search
> bndl install NAME
> bndl list
> bndl remove NAME
```

Installed sources go to `/apps/NAME/src/`, programs to `/apps/bin/`, state to `/var/bndl/`. This release ships with an **empty** repository skeleton at `/repo`; see [`bndl/README.md`](bndl/README.md) and `bndl-repo/PACKAGING.txt` for creating one. **Security note:** catalogues are not signed and the HTTPS client does not verify certificates, so install only from sources you trust.

### Paper

The built-in editor: `paper FILE`. Type to edit; **Esc** saves and exits.

---

## Filesystems and storage

### Block devices and cache

The kernel reads disks through a block-device layer that numbers them in **slots** (`disks` lists them). Slots 0 and 1 have fixed roles; other disks follow:

| Slot | Role | Source |
| --- | --- | --- |
| 0 | FAT32, mounted as `A:` | Primary IDE master, else a boot-loader module named `fat` |
| 1 | BRKF, mounted at `/` for programs, apps and settings | Primary IDE slave, else the `brkf` RAM disk from the ISO |
| 2 and up | Raw access only (`blkread`, `blkwrite`) | NVMe namespaces |

A real IDE disk always wins over a RAM disk. The FAT32 driver adds a sector cache that writes through to the disk immediately (`cache` shows statistics, `cache clear` empties it).

**RAM disk.** `make iso` builds a 16 MB BRKF image (the installed programs use about 1.2 MB) and GRUB loads it into memory with `module2`. This is what lets a machine with no IDE disk, such as a modern laptop, boot to the full system. It lives in RAM: **changes, including saved settings, are lost when the machine powers off.**

**NVMe.** A polled driver (one I/O queue, 512-byte and 4096-byte logical blocks) exposes each namespace as a slot. NVMe disks are **read-only unless the `nvmewrite` kernel option is given**, because an SSD in a laptop usually holds someone's operating system. No filesystem is mounted from NVMe yet; use `blkread` to inspect it.

**Not supported:** SATA disks behind an AHCI controller (the kernel reports that a controller is present), USB storage, and NVMe hidden behind Intel RST/VMD RAID mode (set the firmware's storage mode to AHCI/NVMe).

### FAT32

A partition-less FAT32 image works as drive `A:` and is managed with `ls`, `cd`, `mkdir`, `nf`, `rm`, `rmdir`, and `paper`.

### BRKF, the BrackOS filesystem

BRKF is the native filesystem, specified in [`docs/BRKF_SPEC.txt`](docs/BRKF_SPEC.txt) (on-disk format 1.0). Its design goals are simplicity (implementable in a weekend), protection from silent corruption through checksums, no surprising limits, and a POSIX shape.

| Property | Value |
| --- | --- |
| Block size | 4096 bytes |
| Volume size | up to 16 TB (32-bit block numbers) |
| File sizes | 64-bit |
| Names | 1-255 bytes, UTF-8 recommended, case-sensitive |
| Timestamps | nanoseconds since 1970 (UTC) |
| Integrity | CRC-32 checksums; backup superblock in the last block |
| Not in version 1 | journaling, extents, compression, encryption |

The reference implementation is `brkf/brkf.c`, portable C with no OS dependencies, used by both the kernel and the host tools.

### Host tools (`tools/`)

| Tool | Purpose |
| --- | --- |
| `mkfs.brkf` | Format a BRKF image |
| `fsck.brkf` | Check a BRKF image |
| `brkf` | Copy files in and out of an image (`mkdir`, `put`, ...) |
| `mount.brkf` | Mount an image on Linux through FUSE (needs FUSE development files) |

Build them with `make -C tools`.

### Default disk layout (as built by `make brkfdisk`)

```text
/bin           lua, cc, bndl
/apps          pong/, calculator/   (program + app.txt each)
/Settings/OS   desktop.txt, system.txt, taskbar.txt
/src           hello.c, primes.c, bcc/  (the compiler's source)
/repo          package repository skeleton
/lib/lua       Lua module search path
/lua           (empty)
/docs          BRKF_SPEC.txt, README.md, LUA_COPYRIGHT.txt
/tmp           scratch space
/hello.txt     a small test file
```

---

## Networking

BrackOS has a from-scratch network stack with three Ethernet drivers behind one small interface (`src/net/nic.h`). The first card that initialises is used.

| Layer | Support |
| --- | --- |
| Link | Intel e1000 (PCI 8086:100e, 100f, 1004); Realtek RTL8139 (10ec:8139); Realtek RTL8168/8111/8411/8118, RTL8169, RTL8101/8102 (10ec:8168, 8169, 8161, 8136); Ethernet, ARP |
| Network | IPv4, ICMP echo |
| Transport | UDP, TCP |
| Services | DHCP client, DNS resolver, HTTP client, HTTPS via the built-in TLS and cryptography code |

| Driver | Status |
| --- | --- |
| e1000 | Tested in QEMU, with interrupts |
| RTL8139 | Tested in QEMU (DHCP, ping), polled |
| RTL8168 family | **Experimental.** QEMU cannot emulate this chip, so the descriptor-ring logic is tested only against a software model of it (`make test-nic`). It has not run on real silicon and skips the per-revision tuning Linux applies, relying on the firmware having brought the link up. Polled |

If no supported card is found, boot prints the vendor and device IDs of the network controllers it did see (Wi-Fi cards show up as "other"), which is what is needed to add a driver. Wi-Fi is not supported.

In QEMU use `-nic user,model=e1000` (or `model=rtl8139`). Then, at the BrackOS shell:

```text
> dhcp
> ifconfig
> nslookup example.com
> http https://example.com
```

Notes for QEMU's default user-mode network: the guest normally receives an address in `10.0.2.0/24` with the gateway at `10.0.2.2` and DNS at `10.0.2.3`. Pinging external hosts may not get replies because QEMU's user networking does not forward ICMP in every configuration; use `nslookup` or `http` to test connectivity.

**HTTPS does not verify server certificates.** Programs can use the one-call download API `brack_fetch()` (system call 500). There are no general sockets yet.

---

## Programming on BrackOS

### Running your own C programs

Three routes:

1. **On BrackOS itself** with `cc` (see above). Quick, no host tools.
2. **On your computer with GCC**, using libbrack (`libc/`) and the project's link recipe, then copy the ELF to the BRKF disk with the `brkf` host tool. This gives you the full libc (printf, scanf, malloc, stdio, math, time) and `<brack.h>` extensions.
3. **Via `bndl`** from a package repository.

### System-call interface

BrackOS uses the **Linux x86-64 system-call convention and numbers**, so many existing programs work unmodified: `rax` holds the number, arguments go in `rdi rsi rdx r10 r8 r9`, and failures return `-errno`. Implemented calls include `read`, `write`, `open`, `close`, `stat`, `lseek`, `mmap` (anonymous only), `brk`, `ioctl` (terminal), `fork`, `execve`, `wait4`, `exit`, `kill`, `uname`, `nanosleep`, `getcwd`, `chdir`, `mkdir`, `rmdir`, `unlink`, `rename`, `getdents64`, `gettimeofday`, `clock_gettime`, `getrandom` and more. BrackOS-specific calls live at 500 and above:

| Number | Call | Purpose |
| --- | --- | --- |
| 500 | `fetch` | Blocking HTTP/HTTPS download |
| 501 | `input_poll` | Raw keyboard and mouse events |
| 510-515 | `gui_create`, `gui_close`, `gui_present`, `gui_event`, `gui_set_title`, `gui_info` | Windows for programs |

### Process environment

| Item | Value |
| --- | --- |
| Executable format | Static position-independent ELF, no interpreter |
| Stack | 256 KB, fixed |
| Heap | `brk` up to 256 MB |
| Open files | 16 descriptors per process |
| Floating point | x87 and SSE2 enabled; state saved per process |
| Timer resolution | 10 ms (100 Hz) |

### Graphical applications

Programs draw into their own memory with libbrack's `canvas_*` functions (rectangles, lines, circles, and text in the 8x16 font at any integer scale) and present the picture to a window. The desktop delivers mouse and keyboard events with window-relative coordinates. Pong and Calculator in `apps/` are complete examples.

The full API reference, including the system-call table with status of each call, console modes, the C library, porting advice and compatibility promises, is in [`docs/OS_API.md`](docs/OS_API.md).

---

## Architecture overview

```text
                 ┌──────────────────────────────────────────────┐
  User mode      │  shell-launched programs · Lua · cc · bndl   │
                 │  windowed apps (Pong, Calculator)            │
                 ├──────────────────────────────────────────────┤
                 │  libbrack (C library)  ·  syscall instruction │
  ───────────────┼──────────────────────────────────────────────┼──
  Kernel mode    │  syscall layer · ELF loader · scheduler      │
                 │  VFS · FAT32 · BRKF · block cache · NVMe     │
                 │  TCP/IP · TLS · DNS · DHCP · NIC drivers     │
                 │  desktop / window manager · console · fonts  │
                 │  PMM · VMM · heap · APIC · ACPI · PCI        │
                 │  keyboard · mouse · timer · RTC · serial     │
                 ├──────────────────────────────────────────────┤
                 │  Multiboot2 entry · long-mode setup (GRUB)   │
                 └──────────────────────────────────────────────┘
```

### Source map (`src/`)

| Directory | Responsibility |
| --- | --- |
| `arch/` | Multiboot2 header and entry, linker script, interrupt descriptor tables and stubs |
| `core/` | Kernel entry and shell, scheduler, processes, system calls, ELF loader, timers and RTC, serial log, settings engine, recovery |
| `cpu/` | CPU feature discovery, FPU setup, ACPI, local APIC (xAPIC/x2APIC) and I/O APIC, PCI |
| `display/` | Framebuffer and console, font and cursor, desktop and window code, icons, program windows |
| `input/` | 8042 controller (`ps2.c`), PS/2 keyboard, event queue, line editor; `mouse/` holds the PS/2 mouse driver |
| `memory/` | Physical allocator, virtual-memory manager, kernel heap, memory reporting |
| `net/` | NIC interface (`nic.c`) and drivers (e1000, RTL8139, RTL8168), Ethernet/IP/UDP/TCP, DHCP, DNS, HTTP, TLS, cryptography, entropy |
| `storage/` | Block layer (IDE, RAM disk), NVMe driver, FAT32, BRKF integration, VFS, filesystem shell, the Paper editor |

### Boot sequence

1. GRUB (BIOS or UEFI) loads `kernel.bin` and the `brkf` RAM-disk module through Multiboot2 and sets a graphics mode.
2. `boot.s` enters 64-bit long mode with the first 4 GB identity-mapped, leaving a trace on COM1 (`S`, `P`, `L`) in case the machine dies before the console exists.
3. `kmain` sets up the framebuffer console (mapped write-combining, even above 4 GB), prints the boot report, and installs exception handlers before anything else can fault.
4. Each later step is announced as a numbered `[boot N]` stage: GDT/TSS, page tables, physical memory and heap, back buffer, address spaces and scheduler, input, interrupts (PIC, with the APIC virtual wire kept open), timer and RTC, APIC (ACPI tables, timer calibration), mouse, PCI, disks, network, FAT32, shell.
5. The BRKF volume (real disk or RAM disk), if present, is mounted and settings are read. If `boot_to_desktop` is on, the desktop starts; otherwise the shell prompt appears.

---

## Building from source

Building is supported on Linux and WSL2.

```sh
sudo apt install build-essential nasm binutils grub-pc-bin grub-efi-amd64-bin grub-common xorriso mtools dosfstools qemu-system-x86 ovmf
```

| Target | Result |
| --- | --- |
| `make` | `kernel.bin` |
| `make iso` | Bootable hybrid BIOS + UEFI `kernel.iso` with the 16 MB RAM-disk image inside. Fails with a clear message if the UEFI GRUB modules are missing |
| `make disk` | 64 MB FAT32 test disk `disk.img` |
| `make brkfdisk` | `brkf.img` with Lua, the compiler, apps, settings and sources installed |
| `make run` | Build everything and start QEMU with both disks and networking |
| `make run-nodisk` | Start QEMU with the ISO only |
| `make run-uefi` | Start QEMU with UEFI firmware (OVMF), like a modern PC |
| `make test-nic` | Host-side test of the RTL8168 driver against a software model of the chip |
| `make apps` | Build the libbrack programs (Lua, Pong, Calculator) |
| `make libc` | Build `libc/build/libbrack.a` |
| `make bcc-host` | Build the compiler for the host |
| `make bndl-index` | Refresh `bndl-repo/index.json` |
| `make clean` | Remove build products (disk images are kept) |
| `make distclean` | Also remove the disk images |

Override a tool with `make CC=x86_64-elf-gcc`. The default disk size can be changed with `DISK_KB=` and `BRKF_MB=`; the RAM-disk image in the ISO is sized with `BRKF_RAM_MB=` (default 16).

The kernel release string lives in `src/core/version.h`.

---

## Repository layout

| Path | Purpose |
| --- | --- |
| `src/` | Kernel source, grouped by subsystem ([`src/README.md`](src/README.md)) |
| `brkf/`, `tools/` | Portable BRKF filesystem and host utilities; `tools/test_rtl8168.c` is the RTL8168 driver test |
| `bcc/` | The C compiler and its runtime ([`bcc/README.md`](bcc/README.md)) |
| `bndl/`, `bndl-repo/` | Package manager and repository skeleton |
| `libc/`, `apps/` | libbrack and the programs that use it: Lua port, Pong, Calculator |
| `settings/` | Default settings files installed to `/Settings` |
| `third_party/` | Unmodified third-party code: Lua 5.5.1 |
| `grub/` | GRUB menu (entries, video setup, the RAM-disk module) |
| `docs/` | BRKF specification, application API, font licence |

---

## Troubleshooting

| Symptom | Likely cause and fix |
| --- | --- |
| QEMU shows "No bootable device" | The ISO path is wrong, or `-boot order=d` is missing |
| QEMU tries to boot the FAT32 disk | Add `-boot order=d` so the CD is tried first |
| Black screen after GRUB | Try the **(no APIC)** entry; check the `-serial stdio` output for the last message |
| Text-only console instead of 1024x768 | The graphics mode was not available; use QEMU's default `-vga std` |
| `gui` works but no Pong or Calculator | The BRKF disk is not attached, or is attached at the wrong index (it must be `index=1`) |
| `settings` says "none found" | No BRKF disk, or no `/Settings` folder on it |
| A setting "could not be saved" | The BRKF disk is read-only or full; the change lasts until you leave the desktop |
| `dhcp` times out | In QEMU add `-nic user,model=e1000` (or `model=rtl8139`). On real hardware run `ifconfig`; "no network interface" means no supported Ethernet card was found (Wi-Fi is not supported) |
| Mouse stuck inside the QEMU window | Press Ctrl + Alt + G to release it |
| Mouse does not move | Use the [arrow-key mouse](#arrow-key-mouse). In QEMU, click inside the window first |
| Boot says "the timer is not ticking" | The desktop still responds, but the clock and program timing will be wrong. Try the **(no APIC)** entry and report the machine model |
| Very slow | Add `-enable-kvm` (Linux), `-accel hvf` or `-accel whpx`; software emulation is slow |
| Hang during boot on a particular host | Try the **(no APIC)** entry, then the **debug** entry and note the last `[boot N]` stage |
| Black screen after GRUB on a real PC | Try the **(safe video 1024x768)** entry; read [Running on real hardware](#running-on-real-hardware) |
| `disks` shows no NVMe disk | The firmware may be in Intel RST/VMD (RAID) mode: switch the storage mode to AHCI/NVMe. The boot log says when a RAID controller was seen |
| `disks` shows a disk as read-only | NVMe disks are read-only on purpose; add `nvmewrite` to the kernel line to allow writes |
| Settings or files vanish after a reboot on real hardware | The BRKF volume is the RAM disk from the ISO, which is not saved |
| Keyboard does not respond on real hardware | The boot log line starting `PS/2:` says whether an 8042 controller was found. USB keyboards are not supported |

---

## Known limitations

* **Experimental.** Verified mainly in QEMU; on physical hardware there may still be issues.
* **BRKF is hopelessly broken** It was added in the early stages while BrackOS only worked in QEMU, but is now terribly outdated and never works. (Besides, there is now networking if booting natively)
* **No security model.** There are no users or permissions (`getuid` is always 0), signals only terminate, and `chmod`/`chown` do not exist.
* **HTTPS without certificate validation.** Anyone able to intercept the connection can impersonate a server. `bndl` catalogues are unsigned.
* **No USB, no Wi-Fi, no AHCI.** Input must be PS/2 (no USB keyboards, mice or I2C touchpads); storage is IDE, a RAM disk or read-only NVMe (no SATA/AHCI, no USB sticks); networking is wired Intel e1000 or Realtek.
* **RAM above 4 GB is not used** (it is detected and reported). Memory below 4 GB is enough for everything BrackOS does.
* **The RTL8168 and x2APIC code paths are untested on real hardware** (neither can be exercised in QEMU without KVM or the chip).
* **No threads, sockets or pipes.** `clone`, `futex`, `socket`, `pipe`, `dup`, `select` and `poll` return `ENOSYS`; programs cannot redirect a child's output.
* **Signals are not delivered** to handlers; any non-zero signal terminates the target.
* **Fixed 256 KB process stack**; overflowing it kills the process.
* **One processor.** The kernel starts only the boot CPU; there is no multi-core scheduling.
* **Secure Boot is not supported.** The GRUB in the image is unsigned; turn Secure Boot off.
* **Timers have 10 ms resolution** and there are no time zones (everything is UTC).
* **`cc` has no floating point yet.**

---

## Licenses and credits

* **BrackOS** is an original hobby project by Jack Cortines, Brent R, and Jayden Lenz.
* **Lua 5.5.1**, Copyright (C) 1994-2026 Lua.org, PUC-Rio, is included unmodified under the MIT license (`third_party/lua-5.5.1/COPYRIGHT`, also installed as `/docs/LUA_COPYRIGHT.txt`).
* **Font:** the 8x16 glyph bitmaps are derived from **DejaVu Sans Mono** (Bitstream Vera licence); see [`docs/FONT_LICENSE.txt`](docs/FONT_LICENSE.txt).
* **GRUB 2** (GPLv3) is used as the bootloader and is not modified by this project.

For deeper reading: [`docs/OS_API.md`](docs/OS_API.md) (programming interface), [`docs/BRKF_SPEC.txt`](docs/BRKF_SPEC.txt) (filesystem format), [`bcc/README.md`](bcc/README.md) (compiler), [`bndl/README.md`](bndl/README.md) (package manager), [`src/README.md`](src/README.md) (kernel layout).
