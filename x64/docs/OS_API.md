# BrackOS application API

What a program running on BrackOS can rely on: the system-call interface, the C library
(`libbrack`), and the BrackOS-specific extensions. Version 1.8.1 plus the app-API work described here.

**Status key.** *Host-tested* means the code ran and was checked on a Linux x86-64 host (the libc
is compiled from the same sources and talks to Linux through the same syscall numbers).
*Compile-checked* means it builds cleanly with the kernel flags but has **not been booted**. The kernel
side of this work was written without access to QEMU, so test it on a booted system before
relying on it.

---

## 1. Overview

```
 your program (C, built with gcc)
        |
   libbrack  (libc/)        string, stdio, stdlib, math, time, POSIX wrappers, <brack.h>
        |
   syscall instruction      Linux x86-64 convention and numbers (rax = number, rdi rsi rdx r10 r8 r9)
        |
   BrackOS kernel           src/core/syscall.c
```

Because the numbers and structures match Linux, most existing C code and tools that speak raw
Linux syscalls work unchanged. Everything that does not exist on Linux lives at number 500 and up.

## 2. Building a program

Put `apps/NAME.c` in the tree and run `make apps` (or `make brkf.img`, which also installs
`/bin/NAME`). Add the name to `APP_PROGS` in the Makefile (it is empty in this release). The rules do this:

```
gcc -O2 -ffreestanding -fPIE -fno-stack-protector -fno-builtin -fno-math-errno \
    -nostdinc -isystem libc/include -isystem $(gcc -print-file-name=include) -c app.c
ld  -pie --no-dynamic-linker -z max-page-size=4096 -z common-page-size=4096 \
    -z noseparate-code -z norelro --build-id=none -e _start -u _start -o app.elf app.o libc/build/libbrack.a
```

Rules the kernel's ELF loader imposes: a static position-independent executable, no interpreter,
only `R_X86_64_RELATIVE` relocations (so no TLS, no shared objects, no `-fPIC` GOT tricks).
`libc/Makefile` also builds the library non-PIE for host testing.

Main entry: `int main(int argc, char **argv)` (also `envp` as a third argument). Returning from
`main` calls `exit()`, which runs `atexit` handlers and flushes stdio.

## 3. Process environment

| Item | Value |
|---|---|
| Stack | 256 KB, fixed. It does **not** grow on demand; overflowing it kills the process. (`USER_STACK_PAGES` in `src/memory/vmm.h`; was 64 KB.) |
| Heap | `brk` up to 256 MB; `mmap` (anonymous only) for large `malloc` blocks |
| Open files | 16 descriptors per process; 0, 1, 2 are the console and are always open |
| Start-up stack | `argc`, `argv[]`, `NULL`, `envp[]`, `NULL`, auxv (as on Linux) |
| Exit status | `wait` returns a Linux-style status: `WIFEXITED`, `WEXITSTATUS`, `WIFSIGNALED` work |
| Machine | x86-64, SSE2 and x87 enabled; FPU/SSE state is saved per process |

## 4. System calls

Arguments in `rdi rsi rdx r10 r8 r9`, result in `rax`, `-errno` on failure (values -1 .. -4095).

