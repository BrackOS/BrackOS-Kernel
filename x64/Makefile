# BrackOS build
#
# Build on Linux or WSL2 (Ubuntu/Debian). Install the tools with:
#   sudo apt install build-essential nasm binutils grub-pc-bin grub-common xorriso mtools dosfstools qemu-system-x86
#
# This produces kernel.bin, an x86-64 (long mode) kernel, and kernel.iso
# (GRUB, Multiboot2). Needs a CPU with 64-bit support.
#
# Override any tool from the command line, e.g. `make CC=x86_64-elf-gcc`.

CC            ?= gcc
AS            = nasm
LD            ?= ld
OBJCOPY       ?= objcopy
GRUB_MKRESCUE ?= grub-mkrescue
QEMU          ?= qemu-system-x86_64
DISK          ?= disk.img
# Test disk size in KB (65536 = 64 MB)
DISK_KB       ?= 65536
BRKF_IMG      ?= brkf.img

# Programs. Defined here, before the rules that list them as prerequisites.
APP_PROGS   =                                    # console programs: apps/NAME.c becomes /bin/NAME
SETTINGS_FILES = $(wildcard settings/OS/*.txt)
GUI_APPS    = pong calculator                    # windowed programs, installed as /apps/NAME/NAME
GUI_APP_ELFS = $(foreach a,$(GUI_APPS),apps/$(a)/$(a).elf)
GUI_APP_FILES = $(wildcard apps/*/app.txt)
APP_ELFS    = $(APP_PROGS:%=apps/%.elf)
ALL_APP_ELFS = $(APP_ELFS) apps/lua.elf $(GUI_APP_ELFS)
BRKF_MB       ?= 64

CFLAGS    = -ffreestanding -fno-stack-protector -fno-builtin -fno-pic -fno-pie \
            -mno-red-zone -mno-sse -mno-mmx -mno-80387 -m64 -Wall -Wextra -MMD -MP -DBRKF_KERNEL \
            -Isrc/arch -Isrc/core -Isrc/cpu -Isrc/display -Isrc/input -Isrc/input/mouse -Isrc/memory -Isrc/net -Isrc/storage
LDFLAGS   = -T src/arch/linker.ld -nostdlib -z noexecstack
ASFLAGS   = -f elf64

