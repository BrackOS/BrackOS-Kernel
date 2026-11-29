# libbrack: the C library for BrackOS programs built with gcc.
#   make            build libbrack.a and crt files for BrackOS (static PIE, as the ELF loader expects)
CC      ?= gcc
GCCINC  := $(shell $(CC) -print-file-name=include)
INC     := -nostdinc -isystem include -isystem $(GCCINC)
WARN    := -Wall -Wextra -Wno-unused-parameter
COMMON  := -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-math-errno -fno-asynchronous-unwind-tables \
           -fno-strict-aliasing -mno-red-zone -fcf-protection=none -Isrc $(INC) $(WARN)
SRC     := $(wildcard src/*.c)

OBJ     := $(patsubst src/%.c,build/brack/%.o,$(SRC))

all: build/libbrack.a

build/brack/%.o: src/%.c src/internal.h
	@mkdir -p build/brack
	$(CC) $(COMMON) -fPIE -c $< -o $@

build/libbrack.a: $(OBJ)
	ar rcs $@ $^

# Linking recipe for BrackOS programs (use as:  $(BRACK_LD) -o app app.o)

clean:
	rm -rf build
.PHONY: all clean
