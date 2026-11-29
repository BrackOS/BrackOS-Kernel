/* x86-64 code generation and ELF output. A plain stack machine: results in rax, temporaries
 * pushed on the stack. All arguments go on the stack (right to left, 8 bytes each, caller
 * cleans up), so variadic functions need no special support. */
#include "bcc.h"

#define BASE     0x8000400000ULL      /* inside BrackOS' user range; also free on Linux */
#define TEXT_OFF 0x100
#define PAGE     4096

static Buf code, data;
static size_t bss_len;

typedef struct { size_t pos; Obj *target; int64_t addend; } CodeFix;
typedef struct { size_t pos; int label; } JmpFix;
typedef struct { int off; Obj *target; int64_t addend; } DataFix;
static CodeFix *cfix; static size_t n_cfix, cap_cfix;
static JmpFix *jfix;  static size_t n_jfix, cap_jfix;
static DataFix *dfix; static size_t n_dfix, cap_dfix;
static int *label_pos; static int n_labels = 1, cap_labels;

static void *grow(void *old, size_t n, size_t *cap, size_t elem) {
    if (n < *cap) return old;
    size_t nc = *cap ? *cap * 2 : 256;
    void *p = os_alloc(nc * elem);
    if (!p) fatal("out of memory");
    if (old && n) memcpy(p, old, n * elem);
    *cap = nc;
    return p;
}

int new_label(void) {
    size_t cap = (size_t)cap_labels;
    label_pos = grow(label_pos, (size_t)n_labels, &cap, sizeof(int));
    cap_labels = (int)cap;
    label_pos[n_labels] = -1;
    return n_labels++;
}

/* ---- data section ---- */

int data_alloc(size_t size, int align) {
    if (align < 1) align = 1;
    while (data.len % (size_t)align) buf_byte(&data, 0);
    int off = (int)data.len;
    uint8_t zero[64] = {0};
    size_t left = size;
    while (left) { size_t n = left < sizeof(zero) ? left : sizeof(zero); buf_put(&data, zero, n); left -= n; }
    return off;
}
uint8_t *data_ptr(int off) { return data.p + off; }
int bss_alloc(size_t size, int align) {
    if (align < 1) align = 1;
    bss_len = (bss_len + (size_t)align - 1) / (size_t)align * (size_t)align;
    int off = (int)bss_len;
    bss_len += size;
    return off;
}
void data_fixup(int off, Obj *target, int64_t addend) {
    dfix = grow(dfix, n_dfix, &cap_dfix, sizeof(DataFix));
    dfix[n_dfix].off = off; dfix[n_dfix].target = target; dfix[n_dfix].addend = addend;
    n_dfix++;
}

/* ---- emit helpers ---- */

#define EMIT(...) do { static const uint8_t b_[] = { __VA_ARGS__ }; buf_put(&code, b_, sizeof(b_)); } while (0)
static void e32(uint32_t v) { buf_put(&code, &v, 4); }
static void e64(uint64_t v) { buf_put(&code, &v, 8); }

static void label_here(int l) { label_pos[l] = (int)code.len; }

static void jmp_to(int l) {
    EMIT(0xE9);
    jfix = grow(jfix, n_jfix, &cap_jfix, sizeof(JmpFix));
    jfix[n_jfix].pos = code.len; jfix[n_jfix].label = l; n_jfix++;
    e32(0);
}
static void jcc_to(int cc, int l) {            /* cc: 0x84 = je, 0x85 = jne */
    buf_byte(&code, 0x0F); buf_byte(&code, cc);
    jfix = grow(jfix, n_jfix, &cap_jfix, sizeof(JmpFix));
    jfix[n_jfix].pos = code.len; jfix[n_jfix].label = l; n_jfix++;
    e32(0);
}
static void rip_fixup(Obj *target, int64_t addend) {   /* a 32-bit field relative to the end of itself */
    cfix = grow(cfix, n_cfix, &cap_cfix, sizeof(CodeFix));
    cfix[n_cfix].pos = code.len; cfix[n_cfix].target = target; cfix[n_cfix].addend = addend; n_cfix++;
    e32(0);
}

