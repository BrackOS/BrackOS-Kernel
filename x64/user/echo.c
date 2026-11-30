#include "ulib.h"
/* Reads lines from the keyboard until an empty line or "quit" */
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    char buf[128];
    for (;;) {
        puts_("echo> ");
        long n = read(0, buf, sizeof buf - 1);
        if (n <= 1) break;
        buf[n] = 0;
        if (buf[0] == 'q' && buf[1] == 'u') break;
        puts_("you said: "); puts_(buf);
    }
    puts_("bye\n");
    return 0;
}
