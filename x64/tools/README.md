# Host tools

Build the portable BRKF image formatter, checker, and file utility with `make -C tools`. `bndl-index` also validates and regenerates the sample repository index while ignoring README files outside package-version folders. The optional `mount.brkf` FUSE frontend additionally requires libfuse3 development headers and `pkg-config`.
