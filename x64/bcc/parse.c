/* Parser and type checker: tokens -> typed AST. Declarations follow C99; see README for the subset. */
#include "bcc.h"

/* ---- types ---- */

static Type t_void = { .kind = TY_VOID, .size = 1, .align = 1 };
static Type t_bool = { .kind = TY_BOOL, .size = 1, .align = 1, .is_unsigned = 1 };
static Type t_char = { .kind = TY_CHAR, .size = 1, .align = 1 };
static Type t_uchar = { .kind = TY_CHAR, .size = 1, .align = 1, .is_unsigned = 1 };
static Type t_short = { .kind = TY_SHORT, .size = 2, .align = 2 };
static Type t_ushort = { .kind = TY_SHORT, .size = 2, .align = 2, .is_unsigned = 1 };
static Type t_int = { .kind = TY_INT, .size = 4, .align = 4 };
static Type t_uint = { .kind = TY_INT, .size = 4, .align = 4, .is_unsigned = 1 };
static Type t_long = { .kind = TY_LONG, .size = 8, .align = 8 };
static Type t_ulong = { .kind = TY_LONG, .size = 8, .align = 8, .is_unsigned = 1 };
Type *ty_void = &t_void, *ty_bool = &t_bool, *ty_char = &t_char, *ty_uchar = &t_uchar,
     *ty_short = &t_short, *ty_ushort = &t_ushort, *ty_int = &t_int, *ty_uint = &t_uint,
     *ty_long = &t_long, *ty_ulong = &t_ulong;

static Type *new_type(TypeKind kind, int size, int align) {
    Type *t = xalloc(sizeof(Type));
    t->kind = kind; t->size = size; t->align = align;
    return t;
}
int is_integer(Type *t) {
    return t->kind == TY_BOOL || t->kind == TY_CHAR || t->kind == TY_SHORT || t->kind == TY_INT ||
           t->kind == TY_LONG || t->kind == TY_ENUM;
}
int is_pointerish(Type *t) { return t->kind == TY_PTR || t->kind == TY_ARRAY; }
static int is_scalar(Type *t) { return is_integer(t) || t->kind == TY_PTR; }

Type *pointer_to(Type *base) {
    Type *t = new_type(TY_PTR, 8, 8);
    t->base = base;
    t->is_unsigned = 1;
    return t;
}
Type *array_of(Type *base, int len) {
    Type *t = new_type(TY_ARRAY, base->size * (len < 0 ? 0 : len), base->align);
    t->base = base;
    t->array_len = len;
    t->is_unsigned = 1;
    return t;
}
Type *func_type(Type *ret) {
    Type *t = new_type(TY_FUNC, 1, 1);
    t->base = ret;
    return t;
}
static Type *copy_type(Type *t) { Type *c = xalloc(sizeof(Type)); *c = *t; return c; }
static int align_to(int n, int align) { return (n + align - 1) / align * align; }

/* ---- scopes ---- */

typedef struct VarScope VarScope;
struct VarScope { VarScope *next; const char *name; Obj *var; Type *type_def; int is_enum; int enum_val; };
typedef struct TagScope TagScope;
struct TagScope { TagScope *next; const char *name; Type *ty; };
typedef struct Scope Scope;
struct Scope { Scope *next; VarScope *vars; TagScope *tags; };

static Scope *scope;
static Obj *globals_head, *globals_tail;
static Obj *current_fn;
static int cur_offset;
static Token *tk;                         /* parser cursor */
static Node *fn_gotos, *fn_labels;
static int brk_label, cont_label;
static Node *current_switch;
static Token *decl_name;                  /* set by declarator() */

static void enter_scope(void) { Scope *s = xalloc(sizeof(Scope)); s->next = scope; scope = s; }
static void leave_scope(void) { scope = scope->next; }

static int tok_name_eq(Token *t, const char *name) { return (int)strlen(name) == t->len && !memcmp(t->str, name, (size_t)t->len); }

static VarScope *push_var(const char *name) {
    VarScope *v = xalloc(sizeof(VarScope));
    v->name = name;
    v->next = scope->vars;
    scope->vars = v;
    return v;
}
static VarScope *find_var(Token *t) {
    for (Scope *s = scope; s; s = s->next)
        for (VarScope *v = s->vars; v; v = v->next)
            if (tok_name_eq(t, v->name)) return v;
    return 0;
}
static Type *find_tag(Token *t, int current_only) {
    for (Scope *s = scope; s; s = s->next) {
        for (TagScope *g = s->tags; g; g = g->next) if (tok_name_eq(t, g->name)) return g->ty;
        if (current_only) break;
    }
    return 0;
}
static void push_tag(Token *t, Type *ty) {
    TagScope *g = xalloc(sizeof(TagScope));
    g->name = xstrndup(t->str, (size_t)t->len);
    g->ty = ty;
    g->next = scope->tags;
    scope->tags = g;
}

/* ---- token helpers ---- */

static int equal(const char *s) { return tok_is(tk, s); }
static int consume(const char *s) { if (equal(s)) { tk = tk->next; return 1; } return 0; }
static void err(const char *fmt, const char *arg) { error_at(tk->file, tk->line, fmt, arg); }
static void skip(const char *s) { if (!consume(s)) err("expected '%s'", s); }
static void next_declarator(void) { if (!equal(",")) err("expected ';'%s", ""); tk = tk->next; }
static char *tok_name(Token *t) { return xstrndup(t->str, (size_t)t->len); }
static Token *expect_ident(void) { if (tk->kind != TK_IDENT) err("expected an identifier%s", ""); Token *t = tk; tk = tk->next; return t; }

/* ---- objects ---- */

static Obj *new_obj(const char *name, Type *ty) {
    Obj *o = xalloc(sizeof(Obj));
    o->name = name; o->ty = ty; o->code_off = -1;
    return o;
}
static Obj *new_global(const char *name, Type *ty) {
    Obj *o = new_obj(name, ty);
    if (globals_tail) globals_tail->next = o; else globals_head = o;
    globals_tail = o;
    return o;
}
static Obj *new_lvar(const char *name, Type *ty) {
    Obj *o = new_obj(name, ty);
    o->is_local = 1;
    cur_offset = align_to(cur_offset + (ty->size ? ty->size : 1), ty->align);
    o->offset = -cur_offset;
    VarScope *v = push_var(name);
    v->var = o;
    return o;
}

static int anon_count;
static Obj *new_string_obj(const char *bytes, int len) {
    Obj *o = new_global(xformat(".str.%d", anon_count++), array_of(ty_char, len));
    o->sec = 1;
    o->doff = data_alloc((size_t)len, 1);
    memcpy(data_ptr(o->doff), bytes, (size_t)len);
    o->is_definition = 1;
    return o;
}

/* ---- node constructors ---- */

static Node *new_node(NodeKind kind) {
    Node *n = xalloc(sizeof(Node));
    n->kind = kind;
    n->line = tk ? tk->line : 0;
    return n;
}
static Node *new_num(int64_t v, Type *ty) { Node *n = new_node(ND_NUM); n->val = v; n->ty = ty; return n; }
static Node *new_long(int64_t v) { return new_num(v, ty_long); }
static Node *new_var_node(Obj *o) { Node *n = new_node(ND_VAR); n->var = o; n->ty = o->ty; return n; }

static Node *new_cast(Node *e, Type *ty) {
    if (e->ty == ty) return e;
    Node *n = new_node(ND_CAST);
    n->lhs = e; n->ty = ty;
    return n;
}

static Type *common_type(Type *a, Type *b) {
    if (a->size < 4) a = ty_int;
    if (b->size < 4) b = ty_int;
    if (a->size != b->size) a = a->size < b->size ? b : a;
    else if (b->is_unsigned) a = b;
    if (a->kind == TY_ENUM) a = ty_int;
    return a;
}
static void usual_conv(Node **l, Node **r) {
    Type *t = common_type((*l)->ty, (*r)->ty);
    *l = new_cast(*l, t);
    *r = new_cast(*r, t);
}

