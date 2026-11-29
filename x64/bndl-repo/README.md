# Package repository

This directory is an (empty) local package repository that is copied to `/repo` on the disk. Add packages as described in `PACKAGING.txt`, run `make bndl-index` to refresh `index.json`, then use `run bndl repo /repo`, `run bndl update` and `run bndl search` on the booted system. Package metadata and file checksums are maintained in `index.json`. `bndl-index` ignores README files at repository, category, and package level; a README inside a version folder is included with that package.