| # | Name | Status | Notes |
|---|---|---|---|
| 0 | read | full | fd 0 honours the console mode (section 5) |
| 1 | write | full | fds 1 and 2 go to the screen |
| 2 | open | full | `O_CREAT O_EXCL O_TRUNC O_APPEND O_DIRECTORY`; mode ignored |
| 3 | close | full | |
| 4/5/6 | stat, fstat, lstat | full | Linux `struct stat`; `fstat` on 0-2 gives `EBADF` |
| 8 | lseek | full | |
| 9 | mmap | partial | **anonymous private memory only**; no files, no `MAP_FIXED` |
| 10 | mprotect | stub | returns 0, changes nothing |
| 11 | munmap | full | |
| 12 | brk | full | 256 MB limit |
| 13, 14 | rt_sigaction, rt_sigprocmask | stub | accepted, signals are never delivered |
| 16 | ioctl | partial | `TCGETS TCSETS TCSETSW TCSETSF TIOCGWINSZ` on fds 0-2, else `ENOTTY` |
| 19, 20 | readv, writev | full | up to 64 vectors |
| 24 | sched_yield | full | |
| 28 | madvise | stub | returns 0 |
| 35 | nanosleep | full | 10 ms resolution; remaining time is not reported |
| 39 | getpid | full | |
| 57 | fork | full | copies the address space |
| 59 | execve | full | |
| 60, 231 | exit, exit_group | full | |
| 61 | wait4 | full | `WNOHANG` supported; rusage is ignored |
| 62 | kill | partial | any non-zero signal **terminates** the target; signal 0 tests existence; kernel threads are protected |
| 63 | uname | full | `sysname = "BrackOS"`, `machine = "x86_64"` |
| 72 | fcntl | partial | `F_GETFD F_SETFD F_GETFL F_SETFL`; no `F_DUPFD` |
| 74 | fsync | stub | returns 0 |
| 77 | ftruncate | full | |
| 79, 80 | getcwd, chdir | full | |
| 82-84, 87 | rename, mkdir, rmdir, unlink | full | |
| 89 | readlink | full | |
| 95 | umask | stub | returns 022 |
| 96 | gettimeofday | full | |
| 102,104,107,108 | getuid getgid geteuid getegid | stub | always 0; there are no users |
| 110 | getppid | full | |
| 201 | time | full | |
| 217 | getdents64 | full | Linux `linux_dirent64` records |
| 228, 229 | clock_gettime, clock_getres | full | see section 6 |
| 318 | getrandom | full | kernel entropy pool; flags ignored |
| 500 | fetch | BrackOS | HTTP/HTTPS download, see section 7 |
| 501 | input_poll | BrackOS | keyboard and mouse events, see section 5 (not while the desktop runs: it owns the input) |
| 510-515 | gui_create, gui_close, gui_present, gui_event, gui_set_title, gui_info | BrackOS | windows for programs, see section 14 |

Not present (return `ENOSYS`): `dup dup2 pipe select poll socket*`, `arch_prctl` (no thread-local
storage), `clone` (no threads), `futex`, `sigaltstack`, `prlimit`, `getrlimit`, `chmod`/`chown`.
Block and character device nodes do not exist.

## 5. Console and input

**Cooked mode (default).** `read(0, ...)` returns one edited line at a time, with echo and
backspace, ending in `'\n'`. Ctrl-D at the start of a line returns 0 (end of input).

**Raw mode.** Use the normal termios calls (`tcgetattr`, `cfmakeraw`, `tcsetattr`), or `ioctl`
directly. Only these fields have an effect:

| Field | Effect |
|---|---|
| `c_lflag & ICANON` | cleared: `read` returns keys as they arrive instead of whole lines |
| `c_lflag & ECHO` | whether typed characters are echoed (cooked and raw) |
| `c_cc[VMIN]` | raw read waits for this many bytes (0 = do not wait) |
| `c_cc[VTIME]` | with `VMIN = 0`: wait up to this many tenths of a second for a byte |

`VMIN=1, VTIME=0` blocks for one key; `VMIN=0, VTIME=0` polls. The mode belongs to the process,
is inherited by `fork`, and a new process always starts cooked, so a crashed program cannot leave the
console stuck in raw mode.

Things to know:

* **Ctrl-C always ends the foreground program.** The shell handles it before the program sees it,
  in any mode.
* Special keys arrive as single bytes, not ANSI sequences: arrows `0x11 0x12 0x13 0x14`
  (up, down, left, right), Home `0x1C`, End `0x1D`, Delete `0x1E` (see `<brack.h>`).
* **The console does not interpret ANSI escape codes** (no cursor movement, no colours).
* The console size reported by `TIOCGWINSZ` is a fixed 80x25.

**Events: `brack_input_poll(&ev, timeout_ms)`** (syscall 501) returns keyboard and mouse events
as `brack_event_t { type, key, buttons, changed, x, y, dx, dy }`. Result 1 = event stored,
0 = timeout, negative = error. `timeout_ms` 0 polls, negative waits forever.
`brack_getkey(timeout_ms)` is the simple wrapper for keys only. Events and `read(0)` draw from the same
queue, so use one or the other in a program.

## 6. Time

