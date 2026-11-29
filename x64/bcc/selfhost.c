/* The whole compiler as one translation unit, so bcc can compile itself:
 *   cc /src/selfhost.c -o /bin/cc2        (on BrackOS or a Linux host)
 * It uses the compiler's own C runtime instead of a host C library. */
#define BCC_FREESTANDING 1
#define BCC_SELFHOST 1
#include <stdarg.h>
#include "util.c"
#include "lex.c"
#include "pp.c"
#include "parse.c"
#include "codegen.c"
#include "main.c"
#include "os_brack.c"
#include "rt_embed.c"
