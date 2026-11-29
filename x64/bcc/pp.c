/* Preprocessor: #include, #define (object and function-like, # and ##), conditionals. */
#include "bcc.h"

typedef struct Macro Macro;
struct Macro {
    Macro *next;
    const char *name;
    int is_func, is_variadic, nparams;
    const char **params;
    Token *body;                 /* ends with an EOF token */
};
#define MACRO_BUCKETS 512
static Macro *macros[MACRO_BUCKETS];

typedef struct CondIncl CondIncl;
struct CondIncl { CondIncl *next; int state; int included; };   /* state: 1 then, 2 elif, 3 else */
static CondIncl *cond_stack;

static const char *include_paths[16];
static int n_include_paths;
static const char *once_files[256];
static int n_once;
static int include_depth;

void pp_add_include_path(const char *dir) { if (n_include_paths < 16) include_paths[n_include_paths++] = dir; }

/* ---- helpers ---- */

static unsigned hash_name(const char *s, int len) {
    unsigned h = 2166136261u;
    for (int i = 0; i < len; i++) h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h % MACRO_BUCKETS;
}

static Macro *find_macro_n(const char *name, int len) {
    for (Macro *m = macros[hash_name(name, len)]; m; m = m->next)
        if ((int)strlen(m->name) == len && !memcmp(m->name, name, (size_t)len)) return m;
    return 0;
}
static Macro *find_macro(Token *t) { return t->kind == TK_IDENT ? find_macro_n(t->str, t->len) : 0; }

static void undef_macro(const char *name, int len) {
    Macro **pp = &macros[hash_name(name, len)];
    while (*pp) {
        if ((int)strlen((*pp)->name) == len && !memcmp((*pp)->name, name, (size_t)len)) { *pp = (*pp)->next; return; }
        pp = &(*pp)->next;
    }
}

static Token *copy_token(Token *t) { Token *c = xalloc(sizeof(Token)); *c = *t; c->next = 0; return c; }

static Token *new_eof(Token *near) {
    Token *e = copy_token(near);
    e->kind = TK_EOF; e->len = 0; e->at_bol = 1;
    return e;
}

