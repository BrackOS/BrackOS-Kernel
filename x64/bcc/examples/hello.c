#include <stdio.h>

int main(int argc, char **argv) {
    printf("Hello from a program compiled on BrackOS!\n");
    for (int i = 0; i < argc; i++) printf("  arg %d: %s\n", i, argv[i]);
    return 0;
}