static void need_scalar_or_ptr(Node *n) {
    if (!is_scalar(n->ty) && !is_pointerish(n->ty) && n->ty->kind != TY_FUNC) error_at(tk->file, n->line, "scalar value expected%s", "");
}

static Node *new_binary(NodeKind kind, Node *l, Node *r) {
    Node *n = new_node(kind);
    switch (kind) {
        case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_MOD: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
            if (!is_integer(l->ty) || !is_integer(r->ty)) error_at(tk->file, n->line, "integer operands expected%s", "");
            usual_conv(&l, &r);
            n->ty = l->ty;
            break;
        case ND_SHL: case ND_SHR:
            if (!is_integer(l->ty) || !is_integer(r->ty)) error_at(tk->file, n->line, "integer operands expected%s", "");
            l = new_cast(l, common_type(l->ty, ty_int));
            r = new_cast(r, ty_long);
            n->ty = l->ty;
            break;
        case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
            if (is_pointerish(l->ty) || is_pointerish(r->ty) || l->ty->kind == TY_FUNC || r->ty->kind == TY_FUNC) {
                if (!is_pointerish(l->ty) && l->ty->kind != TY_FUNC) l = new_cast(l, ty_long);
                if (!is_pointerish(r->ty) && r->ty->kind != TY_FUNC) r = new_cast(r, ty_long);
            } else usual_conv(&l, &r);
            n->ty = ty_int;
            break;
        case ND_LOGAND: case ND_LOGOR:
            need_scalar_or_ptr(l); need_scalar_or_ptr(r);
            n->ty = ty_int;
            break;
        default: break;
    }
    n->lhs = l; n->rhs = r;
    return n;
}

static Node *new_add(Node *l, Node *r) {
    if (is_integer(l->ty) && is_integer(r->ty)) return new_binary(ND_ADD, l, r);
    if (is_pointerish(l->ty) && is_pointerish(r->ty)) error_at(tk->file, l->line, "cannot add two pointers%s", "");
    if (!is_pointerish(l->ty) && is_pointerish(r->ty)) { Node *t = l; l = r; r = t; }
    if (!is_pointerish(l->ty) || !is_integer(r->ty)) error_at(tk->file, l->line, "invalid operands to '+'%s", "");
    if (l->ty->base->kind == TY_VOID || l->ty->base->kind == TY_FUNC) error_at(tk->file, l->line, "arithmetic on a pointer to void or function%s", "");
    r = new_binary(ND_MUL, new_cast(r, ty_long), new_long(l->ty->base->size));
    Node *n = new_node(ND_ADD);
    n->lhs = l; n->rhs = r;
    n->ty = l->ty->kind == TY_ARRAY ? pointer_to(l->ty->base) : l->ty;
    return n;
}

static Node *new_sub(Node *l, Node *r) {
    if (is_integer(l->ty) && is_integer(r->ty)) return new_binary(ND_SUB, l, r);
    if (is_pointerish(l->ty) && is_integer(r->ty)) {
        if (l->ty->base->kind == TY_VOID) error_at(tk->file, l->line, "arithmetic on a pointer to void%s", "");
        r = new_binary(ND_MUL, new_cast(r, ty_long), new_long(l->ty->base->size));
        Node *n = new_node(ND_SUB);
        n->lhs = l; n->rhs = r;
        n->ty = l->ty->kind == TY_ARRAY ? pointer_to(l->ty->base) : l->ty;
        return n;
    }
    if (is_pointerish(l->ty) && is_pointerish(r->ty)) {
        Node *n = new_node(ND_SUB);
        n->lhs = new_cast(l, ty_long); n->rhs = new_cast(r, ty_long);
        n->ty = ty_long;
        int sz = l->ty->base->size ? l->ty->base->size : 1;
        return new_binary(ND_DIV, n, new_long(sz));
    }
    error_at(tk->file, l->line, "invalid operands to '-'%s", "");
}

static Node *new_unary(NodeKind kind, Node *e) { Node *n = new_node(kind); n->lhs = e; return n; }

static int is_lvalue(Node *n) {
    return n->kind == ND_VAR || n->kind == ND_DEREF || n->kind == ND_MEMBER;
}

static Node *new_addr(Node *e) {
    if (!is_lvalue(e)) error_at(tk->file, e->line, "cannot take the address of this expression%s", "");
    Node *n = new_unary(ND_ADDR, e);
    n->ty = pointer_to(e->ty);
    return n;
}
static Node *new_deref(Node *e) {
    if (!is_pointerish(e->ty) && e->ty->kind != TY_FUNC) error_at(tk->file, e->line, "dereferencing a non-pointer%s", "");
    if (e->ty->kind == TY_FUNC) return e;
    if (e->ty->base->kind == TY_VOID) error_at(tk->file, e->line, "dereferencing a pointer to void%s", "");
    Node *n = new_unary(ND_DEREF, e);
    n->ty = e->ty->base;
    return n;
}

static Node *new_assign(Node *l, Node *r) {
    if (!is_lvalue(l)) error_at(tk->file, l->line, "left side of assignment is not an lvalue%s", "");
    if (l->ty->kind == TY_ARRAY || l->ty->kind == TY_FUNC) error_at(tk->file, l->line, "cannot assign to an array or function%s", "");
    Node *n = new_node(ND_ASSIGN);
    if (l->ty->kind == TY_STRUCT || l->ty->kind == TY_UNION) {
        if (r->ty != l->ty && !(r->ty->members && r->ty->members == l->ty->members)) error_at(tk->file, l->line, "incompatible struct assignment%s", "");
    } else {
        need_scalar_or_ptr(r);
        r = new_cast(r, l->ty);
    }
    n->lhs = l; n->rhs = r; n->ty = l->ty;
    return n;
}

static Node *new_comma(Node *a, Node *b) { Node *n = new_node(ND_COMMA); n->lhs = a; n->rhs = b; n->ty = b->ty; return n; }

static Node *mk_op(NodeKind op, Node *a, Node *b) {
    if (op == ND_ADD) return new_add(a, b);
    if (op == ND_SUB) return new_sub(a, b);
    return new_binary(op, a, b);
}

/* a op= b without evaluating a twice */
static Node *compound_assign(NodeKind op, Node *l, Node *r) {
    if (l->kind == ND_VAR) return new_assign(l, mk_op(op, l, r));
    Obj *tmp = new_lvar("", pointer_to(l->ty));
    Node *e1 = new_assign(new_var_node(tmp), new_addr(l));
    Node *e2 = new_assign(new_deref(new_var_node(tmp)), mk_op(op, new_deref(new_var_node(tmp)), r));
    return new_comma(e1, e2);
}

static Node *inc_dec(Node *e, int addend, int post) {
    Node *n = compound_assign(ND_ADD, e, new_num(addend, ty_int));
    if (!post) return n;
    return new_cast(mk_op(ND_ADD, n, new_num(-addend, ty_int)), e->ty);
}

/* ---- constant evaluation ---- */

static int64_t truncate_to(int64_t v, Type *ty) {
    switch (ty->size) {
        case 1: return ty->is_unsigned ? (uint8_t)v : (int8_t)v;
        case 2: return ty->is_unsigned ? (uint16_t)v : (int16_t)v;
        case 4: return ty->is_unsigned ? (int64_t)(uint32_t)v : (int64_t)(int32_t)v;
        default: return v;
    }
}

static int64_t eval2(Node *n, Obj **label);

static int64_t eval_addr(Node *n, Obj **label) {
    switch (n->kind) {
        case ND_VAR:
            if (!label || n->var->is_local) error_at(tk->file, n->line, "not a constant expression%s", "");
            *label = n->var;
            return 0;
        case ND_DEREF: return eval2(n->lhs, label);
        case ND_MEMBER: return eval_addr(n->lhs, label) + n->member->offset;
        default: error_at(tk->file, n->line, "not a constant expression%s", "");
    }
}