| Clock | Source |
|---|---|
| `CLOCK_REALTIME` | CMOS clock read once, then advanced by the timer. Assumed to hold UTC |
| `CLOCK_MONOTONIC` (also BOOTTIME, RAW, COARSE) | time since boot |
| `CLOCK_PROCESS_CPUTIME_ID` (and THREAD) | CPU time used by the calling process |

Resolution is 10 ms (100 Hz timer). Time zones do not exist: `localtime` is `gmtime`, `%Z` prints
`UTC`. `sleep`, `usleep`, `nanosleep` sleep in multiples of 10 ms, rounded up.

## 7. Networking

There are no sockets yet. The one network call is a blocking download:

```c
long n = brack_fetch("https://example.org/file", buf, sizeof buf, &http_status);
```

It returns the body size, or `BRACK_FETCH_BAD_URL / _TLS / _DNS / _CONNECT / _IO / _RESPONSE /
_STOPPED / _REDIRECTS` (-101 .. -108), or -27 if the body does not fit. **TLS does not verify
server certificates** (see the security notes in `bndl/README.md`), so treat downloads as untrusted.

## 8. The C library (libbrack)

Source in `libc/src`, headers in `libc/include`. `<stddef.h> <stdint.h> <stdarg.h> <stdbool.h>
<float.h>` come from the compiler (`-isystem $(gcc -print-file-name=include)`).

| Header | Provided |
|---|---|
| `string.h strings.h` | all of `mem*`, `str*`, `strtok(_r)`, `strsep`, `strdup`, `strlcpy`, `strerror`, case-insensitive compares |
| `ctype.h` | all classification and case functions (ASCII/C locale) |
| `stdlib.h` | `malloc` family incl. `aligned_alloc`, `strto*`, `ato*`, `qsort` (never worse than O(n log n)), `bsearch`, `rand`, `getenv/setenv/putenv`, `atexit`, `exit/_Exit/abort`, `mkstemp`, `div`; `system()` returns -1 (`ENOSYS`) because there is no shell |
| `stdio.h` | buffered `FILE` I/O, `fopen` modes `r w a + b x`, `fseek/ftell`, `getline`, `ungetc`, `setvbuf`, `tmpfile`, `perror`; full `printf` family (`%d %i %u %o %x %X %c %s %p %f %e %g %a %n`, flags, width, precision, `hh h l ll z j t L`); `scanf` family (`%d %i %u %o %x %f %e %g %s %c %[ %n %p`, `*`, widths) |
| `math.h` | `sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh exp exp2 expm1 log log2 log10 log1p pow sqrt cbrt hypot fabs floor ceil trunc round rint fmod remainder frexp ldexp modf copysign fmin fmax` plus `float` versions (`sinf`, ...) |
| `time.h` | `time clock difftime gmtime(_r) localtime(_r) mktime timegm asctime ctime strftime clock_gettime nanosleep timespec_get` |
| `setjmp.h` | `setjmp longjmp _setjmp _longjmp sigsetjmp siglongjmp` (signal masks are not saved) |
| `signal.h` | `signal`, `raise`, `kill`. Handlers run only when the program calls `raise()` itself |
| `unistd.h fcntl.h sys/*.h dirent.h termios.h` | wrappers for the system calls in section 4, `opendir/readdir`, `isatty`, `execvp` (searches `.`, `/bin`, `/usr/bin`), `sysconf` |
| `errno.h limits.h inttypes.h assert.h locale.h` | as expected; `setlocale` accepts only `"C"` |
| `brack.h` | the extensions of sections 5 and 7 |

**Accuracy and limits worth knowing**

* `printf` output of floating-point numbers is exact (big-number digit generation, correct
  rounding); it matched glibc on about 1,500 formatted values.
* `strtod` is exact for up to 15 significant digits with a small exponent, and can be off by 1 ulp
  for longer inputs (80-bit intermediate, rounded twice).
* `sin cos tan` are accurate for |x| up to about 3e9; larger arguments lose accuracy.
  Other math functions are within about 1 ulp. `NaN` results carry no sign.
