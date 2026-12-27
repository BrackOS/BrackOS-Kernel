#include "multiboot.h"
#include "string.h"
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint32_t type;
    uint32_t size;
} mb_tag_t;

static uint32_t mbi_addr = 0;

void multiboot_init(uint32_t addr) {
    mbi_addr = addr;
}

const void *multiboot_find_tag(uint32_t wanted) {
    if (mbi_addr == 0) return NULL;

    uint32_t total = *(const uint32_t *)(uintptr_t)mbi_addr;
    const uint8_t *p = (const uint8_t *)(uintptr_t)(mbi_addr + 8);  /* skip total_size + reserved */
    const uint8_t *end = (const uint8_t *)(uintptr_t)(mbi_addr + total);

    while (p < end) {
        const mb_tag_t *t = (const mb_tag_t *)p;
        if (t->type == MB_TAG_END) break;
        if (t->type == wanted) return p;
        p += (t->size + 7) & ~7u;   /* tags are 8-byte aligned */
    }
    return NULL;
}

/* Is `word` one of the space-separated words on the kernel command line
 * (the text after the kernel name in the GRUB menu entry)? */
int multiboot_cmdline_has(const char *word) {
    const char *tag = (const char *)multiboot_find_tag(1);   /* type 1: boot command line */
    if (!tag) return 0;
    const char *cmd = tag + 8;                                /* after the tag's type and size */
    size_t wl = strlen(word);
    while (*cmd) {
        while (*cmd == ' ') cmd++;
        const char *start = cmd;
        while (*cmd && *cmd != ' ') cmd++;
        if ((size_t)(cmd - start) == wl && strncmp(start, word, wl) == 0) return 1;
    }
    return 0;
}

int multiboot_module(int index, uint32_t *start, uint32_t *end, const char **name) {
    if (mbi_addr == 0) return 0;
    uint32_t total = *(const uint32_t *)(uintptr_t)mbi_addr;
    const uint8_t *p = (const uint8_t *)(uintptr_t)(mbi_addr + 8);
    const uint8_t *limit = (const uint8_t *)(uintptr_t)(mbi_addr + total);
    int n = 0;
    while (p < limit) {
        const mb_tag_t *t = (const mb_tag_t *)p;
        if (t->type == MB_TAG_END) break;
        if (t->type == MB_TAG_MODULE && t->size >= 16) {
            if (n == index) {
                const uint32_t *w = (const uint32_t *)p;
                *start = w[2];
                *end = w[3];
                *name = (const char *)(p + 16);
                return 1;
            }
            n++;
        }
        p += (t->size + 7) & ~7u;
    }
    return 0;
}