static void mov_imm(int64_t v) {
    if (v == 0) EMIT(0x31, 0xC0);
    else if (v >= INT32_MIN && v <= INT32_MAX) { EMIT(0x48, 0xC7, 0xC0); e32((uint32_t)v); }
    else if (v > 0 && v <= UINT32_MAX) { EMIT(0xB8); e32((uint32_t)v); }
    else { EMIT(0x48, 0xB8); e64((uint64_t)v); }
}
static void mov_imm_rcx(int64_t v) {
    if (v >= INT32_MIN && v <= INT32_MAX) { EMIT(0x48, 0xC7, 0xC1); e32((uint32_t)v); }
    else { EMIT(0x48, 0xB9); e64((uint64_t)v); }
}

static void push_rax(void) { EMIT(0x50); }
static void pop_rcx(void) { EMIT(0x59); }
static void test_rax(void) { EMIT(0x48, 0x85, 0xC0); }

static void lea_rbp(int off) { EMIT(0x48, 0x8D, 0x85); e32((uint32_t)off); }
static void add_rsp(int n) { if (n) { EMIT(0x48, 0x81, 0xC4); e32((uint32_t)n); } }

static void load(Type *ty) {                    /* rax = address -> rax = value */
    switch (ty->kind) { case TY_ARRAY: case TY_STRUCT: case TY_UNION: case TY_FUNC: return; default: break; }
    switch (ty->size) {
        case 1: if (ty->is_unsigned) EMIT(0x0F, 0xB6, 0x00); else EMIT(0x48, 0x0F, 0xBE, 0x00); break;
        case 2: if (ty->is_unsigned) EMIT(0x0F, 0xB7, 0x00); else EMIT(0x48, 0x0F, 0xBF, 0x00); break;
        case 4: if (ty->is_unsigned) EMIT(0x8B, 0x00); else EMIT(0x48, 0x63, 0x00); break;
        default: EMIT(0x48, 0x8B, 0x00); break;
    }
}
static void store(Type *ty) {                   /* [rcx] = rax */
    switch (ty->size) {
        case 1: EMIT(0x88, 0x01); break;
        case 2: EMIT(0x66, 0x89, 0x01); break;
        case 4: EMIT(0x89, 0x01); break;
        default: EMIT(0x48, 0x89, 0x01); break;
    }
}
static void normalize(Type *ty) {               /* make rax a proper 64-bit image of a value of this type */
    switch (ty->size) {
        case 1: if (ty->is_unsigned) EMIT(0x0F, 0xB6, 0xC0); else EMIT(0x48, 0x0F, 0xBE, 0xC0); break;
        case 2: if (ty->is_unsigned) EMIT(0x0F, 0xB7, 0xC0); else EMIT(0x48, 0x0F, 0xBF, 0xC0); break;
        case 4: if (ty->is_unsigned) EMIT(0x89, 0xC0); else EMIT(0x48, 0x63, 0xC0); break;
        default: break;
    }
}
static void gen_cast(Type *to) {
    if (to->kind == TY_VOID) return;
    if (to->kind == TY_BOOL) { test_rax(); EMIT(0x0F, 0x95, 0xC0); EMIT(0x0F, 0xB6, 0xC0); return; }
    if (is_integer(to)) normalize(to);
}

static void gen_expr(Node *n);
static void gen_stmt(Node *n);

