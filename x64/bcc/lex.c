#include "bcc.h"

static const char *cur_file;
static int cur_line;

int tok_is(Token *t, const char *s) {
    size_t n = strlen(s);
    return (size_t)t->len == n && !memcmp(t->str, s, n);
}

static Token *new_token(TokenKind kind, const char *start, const char *end) {
    Token *t = xalloc(sizeof(Token));
    t->kind = kind;
    t->str = start;
    t->len = (int)(end - start);
    t->file = cur_file;
    t->line = cur_line;
    return t;
}

static int is_ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$'; }
static int is_ident_char(char c) { return is_ident_start(c) || (c >= '0' && c <= '9'); }
static int hexval(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

static int read_escape(const char **pp) {
    const char *p = *pp;
    int c;
    if (*p >= '0' && *p <= '7') {
        c = *p++ - '0';
        if (*p >= '0' && *p <= '7') { c = c * 8 + (*p++ - '0'); if (*p >= '0' && *p <= '7') c = c * 8 + (*p++ - '0'); }
        *pp = p;
        return c;
    }
    if (*p == 'x') {
        p++;
        if (hexval(*p) < 0) error_at(cur_file, cur_line, "invalid hex escape");
        c = 0;
        while (hexval(*p) >= 0) c = c * 16 + hexval(*p++);
        *pp = p;
        return c;
    }
    c = *p++;
    *pp = p;
    switch (c) {
        case 'a': return 7;
        case 'b': return 8;
        case 'e': return 27;
        case 'f': return 12;
        case 'n': return 10;
        case 'r': return 13;
        case 't': return 9;
        case 'v': return 11;
        default: return c;
    }
}

static Token *read_string(const char *start) {
    const char *p = start + 1;
    size_t span = 0;
    while (p[span] && p[span] != '"' && p[span] != '\n') span += (p[span] == '\\' && p[span + 1]) ? 2 : 1;
    char *buf = xalloc(span + 1);
    int n = 0;
    while (*p != '"') {
        if (*p == '\n' || *p == 0) error_at(cur_file, cur_line, "unterminated string literal");
        if (*p == '\\') { p++; buf[n++] = (char)read_escape(&p); }
        else buf[n++] = *p++;
    }
    buf[n++] = 0;
    Token *t = new_token(TK_STR, start, p + 1);
    t->sval = buf;
    t->slen = n;
    return t;
}

static Token *read_char(const char *start) {
    const char *p = start + 1;
    int c;
    if (*p == '\\') { p++; c = read_escape(&p); }
    else if (*p == '\'' || *p == '\n' || *p == 0) { error_at(cur_file, cur_line, "bad character constant"); }
    else c = (unsigned char)*p++;
    if (*p != '\'') error_at(cur_file, cur_line, "multi-character constants are not supported");
    Token *t = new_token(TK_NUM, start, p + 1);
    t->val = (signed char)c;
    t->ty = ty_int;
    return t;
}

static Token *read_number(const char *start) {
    const char *p = start;
    int base = 10;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && hexval(p[2]) >= 0) { p += 2; base = 16; }
    else if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B') && (p[2] == '0' || p[2] == '1')) { p += 2; base = 2; }
    else if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') base = 8;

    uint64_t v = 0;
    for (;; p++) {
        int d = hexval(*p);
        if (d < 0) break;
        if (base != 16 && d >= 10) break;                  /* a letter: suffix or exponent */
        if (d >= base) error_at(cur_file, cur_line, "invalid digit in number");
        v = v * (uint64_t)base + (uint64_t)d;
    }

    /* floating point: recognised only to give a clear message later */
    if (base == 10 && (*p == '.' || *p == 'e' || *p == 'E')) {
        while (is_ident_char(*p) || *p == '.' || ((*p == '+' || *p == '-') && (p[-1] == 'e' || p[-1] == 'E'))) p++;
        Token *t = new_token(TK_NUM, start, p);
        t->is_float = 1;
        t->ty = ty_int;
        return t;
    }

    int is_u = 0, is_l = 0;
    for (;;) {
        if ((*p == 'u' || *p == 'U') && !is_u) { is_u = 1; p++; }
        else if ((*p == 'l' || *p == 'L') && is_l < 2) { is_l++; p++; }
        else break;
    }
    if (is_ident_char(*p)) error_at(cur_file, cur_line, "invalid number");

    Type *ty;
    int b10 = (base == 10);
    if (is_l) {
        ty = is_u ? ty_ulong : ty_long;
        if (!is_u && !b10 && v > 0x7FFFFFFFFFFFFFFFull) ty = ty_ulong;
    } else if (is_u) {
        ty = v >> 32 ? ty_ulong : ty_uint;
    } else if (b10) {
        ty = v >> 31 ? ty_long : ty_int;
    } else {
        ty = v >> 63 ? ty_ulong : v >> 32 ? ty_long : v >> 31 ? ty_uint : ty_int;
    }
    Token *t = new_token(TK_NUM, start, p);
    t->val = (int64_t)v;
    t->ty = ty;
    return t;
}

