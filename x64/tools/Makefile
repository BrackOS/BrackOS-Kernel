# Host tools for BRKF. Build on Linux/macOS with `make -C tools`, or on Windows
# with MinGW (`mingw32-make -C tools`). The FUSE driver needs libfuse3.
CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra
CORE = ../brkf/brkf.c

all: mkfs.brkf fsck.brkf brkf

mkfs.brkf: mkfs_brkf.c $(CORE) hostio.h
	$(CC) $(CFLAGS) -o $@ mkfs_brkf.c $(CORE)

fsck.brkf: fsck_brkf.c $(CORE) hostio.h
	$(CC) $(CFLAGS) -o $@ fsck_brkf.c $(CORE)

brkf: brkf_tool.c $(CORE) hostio.h
	$(CC) $(CFLAGS) -o $@ brkf_tool.c $(CORE)

# Linux (and FreeBSD/macOS with macFUSE): mount a BRKF volume as a normal directory
mount.brkf: brkf_fuse.c $(CORE)
	$(CC) $(CFLAGS) -D_FILE_OFFSET_BITS=64 -o $@ brkf_fuse.c $(CORE) $$(pkg-config --cflags --libs fuse3)

clean:
	rm -f mkfs.brkf fsck.brkf brkf mount.brkf

.PHONY: all clean