static void gen_addr(Node *n) {
    switch (n->kind) {
        case ND_VAR:
            if (n->var->is_local) lea_rbp(n->var->offset);
            else { EMIT(0x48, 0x8D, 0x05); rip_fixup(n->var, 0); }
            return;
        case ND_DEREF: gen_expr(n->lhs); return;
        case ND_MEMBER:
            gen_addr(n->lhs);
            if (n->member->offset) { EMIT(0x48, 0x05); e32((uint32_t)n->member->offset); }
            return;
        case ND_COMMA: gen_expr(n->lhs); gen_addr(n->rhs); return;
        case ND_ASSIGN: gen_expr(n); return;             /* struct assignment leaves the destination address */
        case ND_COND: {
            int le = new_label(), lx = new_label();
            gen_expr(n->cond); test_rax(); jcc_to(0x84, le);
            gen_addr(n->then); jmp_to(lx);
            label_here(le); gen_addr(n->els);
            label_here(lx);
            return;
        }
        default: error_at("?", n->line, "not an lvalue%s", "");
    }
}

static void push_args(Node *a) { if (!a) return; push_args(a->next); gen_expr(a); push_rax(); }

static void gen_expr(Node *n) {
    switch (n->kind) {
        case ND_NUM: mov_imm(n->val); return;
        case ND_VAR: case ND_MEMBER: gen_addr(n); load(n->ty); return;
        case ND_DEREF: gen_expr(n->lhs); load(n->ty); return;
        case ND_ADDR: gen_addr(n->lhs); return;
        case ND_COMMA: gen_expr(n->lhs); gen_expr(n->rhs); return;
        case ND_CAST: gen_expr(n->lhs); gen_cast(n->ty); return;
        case ND_MEMZERO:
            EMIT(0x48, 0x8D, 0xBD); e32((uint32_t)n->var->offset);      /* lea rdi,[rbp+off] */
            EMIT(0xB9); e32((uint32_t)n->var->ty->size);                 /* mov ecx,size */
            EMIT(0x31, 0xC0);                                            /* xor eax,eax */
            EMIT(0xF3, 0xAA);                                            /* rep stosb */
            return;
        case ND_ASSIGN:
            gen_addr(n->lhs); push_rax();
            gen_expr(n->rhs);
            pop_rcx();
            if (n->ty->kind == TY_STRUCT || n->ty->kind == TY_UNION) {
                EMIT(0x48, 0x89, 0xC6);                                  /* mov rsi,rax */
                EMIT(0x48, 0x89, 0xCF);                                  /* mov rdi,rcx */
                EMIT(0x48, 0x89, 0xCA);                                  /* mov rdx,rcx */
                mov_imm_rcx(n->ty->size);
                EMIT(0xF3, 0xA4);                                        /* rep movsb */
                EMIT(0x48, 0x89, 0xD0);                                  /* mov rax,rdx */
            } else store(n->ty);
            return;
        case ND_COND: {
            int le = new_label(), lx = new_label();
            gen_expr(n->cond); test_rax(); jcc_to(0x84, le);
            gen_expr(n->then); jmp_to(lx);
            label_here(le); gen_expr(n->els);
            label_here(lx);
            return;
        }
        case ND_NOT: gen_expr(n->lhs); test_rax(); EMIT(0x0F, 0x94, 0xC0); EMIT(0x0F, 0xB6, 0xC0); return;
        case ND_BITNOT: gen_expr(n->lhs); EMIT(0x48, 0xF7, 0xD0); normalize(n->ty); return;
        case ND_NEG: gen_expr(n->lhs); EMIT(0x48, 0xF7, 0xD8); normalize(n->ty); return;
        case ND_LOGAND: {
            int lf = new_label(), lx = new_label();
            gen_expr(n->lhs); test_rax(); jcc_to(0x84, lf);
            gen_expr(n->rhs); test_rax(); jcc_to(0x84, lf);
            EMIT(0xB8); e32(1); jmp_to(lx);
            label_here(lf); EMIT(0x31, 0xC0);
            label_here(lx);
            return;
        }
        case ND_LOGOR: {
            int lt = new_label(), lx = new_label();
            gen_expr(n->lhs); test_rax(); jcc_to(0x85, lt);
            gen_expr(n->rhs); test_rax(); jcc_to(0x85, lt);
            EMIT(0x31, 0xC0); jmp_to(lx);
            label_here(lt); EMIT(0xB8); e32(1);
            label_here(lx);
            return;
        }
        case ND_CALL: {
            push_args(n->args);
            if (n->lhs->kind == ND_VAR && n->lhs->var->is_function) { EMIT(0xE8); rip_fixup(n->lhs->var, 0); }
            else { gen_expr(n->lhs); EMIT(0xFF, 0xD0); }
            add_rsp(8 * (int)n->val);
            return;
        }
        case ND_SYSCALL: {
            push_args(n->args);
            static const uint8_t pops[7][2] = { {0x58, 0}, {0x5F, 0}, {0x5E, 0}, {0x5A, 0}, {0x41, 0x5A}, {0x41, 0x58}, {0x41, 0x59} };
            for (int i = 0; i < (int)n->val; i++) { buf_byte(&code, pops[i][0]); if (pops[i][1]) buf_byte(&code, pops[i][1]); }
            EMIT(0x0F, 0x05);
            return;
        }
        default: break;
    }

    /* binary operators: rhs first, so lhs ends in rax and rhs in rcx */
    gen_expr(n->rhs); push_rax();
    gen_expr(n->lhs); pop_rcx();
    int uns = n->kind >= ND_EQ && n->kind <= ND_LE ? n->lhs->ty->is_unsigned : n->ty->is_unsigned;
    switch (n->kind) {
        case ND_ADD: EMIT(0x48, 0x01, 0xC8); normalize(n->ty); return;
        case ND_SUB: EMIT(0x48, 0x29, 0xC8); normalize(n->ty); return;
        case ND_MUL: EMIT(0x48, 0x0F, 0xAF, 0xC1); normalize(n->ty); return;
        case ND_DIV: case ND_MOD:
            if (uns) { EMIT(0x31, 0xD2); EMIT(0x48, 0xF7, 0xF1); } else { EMIT(0x48, 0x99); EMIT(0x48, 0xF7, 0xF9); }
            if (n->kind == ND_MOD) EMIT(0x48, 0x89, 0xD0);
            return;
        case ND_BITAND: EMIT(0x48, 0x21, 0xC8); return;
        case ND_BITOR:  EMIT(0x48, 0x09, 0xC8); return;
        case ND_BITXOR: EMIT(0x48, 0x31, 0xC8); return;
        case ND_SHL: EMIT(0x48, 0xD3, 0xE0); normalize(n->ty); return;
        case ND_SHR: if (uns) EMIT(0x48, 0xD3, 0xE8); else EMIT(0x48, 0xD3, 0xF8); return;
        case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
            EMIT(0x48, 0x39, 0xC8);
            if (n->kind == ND_EQ) EMIT(0x0F, 0x94, 0xC0);
            else if (n->kind == ND_NE) EMIT(0x0F, 0x95, 0xC0);
            else if (n->kind == ND_LT) { if (uns) EMIT(0x0F, 0x92, 0xC0); else EMIT(0x0F, 0x9C, 0xC0); }
            else { if (uns) EMIT(0x0F, 0x96, 0xC0); else EMIT(0x0F, 0x9E, 0xC0); }
            EMIT(0x0F, 0xB6, 0xC0);
            return;
        default: error_at("?", n->line, "internal error: cannot generate code for this expression%s", "");
    }
}

