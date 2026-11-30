# Display

Contains the text/framebuffer console, pixel and font rendering, cursor, window manager, and GUI command surface. The VGA console falls back to text mode when GRUB does not provide a usable 32-bit framebuffer.

`desktop.c` is the graphical desktop (taskbar, Start menu, windows) started by the `gui` shell command; it reads its colours from `/Settings/OS/desktop.txt`. `window.c` and `gui_commands.c` are the older, unused window stubs. `make gui-test` runs the desktop on a fake screen and writes pictures to `build/gui`.