static int64_t eval2(Node *n, Obj **label) {
    switch (n->kind) {
        case ND_NUM: return n->val;
        case ND_ADD: return eval2(n->lhs, label) + eval2(n->rhs, 0);
        case ND_SUB: return eval2(n->lhs, label) - eval2(n->rhs, 0);
        case ND_MUL: return eval2(n->lhs, 0) * eval2(n->rhs, 0);
        case ND_DIV: { int64_t r = eval2(n->rhs, 0); if (!r) error_at(tk->file, n->line, "division by zero in constant%s", ""); return n->ty->is_unsigned ? (int64_t)((uint64_t)eval2(n->lhs, 0) / (uint64_t)r) : eval2(n->lhs, 0) / r; }
        case ND_MOD: { int64_t r = eval2(n->rhs, 0); if (!r) error_at(tk->file, n->line, "division by zero in constant%s", ""); return n->ty->is_unsigned ? (int64_t)((uint64_t)eval2(n->lhs, 0) % (uint64_t)r) : eval2(n->lhs, 0) % r; }
        case ND_BITAND: return eval2(n->lhs, 0) & eval2(n->rhs, 0);
        case ND_BITOR: return eval2(n->lhs, 0) | eval2(n->rhs, 0);
        case ND_BITXOR: return eval2(n->lhs, 0) ^ eval2(n->rhs, 0);
        case ND_SHL: return truncate_to(eval2(n->lhs, 0) << eval2(n->rhs, 0), n->ty);
        case ND_SHR: return n->lhs->ty->is_unsigned ? (int64_t)((uint64_t)eval2(n->lhs, 0) >> eval2(n->rhs, 0)) : eval2(n->lhs, 0) >> eval2(n->rhs, 0);
        case ND_EQ: return eval2(n->lhs, 0) == eval2(n->rhs, 0);
        case ND_NE: return eval2(n->lhs, 0) != eval2(n->rhs, 0);
        case ND_LT: return n->lhs->ty->is_unsigned ? (uint64_t)eval2(n->lhs, 0) < (uint64_t)eval2(n->rhs, 0) : eval2(n->lhs, 0) < eval2(n->rhs, 0);
        case ND_LE: return n->lhs->ty->is_unsigned ? (uint64_t)eval2(n->lhs, 0) <= (uint64_t)eval2(n->rhs, 0) : eval2(n->lhs, 0) <= eval2(n->rhs, 0);
        case ND_LOGAND: return eval2(n->lhs, 0) && eval2(n->rhs, 0);
        case ND_LOGOR: return eval2(n->lhs, 0) || eval2(n->rhs, 0);
        case ND_NOT: return !eval2(n->lhs, 0);
        case ND_BITNOT: return truncate_to(~eval2(n->lhs, 0), n->ty);
        case ND_NEG: return truncate_to(-eval2(n->lhs, 0), n->ty);
        case ND_COND: return eval2(n->cond, 0) ? eval2(n->then, label) : eval2(n->els, label);
        case ND_COMMA: return eval2(n->rhs, label);
        case ND_CAST: {
            int64_t v = eval2(n->lhs, label);
            if (is_integer(n->ty)) {
                if (n->ty->kind == TY_BOOL) return v != 0;
                return truncate_to(v, n->ty);
            }
            return v;
        }
        case ND_ADDR: return eval_addr(n->lhs, label);
        case ND_DEREF:
            if (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC) return eval2(n->lhs, label);   /* an array row decays to its address */
            error_at(tk->file, n->line, "not a constant expression%s", "");
        case ND_MEMBER:
            if (n->ty->kind != TY_ARRAY) error_at(tk->file, n->line, "not a constant expression%s", "");
            return eval_addr(n, label);
        case ND_VAR:
            if (label && (n->ty->kind == TY_ARRAY || n->ty->kind == TY_FUNC) && !n->var->is_local) { *label = n->var; return 0; }
            error_at(tk->file, n->line, "not a constant expression%s", "");
        default: error_at(tk->file, n->line, "not a constant expression%s", "");
    }
}
static int64_t eval(Node *n) { return eval2(n, 0); }

/* ---- forward declarations ---- */

static Node *expr(void);
static Node *assign(void);
static Node *conditional(void);
static Node *cast_expr(void);
static Node *unary(void);
static Node *stmt(void);
static Node *compound_stmt(void);
static Type *declspec(int *attr_storage);
static Type *declarator(Type *ty);
static Type *abstract_type(void);
static int is_typename(Token *t);
static Type *struct_union_decl(int is_struct);
static Type *enum_decl(void);

#define ST_TYPEDEF 1
#define ST_STATIC  2
#define ST_EXTERN  4

/* ---- declarations: type specifiers and declarators ---- */

static const char *kw_types[] = {
    "void", "_Bool", "char", "short", "int", "long", "float", "double", "signed", "unsigned",
    "struct", "union", "enum", "typedef", "static", "extern", "inline", "const", "volatile",
    "register", "restrict", "auto", "_Noreturn", "__attribute__", "__inline", "__inline__",
    "__restrict", "__restrict__", "__const", "__volatile__", 0
};

static int is_typename(Token *t) {
    if (t->kind != TK_IDENT) return 0;
    for (int i = 0; kw_types[i]; i++) if (tok_name_eq(t, kw_types[i])) return 1;
    VarScope *v = find_var(t);
    return v && v->type_def;
}

static void skip_attribute(void) {
    skip("(");
    int depth = 1;
    while (depth) {
        if (tk->kind == TK_EOF) err("unterminated __attribute__%s", "");
        if (equal("(")) depth++;
        if (equal(")")) depth--;
        tk = tk->next;
    }
}

enum { C_VOID = 1, C_BOOL = 4, C_CHAR = 16, C_SHORT = 64, C_INT = 256, C_LONG = 1024, C_SIGNED = 1 << 14, C_UNSIGNED = 1 << 15, C_OTHER = 1 << 16 };