static int64_t case_value(int64_t v, Type *ty) {
    if (ty->size == 4) return ty->is_unsigned ? (int64_t)(uint32_t)v : (int64_t)(int32_t)v;
    return v;
}

static void gen_stmt(Node *n) {
    switch (n->kind) {
        case ND_BLOCK: for (Node *s = n->body; s; s = s->next) gen_stmt(s); return;
        case ND_EXPR_STMT: if (n->lhs) gen_expr(n->lhs); return;
        case ND_NULL_STMT: return;
        case ND_RETURN:
            if (n->lhs) gen_expr(n->lhs);
            EMIT(0xC9, 0xC3);                                            /* leave; ret */
            return;
        case ND_IF: {
            int le = new_label(), lx = new_label();
            gen_expr(n->cond); test_rax(); jcc_to(0x84, le);
            gen_stmt(n->then);
            jmp_to(lx);
            label_here(le);
            if (n->els) gen_stmt(n->els);
            label_here(lx);
            return;
        }
        case ND_FOR: {
            int lb = new_label();
            if (n->init) gen_stmt(n->init);
            label_here(lb);
            if (n->cond) { gen_expr(n->cond); test_rax(); jcc_to(0x84, n->brk_label); }
            gen_stmt(n->then);
            label_here(n->cont_label);
            if (n->inc) gen_expr(n->inc);
            jmp_to(lb);
            label_here(n->brk_label);
            return;
        }
        case ND_DO: {
            int lb = new_label();
            label_here(lb);
            gen_stmt(n->then);
            label_here(n->cont_label);
            gen_expr(n->cond); test_rax(); jcc_to(0x85, lb);
            label_here(n->brk_label);
            return;
        }
        case ND_SWITCH: {
            gen_expr(n->cond);
            EMIT(0x48, 0x89, 0x85); e32((uint32_t)n->tmp->offset);       /* mov [tmp],rax */
            for (Node *c = n->case_next; c; c = c->case_next) {
                EMIT(0x48, 0x8B, 0x85); e32((uint32_t)n->tmp->offset);   /* mov rax,[tmp] */
                mov_imm_rcx(case_value(c->val, n->cond->ty));
                EMIT(0x48, 0x39, 0xC8);                                  /* cmp rax,rcx */
                jcc_to(0x84, c->label);
            }
            jmp_to(n->default_case ? n->default_case->label : n->brk_label);
            gen_stmt(n->then);
            label_here(n->brk_label);
            return;
        }
        case ND_CASE: label_here(n->label); gen_stmt(n->lhs); return;
        case ND_GOTO: jmp_to(n->label); return;
        case ND_LABEL: label_here(n->label); gen_stmt(n->lhs); return;
        default: error_at("?", n->line, "internal error: unknown statement%s", "");
    }
}

