# Input

| File | Purpose |
| --- | --- |
| `ps2.c` | 8042 controller bring-up: detects a missing controller, forces the translation mode the key tables expect, sets the keyboard to scancode set 2 and starts scanning. Uses generous timeouts for embedded-controller keyboards |
| `keyboard.c` | Scancode decoding and the keyboard interrupt handler |
| `mouse/` | PS/2 mouse driver |
| `input.c` | The shared interrupt-safe event queue |
| `readline.c` | The line editor with history |

Without an 8042 (USB-only machines) `ps2_present()` is false, the polling loops are skipped and no PS/2 input exists; USB input is not implemented.
