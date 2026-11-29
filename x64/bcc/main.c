#include "bcc.h"

static void usage(void) {
    os_write_err("usage: bcc [-I dir] [-D name[=value]] input.c [-o output]\n", 58);
    os_exit(2);
}

int bcc_main(int argc, char **argv) {
    const char *input = 0, *output = "a.out";
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-o")) { if (++i >= argc) usage(); output = argv[i]; }
        else if (!strncmp(a, "-o", 2)) output = a + 2;
        else if (!strncmp(a, "-I", 2)) {
            if (a[2]) pp_add_include_path(a + 2);
            else { if (++i >= argc) usage(); pp_add_include_path(argv[i]); }
        } else if (!strncmp(a, "-D", 2)) {
            const char *d = a[2] ? a + 2 : (++i < argc ? argv[i] : 0);
            if (!d) usage();
            const char *eq = strchr(d, '=');
            if (eq) pp_define(xstrndup(d, (size_t)(eq - d)), eq + 1);
            else pp_define(d, "1");
        } else if (a[0] == '-') usage();
        else input = a;
    }
    if (!input) usage();

    pp_define("__BRACKOS__", "1");
    pp_define("__x86_64__", "1");
    pp_define("__STDC__", "1");
    pp_define("__STDC_VERSION__", "199901L");

    size_t len;
    char *src = os_read_file(input, &len);
    if (!src) fatal("cannot read '%s'", input);
    Token *tok = tokenize(input, src);
    tok = preprocess(tok);
    Obj *prog = parse(tok);
    codegen(prog);
    if (write_elf(output, prog) != 0) fatal("cannot write '%s'", output);
    return 0;
}
