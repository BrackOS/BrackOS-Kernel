# Input

Contains the PS/2 keyboard driver, shared interrupt-safe event queue, and shell line editor. The PS/2 mouse implementation is isolated in [`mouse/`](mouse/README.md). Device interrupt handlers enqueue events; consumers poll or wait through the common input API.