static Token *copy_list_to_eof(Token *t) {
    Token head = {0}, *cur = &head;
    for (; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
    cur->next = new_eof(t);
    return head.next;
}

/* Join list a (EOF terminated) in front of b */
static Token *append(Token *a, Token *b) {
    if (a->kind == TK_EOF) return b;
    Token head = {0}, *cur = &head;
    for (; a->kind != TK_EOF; a = a->next) cur = cur->next = copy_token(a);
    cur->next = b;
    return head.next;
}

static int hs_contains(Hideset *hs, const char *name, int len) {
    for (; hs; hs = hs->next) if ((int)strlen(hs->name) == len && !memcmp(hs->name, name, (size_t)len)) return 1;
    return 0;
}
static Hideset *hs_add(Hideset *hs, const char *name) {
    Hideset *h = xalloc(sizeof(Hideset));
    h->name = name; h->next = hs;
    return h;
}
static Hideset *hs_union(Hideset *a, Hideset *b) {
    Hideset *r = b;
    for (; a; a = a->next) if (!hs_contains(r, a->name, (int)strlen(a->name))) r = hs_add(r, a->name);
    return r;
}
static Hideset *hs_intersect(Hideset *a, Hideset *b) {
    Hideset *r = 0;
    for (; a; a = a->next) if (hs_contains(b, a->name, (int)strlen(a->name))) r = hs_add(r, a->name);
    return r;
}
static Token *add_hideset(Token *t, Hideset *hs) {
    for (Token *p = t; p->kind != TK_EOF; p = p->next) p->hs = hs_union(hs, p->hs);
    return t;
}

static Token *skip_line(Token *t) { while (!t->at_bol) t = t->next; return t; }

/* ---- macro definition ---- */

static void add_macro(const char *name, Macro *m) {
    undef_macro(name, (int)strlen(name));
    unsigned h = hash_name(name, (int)strlen(name));
    m->name = name;
    m->next = macros[h];
    macros[h] = m;
}

static Token *read_define(Token *tok) {          /* tok = the name token */
    if (tok->kind != TK_IDENT) error_at(tok->file, tok->line, "macro name must be an identifier");
    const char *name = xstrndup(tok->str, (size_t)tok->len);
    Token *name_tok = tok;
    tok = tok->next;
    Macro *m = xalloc(sizeof(Macro));
    if (tok_is(tok, "(") && !tok->has_space) {
        m->is_func = 1;
        tok = tok->next;
        const char *params[32];
        int n = 0;
        while (!tok_is(tok, ")")) {
            if (n) { if (!tok_is(tok, ",")) error_at(tok->file, tok->line, "expected ',' in macro parameters"); tok = tok->next; }
            if (tok_is(tok, "...")) {
                m->is_variadic = 1;
                params[n++] = "__VA_ARGS__";
                tok = tok->next;
                if (!tok_is(tok, ")")) error_at(tok->file, tok->line, "expected ')'");
                break;
            }
            if (tok->kind != TK_IDENT || n >= 32) error_at(tok->file, tok->line, "bad macro parameter");
            params[n++] = xstrndup(tok->str, (size_t)tok->len);
            tok = tok->next;
        }
        tok = tok->next;
        m->nparams = n;
        m->params = xalloc(sizeof(char *) * (size_t)(n ? n : 1));
        for (int i = 0; i < n; i++) m->params[i] = params[i];
    }
    Token head = {0}, *cur = &head;
    while (!tok->at_bol) { cur = cur->next = copy_token(tok); tok = tok->next; }
    cur->next = new_eof(name_tok);
    m->body = head.next;
    add_macro(name, m);
    return tok;
}

void pp_define(const char *name, const char *value) {
    char *src = xstrndup(value, strlen(value));
    Token *body = tokenize("<command line>", src);
    Macro *m = xalloc(sizeof(Macro));
    Token head = {0}, *cur = &head;
    for (; body->kind != TK_EOF; body = body->next) cur = cur->next = copy_token(body);
    cur->next = body;
    m->body = head.next;
    add_macro(xstrndup(name, strlen(name)), m);
}

/* ---- macro expansion ---- */

typedef struct MacroArg MacroArg;
struct MacroArg { MacroArg *next; const char *name; Token *tok; };    /* tok ends with EOF */

static Token *expand_tokens(Token *tok);

static Token *read_one_arg(Token **rest, Token *tok, int variadic) {
    Token head = {0}, *cur = &head;
    int depth = 0;
    for (;; tok = tok->next) {
        if (tok->kind == TK_EOF) error_at(tok->file, tok->line, "unterminated macro invocation");
        if (depth == 0 && tok_is(tok, ")")) break;
        if (depth == 0 && !variadic && tok_is(tok, ",")) break;
        if (tok_is(tok, "(")) depth++;
        if (tok_is(tok, ")")) depth--;
        cur = cur->next = copy_token(tok);
    }
    cur->next = new_eof(tok);
    *rest = tok;
    return head.next;
}

static MacroArg *read_args(Token **rest, Token *tok, Macro *m) {   /* tok after '(' */
    MacroArg head = {0}, *cur = &head;
    int i = 0;
    for (; i < m->nparams; i++) {
        if (i && !(m->is_variadic && i == m->nparams - 1 && tok_is(tok, ")"))) {
            if (!tok_is(tok, ",")) break;
            tok = tok->next;
        }
        if (tok_is(tok, ")") && i == m->nparams - 1 && m->is_variadic) {
            MacroArg *a = xalloc(sizeof(MacroArg));
            a->name = m->params[i];
            a->tok = new_eof(tok);
            cur = cur->next = a;
            continue;
        }
        MacroArg *a = xalloc(sizeof(MacroArg));
        a->name = m->params[i];
        a->tok = read_one_arg(&tok, tok, m->is_variadic && i == m->nparams - 1);
        cur = cur->next = a;
    }
    if (m->nparams == 0 && !tok_is(tok, ")")) {
        /* allow f( ) with only whitespace; anything else is an error */
        error_at(tok->file, tok->line, "too many macro arguments");
    }
    if (i < m->nparams) error_at(tok->file, tok->line, "too few macro arguments");
    if (!tok_is(tok, ")")) error_at(tok->file, tok->line, "too many macro arguments");
    *rest = tok;
    return head.next;
}

static MacroArg *find_arg(MacroArg *args, Token *t) {
    if (t->kind != TK_IDENT) return 0;
    for (MacroArg *a = args; a; a = a->next)
        if ((int)strlen(a->name) == t->len && !memcmp(a->name, t->str, (size_t)t->len)) return a;
    return 0;
}

static Token *make_str_token(Token *near, const char *s, int n) {
    Token *t = copy_token(near);
    t->kind = TK_STR;
    t->sval = xalloc((size_t)n + 1);
    memcpy(t->sval, s, (size_t)n);
    t->slen = n + 1;
    t->str = t->sval; t->len = n;
    return t;
}

static Token *stringize(Token *near, Token *arg) {
    char buf[1024];
    int n = 0;
    for (Token *t = arg; t->kind != TK_EOF; t = t->next) {
        if (t != arg && t->has_space && n < (int)sizeof(buf) - 1) buf[n++] = ' ';
        for (int i = 0; i < t->len && n < (int)sizeof(buf) - 3; i++) {
            char c = t->str[i];
            if ((t->kind == TK_STR || (t->len > 0 && t->str[0] == '\'')) && (c == '"' || c == '\\')) buf[n++] = '\\';
            buf[n++] = c;
        }
    }
    return make_str_token(near, buf, n);
}

static Token *paste(Token *lhs, Token *rhs) {
    int n = lhs->len + rhs->len;
    char *buf = xalloc((size_t)n + 1);
    memcpy(buf, lhs->str, (size_t)lhs->len);
    memcpy(buf + lhs->len, rhs->str, (size_t)rhs->len);
    Token *t = tokenize(lhs->file, buf);
    if (t->kind == TK_EOF || t->next->kind != TK_EOF) error_at(lhs->file, lhs->line, "pasting does not give a valid token");
    t->line = lhs->line;
    t->has_space = lhs->has_space;
    t->at_bol = 0;
    return t;
}

static Token *subst(Token *tok, MacroArg *args) {
    Token head = {0}, *cur = &head;
    while (tok->kind != TK_EOF) {
        if (tok_is(tok, "#")) {
            MacroArg *a = find_arg(args, tok->next);
            if (!a) error_at(tok->file, tok->line, "'#' is not followed by a macro parameter");
            cur = cur->next = stringize(tok, a->tok);
            tok = tok->next->next;
            continue;
        }
        if (tok_is(tok, ",") && tok_is(tok->next, "##")) {            /* GNU: , ## __VA_ARGS__ */
            MacroArg *a = find_arg(args, tok->next->next);
            if (a && a->tok->kind == TK_EOF) { tok = tok->next->next->next; continue; }
        }
        if (tok_is(tok, "##")) {
            if (cur == &head) error_at(tok->file, tok->line, "'##' cannot start a macro");
            tok = tok->next;
            MacroArg *a = find_arg(args, tok);
            if (a) {
                if (a->tok->kind != TK_EOF) {
                    *cur = *paste(cur, a->tok);
                    for (Token *t = a->tok->next; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
                }
            } else {
                *cur = *paste(cur, tok);
            }
            tok = tok->next;
            continue;
        }
        MacroArg *a = find_arg(args, tok);
        if (a && tok_is(tok->next, "##")) {
            Token *rhs = tok->next->next;
            if (a->tok->kind == TK_EOF) {
                MacroArg *b = find_arg(args, rhs);
                if (b) { for (Token *t = b->tok; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t); tok = rhs->next; }
                else tok = tok->next->next;
                continue;
            }
            for (Token *t = a->tok; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
            tok = tok->next;
            continue;
        }
        if (a) {
            Token *exp = expand_tokens(copy_list_to_eof(a->tok));
            for (Token *t = exp; t->kind != TK_EOF; t = t->next) cur = cur->next = copy_token(t);
            tok = tok->next;
            continue;
        }
        cur = cur->next = copy_token(tok);
        tok = tok->next;
    }
    cur->next = tok;
    return head.next;
}

static int expand_macro(Token **rest, Token *tok) {
    if (tok->kind != TK_IDENT) return 0;
    if (hs_contains(tok->hs, tok->str, tok->len)) return 0;

    if (tok_is(tok, "__LINE__")) {
        Token *t = copy_token(tok);
        t->kind = TK_NUM; t->val = tok->line; t->ty = ty_int;
        t->next = tok->next; *rest = t; return 1;
    }
    if (tok_is(tok, "__FILE__")) {
        Token *t = make_str_token(tok, tok->file, (int)strlen(tok->file));
        t->next = tok->next; *rest = t; return 1;
    }

    Macro *m = find_macro(tok);
    if (!m) return 0;
    Hideset *self = hs_add(0, m->name);

    if (!m->is_func) {
        Hideset *hs = hs_union(tok->hs, self);
        Token *body = add_hideset(copy_list_to_eof(m->body), hs);
        for (Token *t = body; t->kind != TK_EOF; t = t->next) { t->line = tok->line; t->file = tok->file; t->at_bol = 0; }
        if (body->kind != TK_EOF) { body->has_space = tok->has_space; body->at_bol = tok->at_bol; }
        *rest = append(body, tok->next);
        return 1;
    }
    if (!tok_is(tok->next, "(")) return 0;
    Token *rparen;
    MacroArg *args = read_args(&rparen, tok->next->next, m);
    Hideset *hs = hs_union(hs_intersect(tok->hs, rparen->hs), self);
    Token *body = subst(copy_list_to_eof(m->body), args);
    add_hideset(body, hs);
    for (Token *t = body; t->kind != TK_EOF; t = t->next) { t->line = tok->line; t->file = tok->file; t->at_bol = 0; }
    if (body->kind != TK_EOF) { body->has_space = tok->has_space; body->at_bol = tok->at_bol; }
    *rest = append(body, rparen->next);
    return 1;
}

static Token *expand_tokens(Token *tok) {
    Token head = {0}, *cur = &head;
    while (tok->kind != TK_EOF) {
        if (expand_macro(&tok, tok)) continue;
        cur = cur->next = tok;
        tok = tok->next;
    }
    cur->next = tok;
    return head.next;
}

/* ---- #if expressions ---- */

typedef struct { Token *t; } Ev;
static int64_t ev_cond(Ev *e);

static int64_t ev_primary(Ev *e) {
    Token *t = e->t;
    if (tok_is(t, "(")) {
        e->t = t->next;
        int64_t v = ev_cond(e);
        if (!tok_is(e->t, ")")) error_at(t->file, t->line, "expected ')' in #if");
        e->t = e->t->next;
        return v;
    }
    if (t->kind == TK_NUM) { if (t->is_float) error_at(t->file, t->line, "floating point in #if"); e->t = t->next; return t->val; }
    error_at(t->file, t->line, "invalid #if expression");
}

static int64_t ev_unary(Ev *e) {
    Token *t = e->t;
    if (tok_is(t, "+")) { e->t = t->next; return ev_unary(e); }
    if (tok_is(t, "-")) { e->t = t->next; return -ev_unary(e); }
    if (tok_is(t, "!")) { e->t = t->next; return !ev_unary(e); }
    if (tok_is(t, "~")) { e->t = t->next; return ~ev_unary(e); }
    return ev_primary(e);
}

static int64_t ev_mul(Ev *e) {
    int64_t v = ev_unary(e);
    for (;;) {
        Token *t = e->t;
        if (tok_is(t, "*")) { e->t = t->next; v *= ev_unary(e); }
        else if (tok_is(t, "/") || tok_is(t, "%")) {
            e->t = t->next;
            int64_t r = ev_unary(e);
            if (r == 0) error_at(t->file, t->line, "division by zero in #if");
            v = tok_is(t, "/") ? v / r : v % r;
        } else return v;
    }
}
static int64_t ev_add(Ev *e) {
    int64_t v = ev_mul(e);
    for (;;) {
        Token *t = e->t;
        if (tok_is(t, "+")) { e->t = t->next; v += ev_mul(e); }
        else if (tok_is(t, "-")) { e->t = t->next; v -= ev_mul(e); }
        else return v;
    }
}
static int64_t ev_shift(Ev *e) {
    int64_t v = ev_add(e);
    for (;;) {
        Token *t = e->t;
        if (tok_is(t, "<<")) { e->t = t->next; v <<= ev_add(e); }
        else if (tok_is(t, ">>")) { e->t = t->next; v >>= ev_add(e); }
        else return v;
    }
}
static int64_t ev_rel(Ev *e) {
    int64_t v = ev_shift(e);
    for (;;) {
        Token *t = e->t;
        if (tok_is(t, "<")) { e->t = t->next; v = v < ev_shift(e); }
        else if (tok_is(t, "<=")) { e->t = t->next; v = v <= ev_shift(e); }
        else if (tok_is(t, ">")) { e->t = t->next; v = v > ev_shift(e); }
        else if (tok_is(t, ">=")) { e->t = t->next; v = v >= ev_shift(e); }
        else return v;
    }
}
static int64_t ev_eq(Ev *e) {
    int64_t v = ev_rel(e);
    for (;;) {
        Token *t = e->t;
        if (tok_is(t, "==")) { e->t = t->next; v = v == ev_rel(e); }
        else if (tok_is(t, "!=")) { e->t = t->next; v = v != ev_rel(e); }
        else return v;
    }
}
static int64_t ev_band(Ev *e) { int64_t v = ev_eq(e); while (tok_is(e->t, "&")) { e->t = e->t->next; v &= ev_eq(e); } return v; }
static int64_t ev_bxor(Ev *e) { int64_t v = ev_band(e); while (tok_is(e->t, "^")) { e->t = e->t->next; v ^= ev_band(e); } return v; }
static int64_t ev_bor(Ev *e) { int64_t v = ev_bxor(e); while (tok_is(e->t, "|")) { e->t = e->t->next; v |= ev_bxor(e); } return v; }
static int64_t ev_land(Ev *e) { int64_t v = ev_bor(e); while (tok_is(e->t, "&&")) { e->t = e->t->next; int64_t r = ev_bor(e); v = v && r; } return v; }
static int64_t ev_lor(Ev *e) { int64_t v = ev_land(e); while (tok_is(e->t, "||")) { e->t = e->t->next; int64_t r = ev_land(e); v = v || r; } return v; }
static int64_t ev_cond(Ev *e) {
    int64_t c = ev_lor(e);
    if (!tok_is(e->t, "?")) return c;
    e->t = e->t->next;
    int64_t a = ev_cond(e);
    if (!tok_is(e->t, ":")) error_at(e->t->file, e->t->line, "expected ':' in #if");
    e->t = e->t->next;
    int64_t b = ev_cond(e);
    return c ? a : b;
}

static int64_t eval_if(Token **rest, Token *tok) {
    Token head = {0}, *cur = &head;
    Token *line_start = tok;
    while (!tok->at_bol) {
        if (tok_is(tok, "defined")) {
            Token *t = tok->next;
            int paren = tok_is(t, "(");
            if (paren) t = t->next;
            if (t->kind != TK_IDENT) error_at(t->file, t->line, "operator 'defined' needs a name");
            int yes = find_macro(t) != 0;
            t = t->next;
            if (paren) { if (!tok_is(t, ")")) error_at(t->file, t->line, "expected ')'"); t = t->next; }
            Token *n = copy_token(tok);
            n->kind = TK_NUM; n->val = yes; n->ty = ty_int;
            cur = cur->next = n;
            tok = t;
            continue;
        }
        cur = cur->next = copy_token(tok);
        tok = tok->next;
    }
    cur->next = new_eof(tok);
    *rest = tok;
    if (head.next->kind == TK_EOF) error_at(line_start->file, line_start->line, "#if with no expression");
    Token *exp = expand_tokens(head.next);
    for (Token *t = exp; t->kind != TK_EOF; t = t->next)
        if (t->kind == TK_IDENT) { t->kind = TK_NUM; t->val = 0; t->ty = ty_int; }
    Ev e = { exp };
    int64_t v = ev_cond(&e);
    if (e.t->kind != TK_EOF) error_at(e.t->file, e.t->line, "extra tokens in #if");
    return v;
}

/* ---- include ---- */

static const char *dir_of(const char *file) {
    const char *slash = strrchr(file, '/');
    if (!slash) return "";
    return xstrndup(file, (size_t)(slash - file) + 1);
}

static const RtFile *find_rt(const char *name) {
    for (const RtFile *f = rt_files; f->name; f++) if (!strcmp(f->name, name)) return f;
    return 0;
}

static Token *include_file(Token *rest, const char *path, char *text, Token *near) {
    if (++include_depth > 64) error_at(near->file, near->line, "includes nested too deeply");
    Token *t = tokenize(path, text);
    include_depth--;
    return append(t, rest);
}

static Token *do_include(Token *tok, Token *near) {     /* tok = first token after "include" */
    int angle = 0;
    char *name;
    Token *rest;
    if (tok->kind == TK_STR) {
        name = tok->sval;
        rest = skip_line(tok->next);
    } else if (tok_is(tok, "<")) {
        angle = 1;
        Token *t = tok->next;
        char buf[256];
        int n = 0;
        for (; !tok_is(t, ">"); t = t->next) {
            if (t->at_bol || t->kind == TK_EOF) error_at(tok->file, tok->line, "expected '>'");
            for (int i = 0; i < t->len && n < 255; i++) buf[n++] = t->str[i];
        }
        name = xstrndup(buf, (size_t)n);
        rest = skip_line(t->next);
    } else {
        error_at(tok->file, tok->line, "expected a file name after #include");
    }

    for (int i = 0; i < n_once; i++) if (!strcmp(once_files[i], name)) return rest;

    if (!angle) {
        char *path = name[0] == '/' ? name : xformat("%s%s", dir_of(near->file), name);   /* absolute paths are used as given */
        size_t len;
        char *text = os_read_file(path, &len);
        if (text) return include_file(rest, path, text, near);
    }
    const RtFile *rt = find_rt(name);
    if (rt) return include_file(rest, rt->name, xstrndup(rt->text, strlen(rt->text)), near);
    for (int i = 0; i < n_include_paths; i++) {
        char *path = xformat("%s/%s", include_paths[i], name);
        size_t len;
        char *text = os_read_file(path, &len);
        if (text) return include_file(rest, path, text, near);
    }
    error_at(near->file, near->line, "cannot find include file '%s'", name);
}

/* ---- main loop ---- */

static Token *skip_cond(Token *tok) {                   /* tok after the directive; stops at its #elif/#else/#endif */
    while (tok->kind != TK_EOF) {
        if (tok->at_bol && tok_is(tok, "#")) {
            Token *d = tok->next;
            if (tok_is(d, "if") || tok_is(d, "ifdef") || tok_is(d, "ifndef")) {
                int depth = 1;
                tok = skip_line(tok->next);
                while (depth && tok->kind != TK_EOF) {
                    if (tok->at_bol && tok_is(tok, "#")) {
                        Token *d2 = tok->next;
                        if (tok_is(d2, "if") || tok_is(d2, "ifdef") || tok_is(d2, "ifndef")) depth++;
                        else if (tok_is(d2, "endif")) depth--;
                    }
                    if (depth) tok = tok->next;
                }
                if (tok->kind == TK_EOF) return tok;
                tok = skip_line(tok->next);
                continue;
            }
            if (tok_is(d, "elif") || tok_is(d, "else") || tok_is(d, "endif")) return tok;
        }
        tok = tok->next;
    }
    return tok;
}

Token *preprocess(Token *tok) {
    Token head = {0}, *cur = &head;
    CondIncl *base_cond = cond_stack;
    while (tok->kind != TK_EOF) {
        if (expand_macro(&tok, tok)) continue;
        if (!(tok->at_bol && tok_is(tok, "#"))) { cur = cur->next = tok; tok = tok->next; continue; }

        Token *hash = tok;
        tok = tok->next;
        if (tok->at_bol) continue;                                  /* null directive */
        if (tok_is(tok, "include")) { tok = do_include(tok->next, hash); continue; }
        if (tok_is(tok, "define")) { tok = read_define(tok->next); continue; }
        if (tok_is(tok, "undef")) {
            tok = tok->next;
            if (tok->kind != TK_IDENT) error_at(tok->file, tok->line, "macro name expected");
            undef_macro(tok->str, tok->len);
            tok = skip_line(tok->next);
            continue;
        }
        if (tok_is(tok, "if") || tok_is(tok, "ifdef") || tok_is(tok, "ifndef")) {
            int val;
            if (tok_is(tok, "if")) val = eval_if(&tok, tok->next) != 0;
            else {
                int neg = tok_is(tok, "ifndef");
                tok = tok->next;
                if (tok->kind != TK_IDENT) error_at(tok->file, tok->line, "macro name expected");
                val = (find_macro(tok) != 0) != neg;
                tok = skip_line(tok->next);
            }
            CondIncl *c = xalloc(sizeof(CondIncl));
            c->next = cond_stack; c->state = 1; c->included = val;
            cond_stack = c;
            if (!val) tok = skip_cond(tok);
            continue;
        }
        if (tok_is(tok, "elif")) {
            if (!cond_stack || cond_stack == base_cond || cond_stack->state == 3) error_at(tok->file, tok->line, "#elif without #if");
            cond_stack->state = 2;
            int val = 0;
            if (!cond_stack->included) {
                val = eval_if(&tok, tok->next) != 0;
            } else tok = skip_line(tok->next);
            if (!cond_stack->included && val) cond_stack->included = 1;
            else tok = skip_cond(tok);
            continue;
        }
        if (tok_is(tok, "else")) {
            if (!cond_stack || cond_stack == base_cond || cond_stack->state == 3) error_at(tok->file, tok->line, "#else without #if");
            cond_stack->state = 3;
            tok = skip_line(tok->next);
            if (cond_stack->included) tok = skip_cond(tok);
            else cond_stack->included = 1;
            continue;
        }
        if (tok_is(tok, "endif")) {
            if (!cond_stack || cond_stack == base_cond) error_at(tok->file, tok->line, "#endif without #if");
            cond_stack = cond_stack->next;
            tok = skip_line(tok->next);
            continue;
        }
        if (tok_is(tok, "error")) {
            char buf[200]; int n = 0;
            for (Token *t = tok->next; !t->at_bol && n < 190; t = t->next) { for (int i = 0; i < t->len && n < 190; i++) buf[n++] = t->str[i]; buf[n++] = ' '; }
            buf[n] = 0;
            error_at(tok->file, tok->line, "#error %s", buf);
        }
        if (tok_is(tok, "pragma")) {
            Token *t = tok->next;
            if (tok_is(t, "once")) { if (n_once < 256) once_files[n_once++] = tok->file; }
            tok = skip_line(tok->next);
            continue;
        }
        if (tok_is(tok, "line") || tok_is(tok, "warning")) { tok = skip_line(tok->next); continue; }
        error_at(tok->file, tok->line, "unknown preprocessor directive");
    }
    if (cond_stack != base_cond) error_at(tok->file, tok->line, "unterminated #if");
    cur->next = tok;
    return head.next;
}
