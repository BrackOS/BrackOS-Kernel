#ifndef KEYBOARD_H
#define KEYBOARD_H

/* PS/2 keyboard scan codes */
#define SC_LSHIFT      0x2A
#define SC_RSHIFT      0x36
#define SC_LSHIFT_REL  0xAA
#define SC_RSHIFT_REL  0xB6

/* Special keys returned by keyboard_getchar() (control-character range) */
#define KEY_UP     0x11
#define KEY_DOWN   0x12
#define KEY_LEFT   0x13
#define KEY_RIGHT  0x14
#define KEY_HOME   0x1C
#define KEY_END    0x1D
#define KEY_DELETE 0x1E

void keyboard_init(void);
void keyboard_enable_irq(void);      /* switch from polling to the IRQ1 handler */
void keyboard_irq_handler(void);     /* called from the IRQ1 interrupt */
void keyboard_poll(void);            /* poll by hand (no-op once IRQ1 is on) */
void keyboard_service(void);         /* drain the controller even with IRQ1 on (lost interrupts) */
int  keyboard_irq_active(void);
int keyboard_has_input(void);
void keyboard_mouse_keys(int on);    /* arrows move the pointer, right Ctrl/Alt click */
char keyboard_getchar(void);

#endif
