#ifndef PS2_H
#define PS2_H

#include <stdint.h>

/* The 8042 PS/2 controller that sits behind both the keyboard and the mouse
 * on PCs and laptops (the internal laptop keyboard is normally wired to it). */

int  ps2_init(void);       /* bring the controller and keyboard to a known state; 1 if present */
int  ps2_present(void);    /* is there an 8042 at all? (0 on USB-only machines) */
int  ps2_kbd_ok(void);     /* did the keyboard answer during ps2_init()? */

#endif