* `%a` prints normalised hex floats (`0x1.00p+1`), where glibc prints `0x2.00p+0` for some rounded values.
* `%#g` of a value that rounds up to a power of ten follows the C standard (`1.00000e+06`).
* There are no wide characters, `locale` beyond C, `iconv`, `regex`, `glob`, threads, `dlopen`,
  or `getopt` yet.
* `dup`, `dup2` and `pipe` return `ENOSYS`; stdout of a child cannot be redirected yet.
* `malloc` is single-threaded and never returns heap memory to the kernel (large blocks are unmapped).

## 9. Testing

The host-side test suites are not part of the release tree. Before relying on the kernel-side
additions (section 4 rows for 16, 19, 20, 62, 63, 72, 96, 201, 228, 229, 318, 501, the raw console
mode and the 256 KB stack), try them on a booted BrackOS. Every kernel source compiles with
`-Wall -Wextra` without warnings.

## 10. Porting recipe (Lua, MicroPython, ...)

1. Copy the project's C sources to `apps/NAME/` and compile them with the flags of section 2.
2. Build with the portable settings of the project, not its POSIX/Linux ones: for Lua that means
   without `LUA_USE_POSIX`, `LUA_USE_LINUX` or `LUA_USE_DLOPEN` (there is no `popen`, `dlopen` or
   `readline`). `os.execute` then reports failure because `system()` returns -1.
3. Link the objects with `libbrack.a` using the `ld` line from section 2. A missing symbol at link
   time means a missing libc function: add it to `libc/src` and a test to `libc/tests`.
4. Add the program to `APP_PROGS` so it lands in `/bin`.
5. Keep recursion shallow or raise `USER_STACK_PAGES`: the stack is fixed.

For the interactive Lua prompt, use `read(0)` in cooked mode (line editing is done by the kernel);
for a full-screen editor or game, switch to raw mode (section 5) or use `brack_input_poll`.

## 11. Lua 5.5.1