static const char *puncts[] = {
    "<<=", ">>=", "...", "==", "!=", "<=", ">=", "->", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=",
    "&&", "||", "<<", ">>", "++", "--", "##", 0
};

Token *tokenize(const char *file, char *src) {
    cur_file = file;
    cur_line = 1;

    /* backslash-newline joins lines */
    {
        char *r = src, *w = src;
        while (*r) {
            if (r[0] == '\\' && r[1] == '\n') { r += 2; continue; }
            if (r[0] == '\\' && r[1] == '\r' && r[2] == '\n') { r += 3; continue; }
            *w++ = *r++;
        }
        *w = 0;
    }

    Token head = {0};
    Token *cur = &head;
    int at_bol = 1, has_space = 0;
    char *p = src;

    while (*p) {
        if (*p == '\n') { cur_line++; p++; at_bol = 1; has_space = 0; continue; }
        if (*p == '\r' || *p == ' ' || *p == '\t' || *p == '\f' || *p == '\v') { p++; has_space = 1; continue; }
        if (p[0] == '/' && p[1] == '/') { while (*p && *p != '\n') p++; has_space = 1; continue; }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/')) { if (*p == '\n') cur_line++; p++; }
            if (!*p) error_at(file, cur_line, "unterminated comment");
            p += 2;
            has_space = 1;
            continue;
        }

        Token *t;
        if ((*p >= '0' && *p <= '9') || (p[0] == '.' && p[1] >= '0' && p[1] <= '9')) {
            if (p[0] == '.') {
                const char *q = p;
                while (is_ident_char(*q) || *q == '.' || ((*q == '+' || *q == '-') && (q[-1] == 'e' || q[-1] == 'E'))) q++;
                t = new_token(TK_NUM, p, q);
                t->is_float = 1;
                t->ty = ty_int;
            } else t = read_number(p);
        }
        else if (*p == '"') t = read_string(p);
        else if (*p == '\'') t = read_char(p);
        else if (is_ident_start(*p)) {
            const char *q = p + 1;
            while (is_ident_char(*q)) q++;
            t = new_token(TK_IDENT, p, q);
        } else {
            const char *found = 0;
            for (int i = 0; puncts[i]; i++) {
                size_t n = strlen(puncts[i]);
                if (!memcmp(p, puncts[i], n)) { found = puncts[i]; break; }
            }
            size_t n = found ? strlen(found) : 1;
            if (!found && (*p < 33 || *p > 126)) error_at(file, cur_line, "invalid character");
            t = new_token(TK_PUNCT, p, p + n);
        }
        t->at_bol = at_bol;
        t->has_space = has_space;
        at_bol = has_space = 0;
        p = (char *)t->str + t->len;
        cur = cur->next = t;
    }
    cur = cur->next = new_token(TK_EOF, p, p);
    cur->at_bol = 1;
    return head.next;
}