static Type *declspec(int *storage) {
    int counter = 0;
    Type *ty = ty_int;
    if (storage) *storage = 0;
    while (is_typename(tk)) {
        if (equal("typedef") || equal("static") || equal("extern")) {
            if (!storage) err("storage class not allowed here%s", "");
            *storage |= equal("typedef") ? ST_TYPEDEF : equal("static") ? ST_STATIC : ST_EXTERN;
            tk = tk->next;
            continue;
        }
        if (equal("inline") || equal("const") || equal("volatile") || equal("register") || equal("restrict") ||
            equal("auto") || equal("_Noreturn") || equal("__inline") || equal("__inline__") || equal("__restrict") ||
            equal("__restrict__") || equal("__const") || equal("__volatile__")) { tk = tk->next; continue; }
        if (equal("__attribute__")) { tk = tk->next; skip_attribute(); continue; }

        if (equal("float") || equal("double")) err("floating point is not supported yet%s", "");

        if (equal("struct") || equal("union") || equal("enum") || (find_var(tk) && find_var(tk)->type_def)) {
            if (counter) break;
            if (equal("struct")) { tk = tk->next; ty = struct_union_decl(1); }
            else if (equal("union")) { tk = tk->next; ty = struct_union_decl(0); }
            else if (equal("enum")) { tk = tk->next; ty = enum_decl(); }
            else { ty = find_var(tk)->type_def; tk = tk->next; }
            counter += C_OTHER;
            continue;
        }

        if (equal("void")) counter += C_VOID;
        else if (equal("_Bool")) counter += C_BOOL;
        else if (equal("char")) counter += C_CHAR;
        else if (equal("short")) counter += C_SHORT;
        else if (equal("int")) counter += C_INT;
        else if (equal("long")) counter += C_LONG;
        else if (equal("signed")) counter |= C_SIGNED;
        else if (equal("unsigned")) counter |= C_UNSIGNED;
        tk = tk->next;

        switch (counter) {
            case C_VOID: ty = ty_void; break;
            case C_BOOL: ty = ty_bool; break;
            case C_CHAR: case C_SIGNED + C_CHAR: ty = ty_char; break;
            case C_UNSIGNED + C_CHAR: ty = ty_uchar; break;
            case C_SHORT: case C_SHORT + C_INT: case C_SIGNED + C_SHORT: case C_SIGNED + C_SHORT + C_INT: ty = ty_short; break;
            case C_UNSIGNED + C_SHORT: case C_UNSIGNED + C_SHORT + C_INT: ty = ty_ushort; break;
            case C_INT: case C_SIGNED: case C_SIGNED + C_INT: ty = ty_int; break;
            case C_UNSIGNED: case C_UNSIGNED + C_INT: ty = ty_uint; break;
            case C_LONG: case C_LONG + C_INT: case C_LONG + C_LONG: case C_LONG + C_LONG + C_INT:
            case C_SIGNED + C_LONG: case C_SIGNED + C_LONG + C_INT: case C_SIGNED + C_LONG + C_LONG:
            case C_SIGNED + C_LONG + C_LONG + C_INT: ty = ty_long; break;
            case C_UNSIGNED + C_LONG: case C_UNSIGNED + C_LONG + C_INT: case C_UNSIGNED + C_LONG + C_LONG:
            case C_UNSIGNED + C_LONG + C_LONG + C_INT: ty = ty_ulong; break;
            default: err("invalid type%s", "");
        }
    }
    return ty;
}

static Type *func_params(Type *ret) {
    Type head = {0}, *cur = &head;
    int variadic = 0;
    if (equal("void") && tk->next && tok_is(tk->next, ")")) { tk = tk->next; }
    else if (!equal(")")) {
        for (;;) {
            if (cur != &head) skip(",");
            if (consume("...")) { variadic = 1; break; }
            Type *base = declspec(0);
            Type *t = declarator(base);
            Token *name = decl_name;
            if (t->kind == TY_ARRAY) { Type *p = pointer_to(t->base); t = p; }
            else if (t->kind == TY_FUNC) t = pointer_to(t);
            if (t->kind == TY_STRUCT || t->kind == TY_UNION) err("passing structs by value is not supported yet%s", "");
            if (t->kind == TY_VOID) err("parameter cannot be void%s", "");
            t = copy_type(t);
            t->name = name;
            cur = cur->next = t;
            if (equal(")")) break;
        }
    } else {
        Type *f = func_type(ret);
        f->no_proto = 1;
        tk = tk->next;
        return f;
    }
    skip(")");
    Type *f = func_type(ret);
    f->params = head.next;
    f->is_variadic = variadic;
    return f;
}

static Type *type_suffix(Type *ty) {
    if (consume("(")) return func_params(ty);
    if (consume("[")) {
        int len = -1;
        if (!equal("]")) { Node *e = conditional(); len = (int)eval(e); if (len < 0) err("negative array size%s", ""); }
        skip("]");
        ty = type_suffix(ty);
        if (ty->kind == TY_FUNC) err("array of functions%s", "");
        if (ty->size == 0 && ty->kind != TY_ARRAY && ty->kind != TY_VOID && ty->is_incomplete) err("array of incomplete type%s", "");
        return array_of(ty, len);
    }
    return ty;
}

static Type *declarator(Type *ty) {
    while (consume("*")) {
        ty = pointer_to(ty);
        while (equal("const") || equal("volatile") || equal("restrict") || equal("__restrict") || equal("__restrict__")) tk = tk->next;
    }
    if (equal("(") && !is_typename(tk->next) && !tok_is(tk->next, ")")) {
        Token *start = tk->next;
        tk = start;
        Type dummy = {0};
        declarator(&dummy);
        skip(")");
        ty = type_suffix(ty);
        Token *end = tk;
        tk = start;
        ty = declarator(ty);
        tk = end;
        return ty;
    }
    decl_name = 0;
    if (tk->kind == TK_IDENT && !is_typename(tk)) { decl_name = tk; tk = tk->next; }
    Token *saved_name = decl_name;
    ty = type_suffix(ty);
    decl_name = saved_name;
    while (equal("__attribute__") || equal("__asm__") || equal("asm")) { tk = tk->next; skip_attribute(); }
    return ty;
}

static Type *abstract_type(void) {
    Type *base = declspec(0);
    Type *t = declarator(base);
    if (decl_name) err("unexpected name in type%s", "");
    return t;
}

static Type *struct_union_decl(int is_struct) {
    while (equal("__attribute__")) { tk = tk->next; skip_attribute(); }
    Token *tag = 0;
    if (tk->kind == TK_IDENT && !equal("{")) { tag = tk; tk = tk->next; }
    if (tag && !equal("{")) {
        Type *ty = find_tag(tag, 0);
        if (ty) return ty;
        ty = new_type(is_struct ? TY_STRUCT : TY_UNION, 0, 1);
        ty->is_incomplete = 1;
        push_tag(tag, ty);
        return ty;
    }
    skip("{");
    Type *ty = tag ? find_tag(tag, 1) : 0;
    if (ty && !ty->is_incomplete) err("redefinition of struct/union%s", "");
    if (!ty) {
        ty = new_type(is_struct ? TY_STRUCT : TY_UNION, 0, 1);
        if (tag) push_tag(tag, ty);
    }
    ty->is_incomplete = 0;

    Member head = {0}, *cur = &head;
    int offset = 0, max_size = 0, align = 1;
    while (!equal("}")) {
        Type *base = declspec(0);
        int first = 1;
        while (!consume(";")) {
            if (!first) next_declarator();
            first = 0;
            Type *t = declarator(base);
            if (!decl_name) err("anonymous struct members are not supported yet%s", "");
            if (equal(":")) err("bit-fields are not supported yet%s", "");
            if (t->kind == TY_FUNC) err("member cannot be a function%s", "");
            if (t->is_incomplete || (t->kind == TY_VOID)) err("member has incomplete type%s", "");
            Member *m = xalloc(sizeof(Member));
            m->ty = t;
            m->name = tok_name(decl_name);
            if (is_struct) { offset = align_to(offset, t->align); m->offset = offset; offset += t->size; }
            else { m->offset = 0; if (t->size > max_size) max_size = t->size; }
            if (t->align > align) align = t->align;
            cur = cur->next = m;
        }
    }
    skip("}");
    while (equal("__attribute__")) { tk = tk->next; skip_attribute(); }
    ty->members = head.next;
    ty->align = align;
    ty->size = align_to(is_struct ? offset : max_size, align);
    return ty;
}

static Type *enum_decl(void) {
    Token *tag = 0;
    if (tk->kind == TK_IDENT && !equal("{")) { tag = tk; tk = tk->next; }
    if (tag && !equal("{")) {
        Type *ty = find_tag(tag, 0);
        if (!ty) err("unknown enum%s", "");
        return ty;
    }
    skip("{");
    Type *ty = new_type(TY_ENUM, 4, 4);
    int val = 0;
    while (!equal("}")) {
        Token *name = expect_ident();
        if (consume("=")) val = (int)eval(conditional());
        VarScope *v = push_var(tok_name(name));
        v->is_enum = 1;
        v->enum_val = val++;
        if (!consume(",")) break;
    }
    skip("}");
    if (tag) push_tag(tag, ty);
    return ty;
}

/* ---- initializers ---- */

typedef struct Init Init;
struct Init { Type *ty; Init **children; Node *expr; };

