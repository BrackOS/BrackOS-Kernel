#include "ulib.h"
int main(int argc, char **argv) {
    (void)argc; (void)argv;
    int shared = 100;                    /* the child gets its own copy */
    long pid = fork();
    if (pid == 0) {
        shared += 1;
        puts_("  child:  pid="); put_num(getpid()); puts_(" shared="); put_num(shared); puts_("\n");
        msleep(50);
        return 42;
    }
    int status = 0;
    long done = wait4(pid, &status, 0);
    puts_("  parent: child "); put_num(done); puts_(" exited with code "); put_num((status >> 8) & 0xFF);
    puts_(", my shared="); put_num(shared); puts_("\n");

    /* fork several children that run at the same time */
    for (int i = 0; i < 3; i++) {
        if (fork() == 0) { msleep(10 * (3 - i)); puts_("  worker "); put_num(i); puts_(" done\n"); return i; }
    }
    int n = 0, st;
    while (wait4(-1, &st, 0) > 0) n++;
    puts_("  parent: collected "); put_num(n); puts_(" workers\n");

    /* replace this process with another program */
    char *args[] = { "hello", "via", "execve", 0 };
    execve("hello", args, 0);
    puts_("execve failed\n");
    return 1;
}
