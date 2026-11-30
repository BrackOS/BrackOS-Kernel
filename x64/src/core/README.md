# Kernel core

Holds the kernel entry and system-level glue: process/syscall and scheduler integration, embedded user programs, recovery, timer/RTC services, serial output, and the freestanding string library. The shell's `run PROGRAM` command is retained for compatibility; otherwise, an unrecognized command is executed as a user program, allowing commands such as `bndl update` and `hello` directly. `version.h` is the canonical BrackOS release number.