static Init *new_init(Type *ty) {
    Init *in = xalloc(sizeof(Init));
    in->ty = ty;
    if (ty->kind == TY_ARRAY) {
        int n = ty->array_len < 0 ? 0 : ty->array_len;
        in->children = xalloc(sizeof(Init *) * (size_t)(n ? n : 1));
        for (int i = 0; i < n; i++) in->children[i] = new_init(ty->base);
    } else if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
        int n = 0;
        for (Member *m = ty->members; m; m = m->next) n++;
        in->children = xalloc(sizeof(Init *) * (size_t)(n ? n : 1));
        int i = 0;
        for (Member *m = ty->members; m; m = m->next) in->children[i++] = new_init(m->ty);
    }
    return in;
}

static int count_array_elems(void) {
    Token *save = tk;
    int n = 0, depth = 0, any = 0;
    skip("{");
    for (;;) {
        if (tk->kind == TK_EOF) err("unterminated initializer%s", "");
        if (depth == 0 && equal("}")) break;
        if (equal("{") || equal("(") || equal("[")) depth++;
        if (equal("}") || equal(")") || equal("]")) depth--;
        if (depth == 0 && equal(",")) { n++; any = 0; }
        else any = 1;
        if (depth == 0 && equal("[")) err("designators in an array of unknown size are not supported%s", "");
        tk = tk->next;
    }
    if (any) n++;
    tk = save;
    return n;
}

static void initializer2(Init *in);

static void string_init(Init *in) {
    Token *s = tk;
    tk = tk->next;
    int len = in->ty->array_len;
    if (len < 0) { in->ty->array_len = s->slen; in->ty->size = s->slen; len = s->slen; in->children = xalloc(sizeof(Init *) * (size_t)len); for (int i = 0; i < len; i++) in->children[i] = new_init(in->ty->base); }
    for (int i = 0; i < len && i < s->slen; i++) in->children[i]->expr = new_num((signed char)s->sval[i], ty_char);
}

static void array_init(Init *in) {
    if (!equal("{")) err("expected '{' in array initializer%s", "");
    if (in->ty->array_len < 0) {
        int n = count_array_elems();
        in->ty->array_len = n; in->ty->size = in->ty->base->size * n;
        in->children = xalloc(sizeof(Init *) * (size_t)(n ? n : 1));
        for (int i = 0; i < n; i++) in->children[i] = new_init(in->ty->base);
    }
    skip("{");
    int i = 0;
    while (!equal("}")) {
        if (i > 0 || 0) { }
        if (consume("[")) {
            i = (int)eval(conditional());
            skip("]");
            skip("=");
        }
        if (i >= in->ty->array_len) err("too many initializers%s", "");
        initializer2(in->children[i++]);
        if (!consume(",")) break;
    }
    skip("}");
}

static void struct_init(Init *in) {
    if (!equal("{")) {
        Node *e = assign();
        if (e->ty->kind == in->ty->kind && e->ty->members == in->ty->members) { in->expr = e; return; }
        err("expected '{' in struct initializer%s", "");
    }
    skip("{");
    Member *m = in->ty->members;
    int i = 0;
    while (!equal("}")) {
        if (consume(".")) {
            Token *name = expect_ident();
            m = in->ty->members; i = 0;
            while (m && !tok_name_eq(name, m->name)) { m = m->next; i++; }
            if (!m) err("unknown struct member%s", "");
            skip("=");
        }
        if (!m) err("too many initializers%s", "");
        initializer2(in->children[i]);
        m = m->next; i++;
        if (in->ty->kind == TY_UNION) { m = 0; }
        if (!consume(",")) break;
    }
    skip("}");
}

static void initializer2(Init *in) {
    Type *ty = in->ty;
    if (ty->kind == TY_ARRAY) {
        if (tk->kind == TK_STR && ty->base->size == 1) { string_init(in); return; }
        array_init(in);
        return;
    }
    if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) { struct_init(in); return; }
    if (consume("{")) { initializer2(in); consume(","); skip("}"); return; }
    in->expr = assign();
}

static Init *initializer(Type **ty_p) {
    Init *in = new_init(*ty_p);
    initializer2(in);
    *ty_p = in->ty;
    return in;
}

/* locals: generate assignments */
static Node *init_assigns(Init *in, Node *target) {
    Type *ty = in->ty;
    if (ty->kind == TY_ARRAY) {
        Node *head = 0;
        for (int i = 0; i < ty->array_len; i++) {
            Node *elem = new_deref(new_add(target, new_num(i, ty_long)));
            Node *e = init_assigns(in->children[i], elem);
            if (e) head = head ? new_comma(head, e) : e;
        }
        return head;
    }
    if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
        if (in->expr) return new_assign(target, in->expr);
        Node *head = 0;
        int i = 0;
        for (Member *m = ty->members; m; m = m->next, i++) {
            Node *mem = new_unary(ND_MEMBER, target);
            mem->member = m; mem->ty = m->ty;
            Node *e = init_assigns(in->children[i], mem);
            if (e) head = head ? new_comma(head, e) : e;
        }
        return head;
    }
    if (!in->expr) return 0;
    return new_assign(target, in->expr);
}

