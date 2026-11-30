#include "ulib.h"
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    char *a = (char *)brk(0);
    char *b = (char *)brk(a + 3 * 4096);
    puts_("brk: "); put_num(b - a); puts_(" bytes gained\n");
    for (int i = 0; i < 3 * 4096; i++) b[-1 - i] = (char)i;
    long m = sys6(SYS_mmap, 0, 8192, 3, 0x22, -1, 0);            /* anonymous, read+write */
    if (m < 0) { puts_("mmap failed\n"); return 1; }
    ((volatile char *)m)[8191] = 7;
    puts_("mmap ok, wrote at the end of 8 KB\n");
    sys2(SYS_munmap, m, 8192);
    puts_("memtest ok\n");
    return 0;
}
