#include "ulib.h"
int main(int argc, char **argv) {
    puts_("Hello from user mode! pid=");
    put_num(getpid());
    puts_(" parent=");
    put_num(getppid());
    puts_("\n");
    for (int i = 0; i < argc; i++) { puts_("  arg "); put_num(i); puts_(": "); puts_(argv[i]); puts_("\n"); }
    return 0;
}