Lua is built from the unmodified release in `third_party/lua-5.5.1/` (MIT license; the notice is
installed as `/docs/LUA_COPYRIGHT.txt` and shown by the shell's `credits` command). Run it with:

```
run /bin/lua                      interactive prompt (line editing is done by the kernel)
run /bin/lua script.lua           run a script; arguments go to arg[1], arg[2], ...
```

`require` searches `/lib/lua/?.lua`, `/lib/lua/?/init.lua`, then the
current directory. Settings for the build are in `apps/lua_brack.h` (the Lua sources are not edited).

| Works | Does not |
|---|---|
| the whole language and the standard libraries `string table math utf8 coroutine io os debug package` | `io.popen` and `os.execute` (there is no shell), loading C modules (no `dlopen`), `os.setlocale` beyond `"C"`, time zones (`os.date` uses UTC) |

`make libc-test` builds Lua on `libbrack` and checks three scripts (about 130 lines of output
covering number formatting, string and pattern functions, `string.pack`, `utf8`, files, `os.date`,
metatables, coroutines, error handling, a 1,000,000-object memory stress and deep recursion) against output
produced by the same Lua sources built with glibc. The two are identical, including with a 256 KB stack limit.
Not yet verified on a booted BrackOS: running `/bin/lua` itself.

## 12. Graphical desktop

Type `gui` in the shell. You get a blue desktop with a taskbar. The About, System Info and Settings windows are
drawn by the kernel; programs get their own windows through the window API (section 14). Leaving the desktop
ends every program that has a window.

| Part | What it does |
|---|---|
| Taskbar | **BrackOS** button (opens the Start menu), **pinned apps** (Pong and Calculator icons), one button per open window, clock and date on the right |
| Start menu | the pinned apps (with icons), About BrackOS, System Info, Settings, Exit to text shell |
| Windows | drag by the title bar, minimize (`_`), close (`x`), click to focus. Up to 8 at once |
| Task buttons | click a button to raise a window, to restore a minimized one, or to minimize the focused one |
| Keyboard | typing goes to the window that has the focus. **Esc** closes the Start menu, then a focused system window; with nothing open at all it leaves the desktop (a focused program gets the Esc key itself) |
| Pinned apps | click an icon to start the program; a bar under the icon shows it is running; click again to show, hide or focus its window. Pointing at an icon (or at a cut-off task button) shows its name |
| Messages | a short message appears above the taskbar when something needs saying: a program that cannot be started, one that stops before opening a window (with a reason such as "out of memory" and its exit code), or a setting that could not be saved |

The **Settings** window changes the desktop settings with the mouse: pick colours from a palette, press +/- for the
taskbar height, flip the on/off switches, or **Reset to defaults**. Each change takes effect at once and is saved to
`/Settings/OS` (section 13). "Open at startup" makes the system open the desktop right after it boots.

The desktop gives other programs the CPU while it waits for input. This matters: the kernel does not interrupt
kernel code, so a desktop that waited with a plain `hlt` would starve every program it starts.

## 13. Settings

Settings are plain text files in the folder `/Settings` on the BRKF disk. The system's own settings are in
`/Settings/OS`; an application keeps its settings in a folder with its own name.

```
/Settings/OS/desktop.txt        colours and clock of the desktop
/Settings/MyApp/prefs.txt       an application's settings
```

A file is **one `name=value` per line**. That is all, so it can be read and fixed with any editor, or with the
`settings` command, even when nothing else works:

```
# night mode, from 1 (weak) to 5 (strong)
night_light_int=4
send_opt_data=n
wifi_state=n
bt_state=y
```

* Names use letters, digits and `_`. They are case sensitive. Spaces around the name and the value are ignored.
* A value is the rest of the line, so it may contain spaces and `=`.
* Lines starting with `#` and blank lines are ignored. So is any line that is not `name=value`. Lines may end in LF or CRLF.
* If a name appears twice, the **last** one wins, so adding a line at the end of a file always takes effect.
* Yes/no settings are `y` or `n` (also `yes no true false on off 1 0`). Numbers are plain integers, out-of-range
  values are clamped. Colours are `RRGGBB` hex (a leading `#` is fine).
* Everything is forgiving: a missing disk, folder, file or line simply gives the default, and a bad value is
  ignored. A damaged settings file cannot stop the system from starting.

**Shell:**

```
settings                          list the settings files
settings OS/desktop               show a file
settings OS/desktop show_date     show one value
settings OS/desktop show_date n   change it (the folder and file are created if they do not exist)
```

**Programs:** read and write the files like any other file.
**Kernel code:** `src/core/settings.h` has `settings_open`, `settings_file_bool/int/color`, `settings_set`
and `settings_list`; the text parsing itself is in `settings_text.c`, which has no kernel dependencies.

On the host, `tools/brkf DISK.img cat /Settings/OS/desktop.txt` shows a file, and
`tools/brkf DISK.img put myfile.txt /Settings/OS/desktop.txt` replaces it, which is how to repair a system
that no longer boots into the desktop.

**Settings the desktop reads now** (file `OS/desktop`, read when the desktop starts):

| Name | Default | Meaning |
|---|---|---|
| `desktop_bg_color` | `2b5e9e` | background colour |
| `accent_color` | `4a90d9` | Start button, active window title bar and task button |
| `taskbar_color` | `1b2230` | taskbar and Start menu |
| `taskbar_text_color` | `ffffff` | text on the taskbar |
| `taskbar_height` | `32` | pixels, 24 to 64 (the Settings window changes it in steps of 4) |
| `show_clock` | `y` | clock on the taskbar |
| `show_date` | `y` | date under the clock |
| `clock_24h` | `y` | `n` for 12-hour time with AM/PM |

File `OS/system` (read at boot):

| Name | Default | Meaning |
|---|---|---|
| `boot_to_desktop` | `n` | `y` opens the desktop right after the system starts. Esc (with nothing open) or "Exit to text shell" returns to the shell |

File `OS/taskbar` (read when the desktop starts):

| Name | Default | Meaning |
|---|---|---|
| `pinned_apps` | `pong,calculator` | comma separated folder names in `/apps`, shown as icons next to the Start button |

`make settings-test` checks the text rules (34 checks) and the whole API on a real BRKF volume held in memory
(30 checks: folders created on first write, hand-edited files kept intact, unsafe names refused, damaged and
oversized files left alone, and a clean `fsck` afterwards).

## 14. Graphical applications

A program shows a window by asking the desktop for one, drawing its picture in its own memory, and handing the
picture over. Keyboard and mouse input comes back as events. This only works while the desktop is running
(`gui`); without it, `gui_window_create` fails with `ENODEV`.

```c
#include <brack_gui.h>

int main(void) {
    int win = gui_window_create(300, 200, "Hello");            /* drawing area in pixels, title */
    if (win < 0) return 1;                                     /* ENODEV: the desktop is not running */

    canvas_t c;
    canvas_init(&c, 300, 200);
    canvas_clear(&c, RGB(20, 30, 60));
    canvas_text_centered(&c, 0, 0, 300, 200, "Hello, BrackOS!", RGB(255, 255, 255), 2);
    gui_window_present(win, c.pixels, c.width, 0);             /* show it */

    gui_event_t ev;
    for (;;) {
        int r = gui_window_next_event(win, &ev, -1);           /* wait for something */
        if (r < 0 || (r > 0 && ev.type == GUI_EV_CLOSE)) break;
    }
    gui_window_close(win);
    return 0;
}
```

Build it like any program (section 2), with `#include <brack_gui.h>`; the functions are in `libbrack`.

**Windows** (`gui_window_*`, system calls 510-515). They return a value >= 0, or -1 with `errno` set:
`ENODEV` the desktop is not running, `EINVAL` bad size, `EMFILE` too many windows (4 per program, 8 on the screen),
`EBADF` the window is gone (closed by the user, or the desktop ended): stop and exit.

| Function | What it does |
|---|---|
| `gui_window_create(w, h, title)` | open a window with a w x h drawing area (at most the screen size); returns its handle. The desktop adds the title bar |
| `gui_window_present(win, pixels, stride, region)` | copy a picture into the window. `pixels` is the first pixel of your canvas, `stride` the pixels per row, `region` the part that changed (`NULL` = all). Only the region is copied, so small updates are cheap |
| `gui_window_next_event(win, &ev, timeout_ms)` | next event: 1 and `ev` filled, or 0 if nothing arrived in time (`0` = just look, negative = wait). A timeout is also how a game loop paces itself |
| `gui_window_set_title(win, title)` | change the title |
| `gui_window_info(win, &info)` | size, whether it has the focus, and the screen size |
| `gui_window_close(win)` | close the window (the desktop removes it within 10 ms) |

**Events** (`gui_event_t`: `type`, `key`, `x`, `y`, `buttons`, `extra`):

| `type` | Meaning |
|---|---|
| `GUI_EV_KEY` | `key` is the character typed, or `GUI_KEY_UP/DOWN/LEFT/RIGHT/HOME/END/DELETE`, `GUI_KEY_ESC`. Keys go to the window that has the focus and repeat while held. There are no key-release events |
| `GUI_EV_MOUSE_MOVE` | pointer position `x`, `y` **inside your drawing area** while it is over the window |
| `GUI_EV_MOUSE_DOWN`, `GUI_EV_MOUSE_UP` | `buttons` is a mask (`GUI_BTN_LEFT/RIGHT/MIDDLE`). After a press you keep receiving moves and the release even if the pointer leaves the window |
| `GUI_EV_CLOSE` | the user clicked the close button. Tidy up and exit. **A program that ignores it is ended after 3 seconds**, and clicking the button again ends it at once |
| `GUI_EV_FOCUS` | `extra` is 1 when the window got the focus, 0 when it lost it (Pong pauses itself on 0) |

The queue holds 64 events; when it is full, mouse moves are dropped first so keys are never lost.

**Drawing** (`canvas_*`) is ordinary software drawing into memory you own, in `0x00RRGGBB` pixels (`RGB(r, g, b)`):
`canvas_init/free/clear`, `canvas_fill_rect`, `canvas_rect` (outline), `canvas_line`, `canvas_fill_circle`,
`canvas_set_pixel/get_pixel`, and text in the 8x8 font (`canvas_text`, `canvas_text_width`, `canvas_text_centered`,
any integer scale). A program is free to draw with its own code instead; the window only needs the pixels.

**Why a program did not open.** If a program stops before it opens a window, the desktop says so, using the exit
code the program returned. The sample apps return `errno` when `gui_window_create` fails, so the message tells you
why: `19` (ENODEV) the desktop was not ready, `12` out of memory, `22` bad window size, `24` too many windows,
`38` (ENOSYS) the kernel has no window calls. A program that crashes is reported as crashed.

**How it works, and what that means for your program:**

* The desktop is the only code that touches the screen. A present copies your pixels into a buffer in the kernel;
  the desktop draws it within one 10 ms timer tick. Nothing blocks, and a program that stops responding cannot freeze the screen.
* A window belongs to the program that made it. If the program exits (or is ended) its windows disappear.
* Do not use `brack_input_poll` or read the console while the desktop runs: the desktop owns the keyboard and mouse.
* The real limits: 4 windows per program, 8 windows on the screen (including the built-in ones), 4 MB of
  picture per window. The desktop draws at the screen's resolution; there is no resizing yet.

### The /apps folder and pinning

Programs with a window live in `/apps` on the disk, one folder each:

```
/apps/pong/pong             the program
/apps/pong/app.txt          name=Pong
                            exec=/apps/pong/pong
                            icon=pong
```

`app.txt` uses the settings file format (section 13). `name` is shown to the user, `exec` is the program (default
`/apps/<folder>/<folder>`), `icon` names an icon (below). The taskbar's pinned apps are listed in
`/Settings/OS/taskbar.txt`:

```
pinned_apps=pong,calculator
```

Each name is a folder in `/apps`; an app is pinned only if its `app.txt` exists. Change the line (with the `settings`
command or an editor) and restart the desktop (`gui`) to pin, unpin or reorder, up to 8 apps. A pin is only a shortcut:
a program started any other way still gets its window, and shows up as a normal task button instead.

**Icons.** An icon is drawn by the desktop at the size of the taskbar buttons. Built in: `pong` and `calculator`.
Any other name gets a generic icon (your accent colour with the app's first letter). Custom icon files are not
supported yet.

**Adding an app to the system image.** Put the source in `apps/<name>/` (`<name>.c` and `app.txt`), add `<name>` to
`GUI_APPS` in the Makefile, and `make brkf.img` builds and installs it. Add the name to `pinned_apps` to pin it.

### The sample apps

| App | Notes |
|---|---|
| **Pong** (`apps/pong`) | you are the left paddle against the computer, first to 7. Mouse or Up/Down (W/S) moves, Space serves and pauses, R restarts, Esc pauses, keys 1 2 3 set the difficulty (Easy, Normal, Hard), and it pauses by itself when the window loses the focus |
| **Calculator** (`apps/calculator`) | click the buttons or type: digits, `+ - * /`, `%`, Enter or `=`, Backspace, `C` or Esc to clear. It works like a pocket calculator (`2 + 3 * 4 =` gives 20) and shows 12 significant digits |

Each app is split into logic (`pong_core.h`, `calc_core.h`), looks (`*_view.h`) and the program (`pong.c`,
`calculator.c`), so the logic can be tested without a screen.

### Tests

| Command | What it checks |
|---|---|
| `make apps-test` | 89 checks of Pong's rules (including the three difficulty levels) and the calculator's arithmetic, and 22 checks that run the real programs against a scripted fake window (clicks, keys, losing the focus, closing) and compare what they draw, pixel by pixel for the calculator |
| `make gui-test` | the desktop (25 checks) and the whole window stack (103 checks): the desktop loop yields the CPU to programs it starts, pinned apps launch and show as running, the Start menu, tooltips and messages, the Settings window and live changes, windows appear and are drawn, events reach the right program with window coordinates, the three ways of closing, a program that exits or is ended, handle safety between programs, size and count limits, queue overflow, leaving the desktop, and a full screen. It writes pictures to `build/gui` and `build/gui_apps` |

Not verified on a booted BrackOS: the six window system calls themselves, the desktop's use of `sched_sleep_ticks` to hand over the CPU (the same call the shell uses while it waits for a program) (they are thin: they check the arguments
and call the tested window layer), and the speed of the screen updates on real hardware.

## 15. Compatibility promises

Syscall numbers and structure layouts above will not change; new calls will be added, and numbers
from 500 upward are reserved for BrackOS. Planned next, in this order: custom app icons and a few more events (key release, mouse wheel), window resizing,
file-descriptor duplication with real console descriptors and pipes (`dup`, `dup2`, `pipe`), and sockets.