static void gen_function(Obj *fn) {
    fn->code_off = (int)code.len;
    EMIT(0x55);                                      /* push rbp */
    EMIT(0x48, 0x89, 0xE5);                          /* mov rbp,rsp */
    EMIT(0x48, 0x81, 0xEC);                          /* sub rsp,imm32 */
    size_t patch = code.len;
    e32(0);
    gen_stmt(fn->body);
    EMIT(0x31, 0xC0);                                /* falling off the end returns 0 */
    EMIT(0xC9, 0xC3);
    uint32_t fs = (uint32_t)fn->stack_size;
    memcpy(code.p + patch, &fs, 4);

    for (size_t i = 0; i < n_jfix; i++) {
        int target = label_pos[jfix[i].label];
        if (target < 0) fatal("internal error: unplaced label in '%s'", fn->name);
        int32_t rel = target - (int32_t)(jfix[i].pos + 4);
        memcpy(code.p + jfix[i].pos, &rel, 4);
    }
    n_jfix = 0;
}

void codegen(Obj *globals) {
    Obj *main_fn = 0;
    for (Obj *o = globals; o; o = o->next) if (o->is_function && o->is_definition && !strcmp(o->name, "main")) main_fn = o;
    if (!main_fn) fatal("undefined reference to 'main'");

    /* _start: the kernel leaves argc at the top of the stack, then argv */
    EMIT(0x48, 0x8B, 0x3C, 0x24);                    /* mov rdi,[rsp] */
    EMIT(0x48, 0x8D, 0x74, 0x24, 0x08);              /* lea rsi,[rsp+8] */
    EMIT(0x56);                                      /* push rsi (argv) */
    EMIT(0x57);                                      /* push rdi (argc) */
    EMIT(0xE8); rip_fixup(main_fn, 0);               /* call main */
    EMIT(0x89, 0xC7);                                /* mov edi,eax */
    EMIT(0xB8); e32(60);                             /* mov eax,60 (exit) */
    EMIT(0x0F, 0x05);

    for (Obj *o = globals; o; o = o->next)
        if (o->is_function && o->is_definition && o->body) gen_function(o);
}

