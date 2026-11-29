#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    int limit = argc > 1 ? atoi(argv[1]) : 50;
    char *composite = calloc(limit + 1, 1);
    int count = 0;
    for (int i = 2; i <= limit; i++) {
        if (composite[i]) continue;
        printf("%d ", i);
        count++;
        for (long j = (long)i * i; j <= limit; j += i) composite[j] = 1;
    }
    printf("\n%d primes up to %d\n", count, limit);
    free(composite);
    return 0;
}
