#include "ulib.h"
int main(int argc, char **argv) {
    const char *how = argc > 1 ? argv[1] : "null";
    puts_("crash: about to do '"); puts_(how); puts_("'\n");
    if (how[0] == 'n') { *(volatile int *)0 = 1; }                 /* null pointer */
    else if (how[0] == 'k') { *(volatile int *)0x100000 = 1; }     /* kernel memory */
    else if (how[0] == 'u') { __asm__ volatile("ud2"); }           /* illegal instruction */
    else if (how[0] == 'd') { volatile int z = 0; return 5 / z; }  /* divide by zero */
    else if (how[0] == 'p') { __asm__ volatile("cli"); }           /* privileged instruction */
    return 0;
}
