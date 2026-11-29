bcc - the BrackOS C compiler
============================

Compiles one C file (plus #includes) straight to a static x86-64 ELF program. No assembler,
no linker. On BrackOS it is /bin/cc:

    run cc /src/hello.c -o /bin/hello
    run hello

The compiler is written in C and builds itself: `cc /src/selfhost.c -o /bin/cc2` (after
`make` puts selfhost.c on the disk, or copy the bcc/*.c files over).

Supported
  Types      void _Bool char short int long (+ unsigned/signed), pointers, arrays,
             struct, union, enum, typedef, function pointers
  Statements if/else for while do switch case default break continue goto return
  Operators  everything except floating point; compound assignment, ++ --, ?:, sizeof, casts
  Initialisers  {...} lists, nested, designated (.x = 1, [2] = 5), strings for char arrays
  Preprocessor  #include #define (also function-like, # and ##, __VA_ARGS__) #undef
             #if #ifdef #ifndef #elif #else #endif #error #pragma once
  Other      static locals, __attribute__ (ignored), __syscall(n, a, b, ...) built-in
  Library    <stdio.h> <stdlib.h> <string.h> <ctype.h> <stdint.h> <stdarg.h> <stdbool.h>
             <unistd.h> <limits.h> <assert.h>: one small C runtime (bcc/rt/brackrt.h)
             that is compiled into every program that includes any of them.

Not supported yet (the compiler says so instead of guessing)
  float and double; bit-fields; passing or returning structs by value; compound literals;
  anonymous struct members; brace elision in initialisers; VLAs; _Static_assert; FILE-based
  file I/O (use open/read/write/close).

How programs are generated
  All arguments go on the stack, 8 bytes each, pushed right to left, caller cleans up. The
  program is an ET_EXEC image at 0x8000400000: text, then data/bss. Entry calls
  main(argc, argv) and exits with its result.

