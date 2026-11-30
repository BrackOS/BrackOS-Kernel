# Tests

Host-side integration tests cover the network stack, TLS/crypto, and the `bndl` package manager. Network and TLS scripts require GCC with AddressSanitizer and UndefinedBehaviorSanitizer support; the TLS suite also requires OpenSSL. See each subdirectory README for commands. BRKF's formatter, checker, and image utility are built separately with `make -C tools`.
