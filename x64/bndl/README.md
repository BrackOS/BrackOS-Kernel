# `bndl`: BrackOS package manager

`bndl` is a small package manager for BrackOS. It downloads a catalog of C-source packages, verifies each downloaded file against the catalog's size and SHA-256 digest, compiles the package with `/bin/cc`, and installs the resulting program. It is not a shell command runner or a general OS installer.

On BrackOS, type `bndl` directly. The older `run bndl ...` form still works. A `bndl` executable is included on the BRKF disk produced by `make newbrkf`; boot with that disk attached (`make run`) so the kernel can find `/bin/bndl`.

## First use with a local repository

The disk carries an (empty) repository skeleton at `/repo`. Add packages to `bndl-repo/` as described in `bndl-repo/PACKAGING.txt`, run `make bndl-index`, rebuild the disk, then:

```text
bndl repo /repo       Use the repository on the disk
bndl update           Save its package catalog locally
bndl search           Show packages
bndl info NAME        Show package details and versions
bndl install NAME     Download, verify, compile, and install it
bndl list             Show installed packages
bndl remove NAME      Uninstall it
```

`bndl update` only refreshes the catalog; it does not install packages. `search`, `info`, and `install` use the saved catalog, so update before the first search/install and again when you want to check for new versions. `install name=version` requests a specific version; without `=version`, it chooses the catalog's latest version. `upgrade` updates installed packages to their latest catalog versions.

Installed source files go under `/apps/NAME/src/`, programs under `/apps/bin/`, and package state under `/var/bndl/`. The repository setting is stored in `/etc/bndl/repo`. `remove` deletes only the paths recorded for that package. An install that fails while compiling is built in a temporary directory, leaving the previous working version in place. The installer refuses to overwrite a program in `/apps/bin` unless it belongs to the package being installed.

## Using the online repository

Without a saved setting, `bndl` uses its compiled-in default repository. You can restore that default by choosing the URL printed by `bndl repo` in a fresh installation, or set a repository explicitly:

```text
bndl repo https://example.invalid/path/to/repository/
bndl update
bndl search
```

Use the actual repository URL you trust; the URL above is only a placeholder. You may instead run one command with `bndl --repo URL update`.

## Security limitations

The SHA-256 checks detect package files that differ from the hashes in the catalog, but the catalog itself is not signed. The current HTTPS client also does not verify server certificates. Therefore an attacker who can replace the catalog or interfere with the connection can provide both a package and matching hashes. Only install from repositories you trust; the hashes alone do not authenticate a publisher.

## Developer options

`bndl` accepts options before the subcommand: `--root DIR` isolates its filesystem writes, `--repo URL_OR_DIR` overrides the repository for one invocation, and `--cc PATH` selects the compiler.
