#include "embedded.h"
#include "string.h"
#include "vga.h"

/* Each program is pulled in with .incbin; the path is relative to the build
 * directory (the project root). `make` builds the user programs first. */
#define EMBED(sym, path)                                    \
    __asm__(".section .rodata\n"                            \
            ".balign 16\n"                                  \
            ".global " #sym "_start\n"                      \
            #sym "_start:\n"                                \
            ".incbin \"" path "\"\n"                        \
            ".global " #sym "_end\n"                        \
            #sym "_end:\n"                                  \
            ".byte 0\n"                                     \
            ".text\n");                                     \
    extern const uint8_t sym##_start[], sym##_end[];

/* No programs are built into this release. To embed one, add a line such as
 *     EMBED(prog_hello, "user/hello.elf")
 * and list it below (and make the Makefile build it before this file). */
typedef struct { const char *name; const uint8_t *start, *end; } embedded_t;

/* ends with an entry whose name is 0 */
static const embedded_t programs[] = {
    { 0, 0, 0 }
};

int embedded_find(const char *name, const uint8_t **data, size_t *len) {
    /* accept "hello", "/bin/hello" and "hello.elf" */
    const char *base = name;
    for (const char *p = name; *p; p++) if (*p == '/') base = p + 1;
    char clean[24];
    strncpy_safe(clean, base, sizeof(clean));
    size_t n = strlen(clean);
    if (n > 4 && strcmp(clean + n - 4, ".elf") == 0) clean[n - 4] = '\0';

    for (const embedded_t *p = programs; p->name; p++) {
        if (strcmp(clean, p->name) == 0) {
            *data = p->start;
            *len = (size_t)(p->end - p->start);
            return 0;
        }
    }
    return -1;
}

void embedded_list(void) {
    if (!programs[0].name) vga_print("  (none built in; programs live on the disk in /bin)\n");
    for (const embedded_t *p = programs; p->name; p++) {
        vga_print("  ");
        vga_print(p->name);
        vga_print("\n");
    }
}
