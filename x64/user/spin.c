#include "ulib.h"
/* Never yields: proves the timer preempts user code. Prints a dot every ~0.5 s of CPU work. */
int main(int argc, char **argv) {
    long rounds = (argc > 1) ? (argv[1][0] - '0') : 3;
    for (long r = 0; r < rounds; r++) {
        volatile unsigned long x = 0;
        for (unsigned long i = 0; i < 300000000UL; i++) x += i;
        puts_("spin: round "); put_num(r + 1); puts_(" done (pid "); put_num(getpid()); puts_(")\n");
    }
    return 0;
}