/* ---- ELF output ---- */

static uint64_t text_vaddr, data_vaddr, bss_base;

static uint64_t obj_addr(Obj *o) {
    if (o->is_function) {
        if (!o->is_definition) fatal("undefined reference to '%s'", o->name);
        return text_vaddr + (uint64_t)o->code_off;
    }
    if (o->sec == 1) return data_vaddr + (uint64_t)o->doff;
    if (o->sec == 2) return data_vaddr + bss_base + (uint64_t)o->doff;
    fatal("undefined reference to '%s'", o->name);
}

static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }

int write_elf(const char *path, Obj *globals) {
    (void)globals;
    size_t text_len = code.len;
    size_t data_off = ((TEXT_OFF + text_len) + PAGE - 1) / PAGE * PAGE;
    text_vaddr = BASE + TEXT_OFF;
    data_vaddr = BASE + data_off;
    bss_base = (data.len + 15) / 16 * 16;
    size_t data_mem = bss_base + bss_len;
    int has_data = data_mem > 0;

    for (size_t i = 0; i < n_cfix; i++) {
        uint64_t target = obj_addr(cfix[i].target) + (uint64_t)cfix[i].addend;
        int32_t rel = (int32_t)(target - (text_vaddr + cfix[i].pos + 4));
        memcpy(code.p + cfix[i].pos, &rel, 4);
    }
    for (size_t i = 0; i < n_dfix; i++) {
        uint64_t v = obj_addr(dfix[i].target) + (uint64_t)dfix[i].addend;
        memcpy(data.p + dfix[i].off, &v, 8);
    }

    size_t file_len = has_data ? data_off + data.len : TEXT_OFF + text_len;
    uint8_t *f = os_alloc(file_len + 16);
    if (!f) fatal("out of memory");

    int nph = has_data ? 2 : 1;
    f[0] = 0x7F; f[1] = 'E'; f[2] = 'L'; f[3] = 'F'; f[4] = 2; f[5] = 1; f[6] = 1;
    put16(f + 16, 2);                    /* ET_EXEC */
    put16(f + 18, 0x3E);                 /* x86-64 */
    put32(f + 20, 1);
    put64(f + 24, text_vaddr);           /* entry */
    put64(f + 32, 64);                   /* program headers follow the ELF header */
    put16(f + 52, 64);
    put16(f + 54, 56);
    put16(f + 56, (uint16_t)nph);
    put16(f + 58, 64);

    uint8_t *ph = f + 64;
    put32(ph, 1); put32(ph + 4, 5);                       /* PT_LOAD, R+X */
    put64(ph + 8, 0); put64(ph + 16, BASE); put64(ph + 24, BASE);
    put64(ph + 32, TEXT_OFF + text_len); put64(ph + 40, TEXT_OFF + text_len); put64(ph + 48, PAGE);
    if (has_data) {
        ph += 56;
        put32(ph, 1); put32(ph + 4, 6);                   /* PT_LOAD, R+W */
        put64(ph + 8, data_off); put64(ph + 16, data_vaddr); put64(ph + 24, data_vaddr);
        put64(ph + 32, data.len); put64(ph + 40, data_mem); put64(ph + 48, PAGE);
    }
    memcpy(f + TEXT_OFF, code.p, text_len);
    if (has_data && data.len) memcpy(f + data_off, data.p, data.len);

    return os_write_file(path, f, file_len);
}