/* globals: write bytes into the data section */
static void write_scalar(int off, int size, int64_t v) {
    uint8_t *p = data_ptr(off);
    for (int i = 0; i < size; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static void write_global(Init *in, int off) {
    Type *ty = in->ty;
    if (ty->kind == TY_ARRAY) {
        for (int i = 0; i < ty->array_len; i++) write_global(in->children[i], off + i * ty->base->size);
        return;
    }
    if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
        if (in->expr) err("initializing a struct from an expression is not supported for globals%s", "");
        int i = 0;
        for (Member *m = ty->members; m; m = m->next, i++) write_global(in->children[i], off + m->offset);
        return;
    }
    if (!in->expr) return;
    Node *e = new_cast(in->expr, ty);
    Obj *label = 0;
    int64_t v = eval2(e, &label);
    if (label) {
        if (ty->size != 8) err("address constant must initialise a pointer-sized object%s", "");
        data_fixup(off, label, v);
    } else write_scalar(off, ty->size, v);
}

/* ---- expressions ---- */

static Node *funcall(Node *fn);

static Node *new_member(Node *lhs, Token *name) {
    Type *ty = lhs->ty;
    if (ty->kind != TY_STRUCT && ty->kind != TY_UNION) err("member access on a non-struct%s", "");
    for (Member *m = ty->members; m; m = m->next) {
        if (tok_name_eq(name, m->name)) {
            Node *n = new_unary(ND_MEMBER, lhs);
            n->member = m; n->ty = m->ty;
            return n;
        }
    }
    error_at(name->file, name->line, "no member named '%s'", tok_name(name));
}

static Node *string_literal(void) {
    int total = 0;
    Token *t = tk;
    while (t->kind == TK_STR) { total += t->slen - 1; t = t->next; }
    char *buf = xalloc((size_t)total + 1);
    int n = 0;
    for (t = tk; t->kind == TK_STR; t = t->next) { memcpy(buf + n, t->sval, (size_t)t->slen - 1); n += t->slen - 1; }
    buf[n] = 0;
    tk = t;
    return new_var_node(new_string_obj(buf, total + 1));
}

static Node *primary(void) {
    Token *start = tk;
    if (equal("(")) {
        tk = tk->next;
        Node *e = expr();
        skip(")");
        return e;
    }
    if (equal("sizeof")) {
        tk = tk->next;
        if (equal("(") && is_typename(tk->next)) {
            tk = tk->next;
            Type *t = abstract_type();
            skip(")");
            if (t->is_incomplete && t->kind != TY_ARRAY) err("sizeof of an incomplete type%s", "");
            return new_num(t->size, ty_ulong);
        }
        Node *e = unary();
        return new_num(e->ty->size, ty_ulong);
    }
    if (tk->kind == TK_IDENT) {
        if (equal("__syscall") && tok_is(tk->next, "(")) {
            tk = tk->next->next;
            Node head = {0}, *cur = &head;
            int n = 0;
            while (!equal(")")) {
                if (n) skip(",");
                cur = cur->next = new_cast(assign(), ty_long);
                n++;
            }
            skip(")");
            if (n < 1 || n > 7) error_at(start->file, start->line, "__syscall takes a number and up to 6 arguments%s", "");
            Node *c = new_node(ND_SYSCALL);
            c->args = head.next; c->val = n; c->ty = ty_long;
            return c;
        }
        VarScope *v = find_var(tk);
        if (!v) error_at(tk->file, tk->line, "undeclared identifier '%s'", tok_name(tk));
        tk = tk->next;
        if (v->is_enum) return new_num(v->enum_val, ty_int);
        if (v->type_def) error_at(start->file, start->line, "'%s' is a type, not a value", v->name);
        return new_var_node(v->var);
    }
    if (tk->kind == TK_NUM) {
        if (tk->is_float) err("floating point is not supported yet%s", "");
        Node *n = new_num(tk->val, tk->ty);
        tk = tk->next;
        return n;
    }
    if (tk->kind == TK_STR) return string_literal();
    err("expected an expression%s", "");
    return 0;
}

static Node *postfix(void) {
    Node *n = primary();
    for (;;) {
        if (equal("(")) { n = funcall(n); continue; }
        if (consume("[")) {
            Node *idx = expr();
            skip("]");
            n = new_deref(new_add(n, idx));
            continue;
        }
        if (consume(".")) { n = new_member(n, expect_ident()); continue; }
        if (consume("->")) { n = new_member(new_deref(n), expect_ident()); continue; }
        if (consume("++")) { n = inc_dec(n, 1, 1); continue; }
        if (consume("--")) { n = inc_dec(n, -1, 1); continue; }
        return n;
    }
}

static Node *funcall(Node *fn) {
    skip("(");
    Type *ft = fn->ty;
    if (ft->kind == TY_PTR && ft->base->kind == TY_FUNC) ft = ft->base;
    if (ft->kind != TY_FUNC) err("calling something that is not a function%s", "");
    if (ft->base->kind == TY_STRUCT || ft->base->kind == TY_UNION) err("returning structs by value is not supported yet%s", "");
    Node head = {0}, *cur = &head;
    Type *param = ft->params;
    int nargs = 0;
    while (!equal(")")) {
        if (nargs) skip(",");
        Node *arg = assign();
        if (arg->ty->kind == TY_STRUCT || arg->ty->kind == TY_UNION) err("passing structs by value is not supported yet%s", "");
        if (param) { arg = new_cast(arg, param); param = param->next; }
        else if (!ft->is_variadic && !ft->no_proto) err("too many arguments to function%s", "");
        else if (is_integer(arg->ty) && arg->ty->size < 4) arg = new_cast(arg, ty_int);
        cur = cur->next = arg;
        nargs++;
    }
    skip(")");
    if (param) err("too few arguments to function%s", "");
    Node *n = new_node(ND_CALL);
    n->lhs = fn; n->args = head.next; n->ty = ft->base;
    n->val = nargs;
    return n;
}

static int nest_depth;
#define NEST_ENTER() do { if (++nest_depth > 300) err("expression or statement nested too deeply%s", ""); } while (0)
#define NEST_LEAVE() (nest_depth--)

static Node *unary_inner(void);
static Node *unary(void) { NEST_ENTER(); Node *n = unary_inner(); NEST_LEAVE(); return n; }

static Node *unary_inner(void) {
    if (consume("+")) {
        Node *e = cast_expr();
        if (!is_integer(e->ty)) err("integer operand expected%s", "");
        return new_cast(e, common_type(e->ty, ty_int));
    }
    if (consume("-")) {
        Node *e = cast_expr();
        if (!is_integer(e->ty)) err("integer operand expected%s", "");
        e = new_cast(e, common_type(e->ty, ty_int));
        Node *n = new_unary(ND_NEG, e);
        n->ty = e->ty;
        return n;
    }
    if (consume("&")) return new_addr(cast_expr());
    if (consume("*")) return new_deref(cast_expr());
    if (consume("!")) { Node *e = cast_expr(); need_scalar_or_ptr(e); Node *n = new_unary(ND_NOT, e); n->ty = ty_int; return n; }
    if (consume("~")) {
        Node *e = cast_expr();
        if (!is_integer(e->ty)) err("integer operand expected%s", "");
        e = new_cast(e, common_type(e->ty, ty_int));
        Node *n = new_unary(ND_BITNOT, e);
        n->ty = e->ty;
        return n;
    }
    if (consume("++")) return inc_dec(unary(), 1, 0);
    if (consume("--")) return inc_dec(unary(), -1, 0);
    return postfix();
}

static Node *cast_expr(void) {
    if (equal("(") && is_typename(tk->next)) {
        Token *save = tk;
        tk = tk->next;
        Type *t = abstract_type();
        skip(")");
        if (equal("{")) { tk = save; err("compound literals are not supported yet%s", ""); }
        Node *e = cast_expr();
        if (t->kind == TY_STRUCT || t->kind == TY_UNION) err("casting to a struct is not supported%s", "");
        if (t->kind != TY_VOID) need_scalar_or_ptr(e);
        Node *n = new_cast(e, t);
        if (n == e) { n = new_node(ND_CAST); n->lhs = e; n->ty = t; }
        return n;
    }
    return unary();
}

static Node *mul_expr(void) {
    Node *n = cast_expr();
    for (;;) {
        if (consume("*")) n = new_binary(ND_MUL, n, cast_expr());
        else if (consume("/")) n = new_binary(ND_DIV, n, cast_expr());
        else if (consume("%")) n = new_binary(ND_MOD, n, cast_expr());
        else return n;
    }
}
static Node *add_expr(void) {
    Node *n = mul_expr();
    for (;;) {
        if (consume("+")) n = new_add(n, mul_expr());
        else if (consume("-")) n = new_sub(n, mul_expr());
        else return n;
    }
}
static Node *shift_expr(void) {
    Node *n = add_expr();
    for (;;) {
        if (consume("<<")) n = new_binary(ND_SHL, n, add_expr());
        else if (consume(">>")) n = new_binary(ND_SHR, n, add_expr());
        else return n;
    }
}
static Node *rel_expr(void) {
    Node *n = shift_expr();
    for (;;) {
        if (consume("<")) n = new_binary(ND_LT, n, shift_expr());
        else if (consume("<=")) n = new_binary(ND_LE, n, shift_expr());
        else if (consume(">")) { Node *r = shift_expr(); n = new_binary(ND_LT, r, n); }
        else if (consume(">=")) { Node *r = shift_expr(); n = new_binary(ND_LE, r, n); }
        else return n;
    }
}
static Node *eq_expr(void) {
    Node *n = rel_expr();
    for (;;) {
        if (consume("==")) n = new_binary(ND_EQ, n, rel_expr());
        else if (consume("!=")) n = new_binary(ND_NE, n, rel_expr());
        else return n;
    }
}
static Node *band_expr(void) { Node *n = eq_expr(); while (consume("&")) n = new_binary(ND_BITAND, n, eq_expr()); return n; }
static Node *bxor_expr(void) { Node *n = band_expr(); while (consume("^")) n = new_binary(ND_BITXOR, n, band_expr()); return n; }
static Node *bor_expr(void) { Node *n = bxor_expr(); while (consume("|")) n = new_binary(ND_BITOR, n, bxor_expr()); return n; }
static Node *land_expr(void) { Node *n = bor_expr(); while (consume("&&")) n = new_binary(ND_LOGAND, n, bor_expr()); return n; }
static Node *lor_expr(void) { Node *n = land_expr(); while (consume("||")) n = new_binary(ND_LOGOR, n, land_expr()); return n; }

static Node *conditional(void) {
    Node *c = lor_expr();
    if (!consume("?")) return c;
    need_scalar_or_ptr(c);
    Node *a = expr();
    skip(":");
    Node *b = conditional();
    Node *n = new_node(ND_COND);
    if (is_pointerish(a->ty) || is_pointerish(b->ty)) {
        Type *t = is_pointerish(a->ty) ? a->ty : b->ty;
        if (t->kind == TY_ARRAY) t = pointer_to(t->base);
        if (!is_pointerish(a->ty)) a = new_cast(a, ty_long);
        if (!is_pointerish(b->ty)) b = new_cast(b, ty_long);
        a = new_cast(a, t); b = new_cast(b, t);
        n->ty = t;
    } else if (a->ty->kind == TY_VOID || b->ty->kind == TY_VOID) {
        n->ty = ty_void;
    } else if (a->ty->kind == TY_STRUCT || a->ty->kind == TY_UNION) {
        n->ty = a->ty;
    } else {
        usual_conv(&a, &b);
        n->ty = a->ty;
    }
    n->cond = c; n->then = a; n->els = b;
    return n;
}

static Node *assign(void) {
    Node *n = conditional();
    if (consume("=")) return new_assign(n, assign());
    static const struct { const char *s; NodeKind k; } ops[] = {
        {"+=", ND_ADD}, {"-=", ND_SUB}, {"*=", ND_MUL}, {"/=", ND_DIV}, {"%=", ND_MOD},
        {"&=", ND_BITAND}, {"|=", ND_BITOR}, {"^=", ND_BITXOR}, {"<<=", ND_SHL}, {">>=", ND_SHR}, {0, 0}
    };
    for (int i = 0; ops[i].s; i++)
        if (consume(ops[i].s)) return compound_assign(ops[i].k, n, assign());
    return n;
}

static Node *expr(void) {
    Node *n = assign();
    while (consume(",")) n = new_comma(n, assign());
    return n;
}

/* ---- statements ---- */

static Node *new_stmt_expr(Node *e) { Node *n = new_node(ND_EXPR_STMT); n->lhs = e; return n; }

static Node *declaration_local(void) {
    int storage;
    Type *base = declspec(&storage);
    Node head = {0}, *cur = &head;
    int first = 1;
    while (!consume(";")) {
        if (!first) next_declarator();
        first = 0;
        Type *ty = declarator(base);
        if (!decl_name) err("variable name expected%s", "");
        Token *name = decl_name;
        if (storage & ST_TYPEDEF) {
            VarScope *v = push_var(tok_name(name));
            v->type_def = ty;
            continue;
        }
        if (ty->kind == TY_VOID) err("variable has type void%s", "");
        if (ty->kind == TY_FUNC) {            /* local function prototype */
            VarScope *v = push_var(tok_name(name));
            Obj *f = 0;
            for (Obj *g = globals_head; g; g = g->next) if (g->is_function && !strcmp(g->name, v->name)) f = g;
            if (!f) { f = new_global(v->name, ty); f->is_function = 1; }
            v->var = f;
            continue;
        }
        if (storage & ST_EXTERN) {
            VarScope *v = push_var(tok_name(name));
            Obj *g = 0;
            for (Obj *o = globals_head; o; o = o->next) if (!o->is_function && !strcmp(o->name, v->name)) g = o;
            if (!g) g = new_global(v->name, ty);
            v->var = g;
            continue;
        }
        if (storage & ST_STATIC) {                       /* static local: a global with a private name */
            Obj *g = new_global(xformat("%s.%s.%d", current_fn->name, tok_name(name), anon_count++), ty);
            VarScope *v = push_var(tok_name(name));
            v->var = g;
            if (consume("=")) {
                Type *t = ty;
                Init *in = initializer(&t);
                g->ty = t;
                g->sec = 1;
                g->doff = data_alloc((size_t)t->size, t->align);
                g->is_definition = 1;
                write_global(in, g->doff);
            } else {
                g->sec = 2; g->doff = bss_alloc((size_t)ty->size, ty->align); g->is_definition = 1;
            }
            continue;
        }
        if (ty->kind == TY_ARRAY && ty->array_len < 0 && !equal("=")) err("array size missing%s", "");
        if (ty->is_incomplete && (ty->kind == TY_STRUCT || ty->kind == TY_UNION)) err("variable has incomplete type%s", "");
        Obj *var;
        if (equal("=")) {
            tk = tk->next;
            Init *in;
            if (ty->kind == TY_ARRAY && ty->array_len < 0) {
                /* the initializer decides the length, so allocate afterwards */
                Type *t = copy_type(ty);
                in = initializer(&t);
                var = new_lvar(tok_name(name), t);
            } else {
                var = new_lvar(tok_name(name), ty);      /* in scope inside its own initializer, as in C */
                Type *t = ty;
                in = initializer(&t);
            }
            Node *target = new_var_node(var);
            Node *zero = new_unary(ND_MEMZERO, new_var_node(var));
            zero->var = var;
            zero->ty = ty_void;
            Node *assigns = init_assigns(in, target);
            cur = cur->next = new_stmt_expr(assigns ? new_comma(zero, assigns) : zero);
        } else {
            var = new_lvar(tok_name(name), ty);
        }
    }
    Node *b = new_node(ND_BLOCK);
    b->body = head.next;
    return b;
}

static Node *stmt_inner(void);
static Node *stmt(void) { NEST_ENTER(); Node *n = stmt_inner(); NEST_LEAVE(); return n; }

static Node *stmt_inner(void) {
    Token *start = tk;
    if (equal("return")) {
        tk = tk->next;
        Node *n = new_node(ND_RETURN);
        if (!equal(";")) {
            Node *e = expr();
            Type *rt = current_fn->ty->base;
            if (rt->kind == TY_STRUCT || rt->kind == TY_UNION) err("returning structs by value is not supported yet%s", "");
            if (rt->kind != TY_VOID) n->lhs = new_cast(e, rt);
            else n->lhs = e;
        }
        skip(";");
        return n;
    }
    if (equal("if")) {
        tk = tk->next;
        skip("(");
        Node *n = new_node(ND_IF);
        n->cond = expr();
        need_scalar_or_ptr(n->cond);
        skip(")");
        n->then = stmt();
        if (consume("else")) n->els = stmt();
        return n;
    }
    if (equal("switch")) {
        tk = tk->next;
        skip("(");
        Node *n = new_node(ND_SWITCH);
        Node *c = expr();
        if (!is_integer(c->ty)) err("switch needs an integer%s", "");
        n->cond = new_cast(c, common_type(c->ty, ty_int));
        skip(")");
        n->tmp = new_lvar("", ty_long);
        Node *saved_sw = current_switch;
        int saved_brk = brk_label;
        current_switch = n;
        n->brk_label = brk_label = new_label();
        n->then = stmt();
        current_switch = saved_sw;
        brk_label = saved_brk;
        return n;
    }
    if (equal("case")) {
        if (!current_switch) err("case outside of switch%s", "");
        tk = tk->next;
        Node *n = new_node(ND_CASE);
        n->val = eval(conditional());
        skip(":");
        n->label = new_label();
        n->lhs = stmt();
        n->case_next = current_switch->case_next;
        current_switch->case_next = n;
        return n;
    }
    if (equal("default")) {
        if (!current_switch) err("default outside of switch%s", "");
        tk = tk->next;
        skip(":");
        Node *n = new_node(ND_CASE);
        n->label = new_label();
        n->lhs = stmt();
        current_switch->default_case = n;
        return n;
    }
    if (equal("for")) {
        tk = tk->next;
        skip("(");
        Node *n = new_node(ND_FOR);
        enter_scope();
        int sb = brk_label, sc = cont_label;
        n->brk_label = brk_label = new_label();
        n->cont_label = cont_label = new_label();
        if (is_typename(tk)) n->init = declaration_local();
        else { if (!equal(";")) n->init = new_stmt_expr(expr()); skip(";"); }
        if (!equal(";")) { n->cond = expr(); need_scalar_or_ptr(n->cond); }
        skip(";");
        if (!equal(")")) n->inc = expr();
        skip(")");
        n->then = stmt();
        leave_scope();
        brk_label = sb; cont_label = sc;
        return n;
    }
    if (equal("while")) {
        tk = tk->next;
        skip("(");
        Node *n = new_node(ND_FOR);
        n->cond = expr();
        need_scalar_or_ptr(n->cond);
        skip(")");
        int sb = brk_label, sc = cont_label;
        n->brk_label = brk_label = new_label();
        n->cont_label = cont_label = new_label();
        n->then = stmt();
        brk_label = sb; cont_label = sc;
        return n;
    }
    if (equal("do")) {
        tk = tk->next;
        Node *n = new_node(ND_DO);
        int sb = brk_label, sc = cont_label;
        n->brk_label = brk_label = new_label();
        n->cont_label = cont_label = new_label();
        n->then = stmt();
        brk_label = sb; cont_label = sc;
        skip("while");
        skip("(");
        n->cond = expr();
        need_scalar_or_ptr(n->cond);
        skip(")");
        skip(";");
        return n;
    }
    if (equal("goto")) {
        tk = tk->next;
        Node *n = new_node(ND_GOTO);
        n->name = tok_name(expect_ident());
        skip(";");
        n->case_next = fn_gotos;
        fn_gotos = n;
        return n;
    }
    if (equal("break")) {
        if (!brk_label) err("break outside of a loop or switch%s", "");
        tk = tk->next; skip(";");
        Node *n = new_node(ND_GOTO);
        n->label = brk_label;
        return n;
    }
    if (equal("continue")) {
        if (!cont_label) err("continue outside of a loop%s", "");
        tk = tk->next; skip(";");
        Node *n = new_node(ND_GOTO);
        n->label = cont_label;
        return n;
    }
    if (tk->kind == TK_IDENT && tok_is(tk->next, ":") && !is_typename(tk)) {
        Node *n = new_node(ND_LABEL);
        n->name = tok_name(tk);
        n->label = new_label();
        tk = tk->next->next;
        n->lhs = stmt();
        n->case_next = fn_labels;
        fn_labels = n;
        return n;
    }
    if (equal("{")) { tk = tk->next; return compound_stmt(); }
    if (consume(";")) return new_node(ND_NULL_STMT);
    (void)start;
    Node *n = new_stmt_expr(expr());
    skip(";");
    return n;
}

static Node *compound_stmt(void) {                    /* after '{' */
    Node *n = new_node(ND_BLOCK);
    Node head = {0}, *cur = &head;
    enter_scope();
    while (!equal("}")) {
        if (tk->kind == TK_EOF) err("unterminated block%s", "");
        if (is_typename(tk) && !(tk->kind == TK_IDENT && tok_is(tk->next, ":"))) cur = cur->next = declaration_local();
        else cur = cur->next = stmt();
    }
    leave_scope();
    tk = tk->next;
    n->body = head.next;
    return n;
}

/* ---- top level ---- */

static Obj *find_global(const char *name, int function) {
    for (Obj *g = globals_head; g; g = g->next)
        if (!strncmp(g->name, name, strlen(name) + 1) && g->is_function == function && g->name[0] != '.') return g;
    return 0;
}

static void function_definition(Type *ty, Token *name, int storage) {
    const char *fname = tok_name(name);
    Obj *fn = find_global(fname, 1);
    if (!fn) { fn = new_global(fname, ty); fn->is_function = 1; }
    if (fn->is_definition) error_at(name->file, name->line, "redefinition of function '%s'", fname);
    fn->ty = ty;
    fn->is_static = (storage & ST_STATIC) != 0;
    fn->is_definition = 1;
    if (ty->base->kind == TY_STRUCT || ty->base->kind == TY_UNION) err("returning structs by value is not supported yet%s", "");
    VarScope *fv = push_var(fname);
    fv->var = fn;

    current_fn = fn;
    cur_offset = 0;
    fn_gotos = fn_labels = 0;
    brk_label = cont_label = 0;
    current_switch = 0;
    enter_scope();
    Obj head = {0}, *cur = &head;
    int i = 0;
    for (Type *p = ty->params; p; p = p->next, i++) {
        if (!p->name) error_at(name->file, name->line, "parameter name omitted in definition%s", "");
        Obj *o = new_obj(tok_name(p->name), p);
        o->is_local = 1;
        o->offset = 16 + 8 * i;
        VarScope *v = push_var(o->name);
        v->var = o;
        cur = cur->next = o;
    }
    fn->params = head.next;
    skip("{");
    fn->body = compound_stmt();
    leave_scope();
    fn->stack_size = align_to(cur_offset, 16);

    for (Node *g = fn_gotos; g; g = g->case_next) {
        Node *l = fn_labels;
        while (l && strcmp(l->name, g->name)) l = l->case_next;
        if (!l) error_at(name->file, g->line, "label '%s' not defined", g->name);
        g->label = l->label;
    }
    current_fn = 0;
}

static void global_variable(Type *base, int storage) {
    int first = 1;
    while (!consume(";")) {
        if (!first) next_declarator();
        first = 0;
        Type *ty = declarator(base);
        if (!decl_name) err("variable name expected%s", "");
        Token *name = decl_name;
        const char *vname = tok_name(name);

        if (storage & ST_TYPEDEF) { VarScope *v = push_var(vname); v->type_def = ty; continue; }

        if (ty->kind == TY_FUNC) {
            Obj *f = find_global(vname, 1);
            if (!f) { f = new_global(vname, ty); f->is_function = 1; }
            else if (!ty->no_proto) f->ty = ty;
            f->is_static = (storage & ST_STATIC) != 0;
            VarScope *v = push_var(vname);
            v->var = f;
            continue;
        }
        if (ty->kind == TY_VOID) err("variable has type void%s", "");

        Obj *g = find_global(vname, 0);
        int has_init = equal("=");
        if (g && g->is_definition && has_init && g->sec == 1) error_at(name->file, name->line, "redefinition of '%s'", vname);
        if (!g) { g = new_global(vname, ty); }
        else if (g->ty->kind == TY_ARRAY && g->ty->array_len < 0) g->ty = ty;
        g->is_static = (storage & ST_STATIC) != 0;
        VarScope *v = push_var(vname);
        v->var = g;

        if (has_init) {
            tk = tk->next;
            Type *t = ty;
            Init *in = initializer(&t);
            g->ty = t;
            g->sec = 1;
            g->doff = data_alloc((size_t)t->size, t->align);
            g->is_definition = 1;
            write_global(in, g->doff);
        } else if (!(storage & ST_EXTERN) && !g->is_definition) {
            if (ty->kind == TY_ARRAY && ty->array_len < 0) err("array size missing%s", "");
            if (ty->is_incomplete && (ty->kind == TY_STRUCT || ty->kind == TY_UNION)) err("variable has incomplete type%s", "");
            g->sec = 2;
            g->doff = bss_alloc((size_t)ty->size, ty->align);
            g->is_definition = 1;
        }
    }
}

Obj *parse(Token *tok) {
    tk = tok;
    scope = 0;
    enter_scope();
    while (tk->kind != TK_EOF) {
        if (consume(";")) continue;
        int storage;
        Type *base = declspec(&storage);
        if (consume(";")) continue;
        Token *save = tk;
        Type *ty = declarator(base);
        Token *name = decl_name;
        if (ty->kind == TY_FUNC && name && equal("{") && !(storage & ST_TYPEDEF)) {
            function_definition(ty, name, storage);
            continue;
        }
        tk = save;
        global_variable(base, storage);
    }
    return globals_head;
}