# Source files are grouped by subsystem; keep the shell kernel entry explicit.
SRC_DIRS = src/arch src/core src/cpu src/display src/input src/input/mouse src/memory src/net src/storage
BOOT     = src/arch/boot.s
IDT_ASM  = src/arch/idt_stubs.s
KERNEL   = src/core/kernel.c
SOURCES  = $(foreach dir,$(SRC_DIRS),$(wildcard $(dir)/*.c))
SOURCES := $(filter-out $(KERNEL),$(SOURCES)) brkf/brkf.c

OBJS       = $(BOOT:.s=.o) $(IDT_ASM:.s=.o) $(KERNEL:.c=.o) $(SOURCES:.c=.o)
KERNEL_ELF = kernel.elf
KERNEL_BIN = kernel.bin

ISO = kernel.iso

.PHONY: libc apps all clean distclean rebuild iso run run-uefi run-nodisk disk newdisk brkfdisk newbrkf brkf-tools

all: $(KERNEL_BIN)

%.o: %.s
	$(AS) $(ASFLAGS) -o $@ $<

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

$(KERNEL_ELF): $(OBJS)
	$(LD) $(LDFLAGS) -o $@ $^

$(KERNEL_BIN): $(KERNEL_ELF)
	$(OBJCOPY) -O binary $^ $@

# --- ISO ---
# The ISO carries a small BRKF disk image (the OS's programs, 16 MB) that GRUB
# loads into RAM: machines without an IDE disk (nearly all current laptops) then
# still have the full system. Changes to it are lost at power-off.
BRKF_RAM_IMG = brkf_ram.img
BRKF_RAM_MB ?= 16

iso: $(KERNEL_BIN)
	$(MAKE) --no-print-directory BRKF_IMG=$(BRKF_RAM_IMG) BRKF_MB=$(BRKF_RAM_MB) $(BRKF_RAM_IMG)
	rm -rf iso
	mkdir -p iso/boot/grub
	cp $(KERNEL_BIN) iso/boot/kernel.bin
	cp $(BRKF_RAM_IMG) iso/boot/brkf.img
	cp grub/grub.cfg iso/boot/grub/grub.cfg
	@# grub-mkrescue silently makes a BIOS-only ISO if the EFI modules are missing
	@test -d /usr/lib/grub/x86_64-efi || { echo "ERROR: UEFI GRUB modules missing. Install: sudo apt install grub-efi-amd64-bin mtools xorriso (and grub-pc-bin)"; exit 1; }
	$(GRUB_MKRESCUE) -o $(ISO) iso
	@xorriso -indev $(ISO) -report_el_torito plain 2>/dev/null | grep -qi EFI \
	  && echo "ISO ok: boots on BIOS and UEFI ($(ISO))" \
	  || { echo "ERROR: $(ISO) has no UEFI boot image"; exit 1; }

# --- Test disk (a partition-less FAT32 image, mounted by the kernel as A:) ---
# Needs dosfstools (mkfs.fat); mtools (mcopy) is used to add HELLO.TXT.
disk: $(DISK)

$(DISK):
	@command -v mkfs.fat >/dev/null || { echo "mkfs.fat not found: sudo apt install dosfstools"; exit 1; }
	rm -f $@
	mkfs.fat -F 32 -s 1 -C $@ $(DISK_KB)
	@printf 'Hello from BrackOS!\n' > hello.tmp
	-mcopy -i $@ hello.tmp ::HELLO.TXT
	@rm -f hello.tmp

# Throw away the test disk and make a fresh one
newdisk:
	rm -f $(DISK)
	$(MAKE) $(DISK)

# --- BRKF disk (the second IDE disk): formatted with the host tool and filled
# with the user programs under /bin. Needs only gcc. ---
brkf-tools:
	$(MAKE) -C tools mkfs.brkf fsck.brkf brkf

$(BRKF_IMG): $(ALL_APP_ELFS) $(SETTINGS_FILES) $(GUI_APP_FILES) bcc/cc.elf bndl/bndl.elf $(shell find bndl-repo -type f) brkf/brkf.c tools/mkfs_brkf.c tools/brkf_tool.c
	$(MAKE) -C tools mkfs.brkf brkf
	rm -f $@
	tools/mkfs.brkf -L BrackOS -s $(BRKF_MB)M $@
	tools/brkf $@ mkdir /bin
	for p in $(APP_PROGS); do tools/brkf $@ put apps/$$p.elf /bin/$$p || exit 1; done
	tools/brkf $@ put apps/lua.elf /bin/lua
	tools/brkf $@ mkdir /lua
	tools/brkf $@ mkdir /apps
	for a in $(GUI_APPS); do tools/brkf $@ mkdir /apps/$$a && tools/brkf $@ put apps/$$a/$$a.elf /apps/$$a/$$a && tools/brkf $@ put apps/$$a/app.txt /apps/$$a/app.txt || exit 1; done
	tools/brkf $@ mkdir /Settings
	tools/brkf $@ mkdir /Settings/OS
	for f in $(SETTINGS_FILES); do tools/brkf $@ put $$f /Settings/$${f#settings/} || exit 1; done
	tools/brkf $@ mkdir /tmp
	tools/brkf $@ mkdir /lib
	tools/brkf $@ mkdir /lib/lua
	tools/brkf $@ put bcc/cc.elf /bin/cc
	tools/brkf $@ mkdir /src
	tools/brkf $@ put bcc/examples/hello.c /src/hello.c
	tools/brkf $@ put bcc/examples/primes.c /src/primes.c
	tools/brkf $@ put bndl/bndl.elf /bin/bndl
	tools/brkf $@ mkdir /repo
	for d in $$(cd bndl-repo && find . -mindepth 1 -type d | sort); do tools/brkf $@ mkdir /repo/$${d#./} || exit 1; done
	for f in $$(cd bndl-repo && find . -type f | sort); do tools/brkf $@ put bndl-repo/$${f#./} /repo/$${f#./} || exit 1; done
	tools/brkf $@ mkdir /src/bcc
	for f in main.c util.c lex.c pp.c parse.c codegen.c os_brack.c rt_embed.c bcc.h selfhost.c; do tools/brkf $@ put bcc/$$f /src/bcc/$$f || exit 1; done
	tools/brkf $@ mkdir /docs
	tools/brkf $@ put docs/BRKF_SPEC.txt /docs/BRKF_SPEC.txt
	tools/brkf $@ put README.md /docs/README.md
	tools/brkf $@ put third_party/lua-5.5.1/COPYRIGHT /docs/LUA_COPYRIGHT.txt
	printf 'Hello from BRKF!\n' > hello.tmp && tools/brkf $@ put hello.tmp /hello.txt; rm -f hello.tmp

brkfdisk: $(BRKF_IMG)

newbrkf:
	rm -f $(BRKF_IMG)
	$(MAKE) $(BRKF_IMG)

# Boot from the CD (-boot order=d) because mkfs.fat's boot sector would
# otherwise be tried first. The disk is attached as the primary IDE drive.
run: iso $(DISK) $(BRKF_IMG)
	$(QEMU) -cdrom $(ISO) -boot order=d -drive file=$(DISK),format=raw,if=ide,index=0 \
		-drive file=$(BRKF_IMG),format=raw,if=ide,index=1 -m 512 -serial stdio \
		-netdev user,id=n0 -device e1000,netdev=n0 -object filter-dump,id=f0,netdev=n0,file=net.pcap

# Boot the ISO under UEFI firmware (OVMF), like a modern laptop does.
# Needs: sudo apt install ovmf   (OVMF_CODE/VARS paths can be overridden)
OVMF_CODE ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_CODE.fd /usr/share/ovmf/OVMF.fd))
OVMF_VARS ?= $(firstword $(wildcard /usr/share/OVMF/OVMF_VARS_4M.fd /usr/share/OVMF/OVMF_VARS.fd))
run-uefi: iso
	cp $(OVMF_VARS) ovmf_vars.fd
	$(QEMU) -machine q35 -cpu max -m 2048 \
		-drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) -drive if=pflash,format=raw,file=ovmf_vars.fd \
		-cdrom $(ISO) -boot order=d -serial stdio

run-nodisk: iso
	$(QEMU) -cdrom $(ISO) -m 512 -serial stdio \
		-netdev user,id=n0 -device e1000,netdev=n0 -object filter-dump,id=f0,netdev=n0,file=net.pcap

clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(ALL_APP_ELFS) apps/*.o $(BCC_OBJS) bcc/cc.elf bcc/bcc-host bndl/bndl.elf tools/bndl-index $(KERNEL_ELF) $(KERNEL_BIN) $(ISO) $(BRKF_RAM_IMG)
	rm -rf iso
	$(MAKE) -C tools clean
	$(MAKE) -C libc clean
	rm -rf build
	rm -f apps/*/*.o apps/*/*.elf
	rm -rf third_party/lua-5.5.1/build

distclean: clean
	rm -f $(DISK) $(BRKF_IMG)
	$(MAKE) -C tools clean
	$(MAKE) -C libc clean

# Flags shared by the freestanding programs (bcc) that are linked as position-independent ELF
USER_CFLAGS = -O2 -ffreestanding -fPIE -fno-stack-protector -fno-asynchronous-unwind-tables \
              -fno-ident -nostdlib -Wall -Wextra
USER_LDFLAGS = -pie --no-dynamic-linker -z max-page-size=4096 -z common-page-size=4096 \
               -z noseparate-code -z norelro --build-id=none -e _start

# --- libbrack: the C library for programs built with gcc (libc/), and the programs that use it (apps/). See docs/OS_API.md. ---
LIBBRACK    = libc/build/libbrack.a
GCC_INC     = $(shell $(CC) -print-file-name=include)
APP_CFLAGS  = -O2 -ffreestanding -fPIE -fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -fno-builtin \
              -fno-math-errno -fcf-protection=none -nostdinc -isystem libc/include -isystem $(GCC_INC) -Wall -Wextra
APP_LDFLAGS = $(USER_LDFLAGS) -u _start

$(LIBBRACK): $(wildcard libc/src/*.c libc/src/*.h libc/include/*.h libc/include/sys/*.h)
	$(MAKE) -C libc build/libbrack.a

apps/%.o: apps/%.c $(wildcard libc/include/*.h libc/include/sys/*.h apps/*/*.h src/display/gui_abi.h)
	$(CC) $(APP_CFLAGS) -c -o $@ $<

# --- Lua 5.5.1 (third_party/lua-5.5.1, unmodified; license in its COPYRIGHT file). Installed as /bin/lua. ---
LUA_SRC_DIR = third_party/lua-5.5.1/src
LUA_SRCS    = $(filter-out $(LUA_SRC_DIR)/luac.c,$(wildcard $(LUA_SRC_DIR)/*.c))
LUA_OBJS    = $(LUA_SRCS:$(LUA_SRC_DIR)/%.c=third_party/lua-5.5.1/build/%.o)
LUA_CFLAGS  = $(APP_CFLAGS) -std=gnu99 -include apps/lua_brack.h

third_party/lua-5.5.1/build/%.o: $(LUA_SRC_DIR)/%.c apps/lua_brack.h $(wildcard libc/include/*.h libc/include/sys/*.h)
	@mkdir -p third_party/lua-5.5.1/build
	$(CC) $(LUA_CFLAGS) -c -o $@ $<

apps/lua.elf: $(LUA_OBJS) $(LIBBRACK)
	$(LD) $(APP_LDFLAGS) -o $@ $(LUA_OBJS) $(LIBBRACK)

$(APP_ELFS): apps/%.elf: apps/%.o $(LIBBRACK)
	$(LD) $(APP_LDFLAGS) -o $@ apps/$*.o $(LIBBRACK)

$(GUI_APP_ELFS): apps/%.elf: apps/%.o $(LIBBRACK)
	$(LD) $(APP_LDFLAGS) -o $@ apps/$*.o $(LIBBRACK)

libc: $(LIBBRACK)
apps: $(ALL_APP_ELFS)

# --- bcc: the C compiler that runs on BrackOS as /bin/cc (see bcc/README.md) ---
BCC_SRCS   = bcc/main.c bcc/util.c bcc/lex.c bcc/pp.c bcc/parse.c bcc/codegen.c \
             bcc/os_brack.c bcc/libc_min.c bcc/rt_embed.c
BCC_OBJS   = $(BCC_SRCS:.c=.o)
BCC_RT     = $(wildcard bcc/rt/*.h)
BCC_CFLAGS = $(USER_CFLAGS) -std=gnu11 -DBCC_FREESTANDING -fno-builtin -fno-tree-loop-distribute-patterns -Ibcc

tools/embed: tools/embed.c
	gcc -O1 -o $@ $<

bcc/rt_embed.c: tools/embed $(BCC_RT)
	tools/embed $@ $(BCC_RT)

$(BCC_OBJS): bcc/%.o: bcc/%.c bcc/bcc.h
	$(CC) $(BCC_CFLAGS) -c -o $@ $<

bcc/cc.elf: $(BCC_OBJS)
	$(LD) $(USER_LDFLAGS) -o $@ $(BCC_OBJS)

bcc/bcc-host: $(wildcard bcc/*.c) bcc/bcc.h bcc/rt_embed.c
	gcc -std=gnu11 -O2 -o $@ bcc/main.c bcc/util.c bcc/lex.c bcc/pp.c bcc/parse.c bcc/codegen.c bcc/os_host.c bcc/rt_embed.c

bcc-host: bcc/bcc-host

# --- bndl: the package manager (/bin/bndl), built with bcc; tools/bndl-index maintains a repository ---
tools/bndl-index: tools/bndl-index.c bndl/json.c bndl/valid.c src/net/crypto.c src/net/crypto.h
	gcc -std=gnu11 -O1 -o $@ tools/bndl-index.c

bndl/bndl.elf: bcc/bcc-host bndl/bndl.c bndl/json.c bndl/valid.c src/net/crypto.c src/net/crypto.h
	bcc/bcc-host bndl/bndl.c -o $@

bndl-index: tools/bndl-index
	tools/bndl-index bndl-repo

-include $(OBJS:.o=.d)

rebuild: clean all

# Host-side check of the RTL8168 driver's ring logic against a software model of the chip
test-nic: tools/test_rtl8168.c src/net/rtl8168.c
	gcc -O1 -g -Wall -Wextra -Wno-unused-function -I src/net -o /tmp/test_rtl8168 tools/test_rtl8168.c
	/tmp/test_rtl8168
.PHONY: test-nic
