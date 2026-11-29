/* bcc - a small C compiler for BrackOS.
 *
 * Compiles one C translation unit (with #include) straight to a static x86-64 ELF
 * executable: no assembler and no linker. Uses the Linux syscall numbers BrackOS
 * implements. The compiler core is libc-free; the platform layer (os_*) is supplied by
 * os_host.c (Linux/Unix, for testing) or os_brack.c (BrackOS).
 */
#ifndef BCC_H
#define BCC_H

#include <stddef.h>
#include <stdint.h>

/* ---- platform layer ---- */
void *os_alloc(size_t n);                                      /* zero-filled, never freed */
char *os_read_file(const char *path, size_t *len);             /* NUL-terminated copy, NULL if unreadable */
int   os_write_file(const char *path, const void *d, size_t n);/* 0 = ok; makes the file executable if it can */
void  os_write_err(const char *s, size_t n);
void  os_exit(int code) __attribute__((noreturn));

#ifdef BCC_FREESTANDING
void  *memcpy(void *, const void *, size_t);
void  *memset(void *, int, size_t);
int    memcmp(const void *, const void *, size_t);
size_t strlen(const char *);
int    strcmp(const char *, const char *);
int    strncmp(const char *, const char *, size_t);
char  *strchr(const char *, int);
char  *strrchr(const char *, int);
#else
#include <string.h>
#endif

/* ---- util.c ---- */
void *xalloc(size_t n);                                        /* zeroed, 16-byte aligned arena memory */
char *xstrndup(const char *s, size_t n);
char *xformat(const char *fmt, ...);                           /* %s %d %ld %c %% only */
void  fatal(const char *fmt, ...) __attribute__((noreturn));
void  error_at(const char *file, int line, const char *fmt, ...) __attribute__((noreturn));

typedef struct { uint8_t *p; size_t len, cap; } Buf;
void buf_put(Buf *b, const void *d, size_t n);
void buf_byte(Buf *b, int v);

/* ---- types ---- */
typedef struct Type Type;
typedef struct Member Member;
typedef struct Obj Obj;
typedef struct Node Node;
typedef struct Token Token;

typedef enum { TY_VOID, TY_BOOL, TY_CHAR, TY_SHORT, TY_INT, TY_LONG, TY_ENUM, TY_PTR, TY_ARRAY,
               TY_STRUCT, TY_UNION, TY_FUNC } TypeKind;

struct Type {
    TypeKind kind;
    int size, align;
    int is_unsigned;
    Type *base;                  /* pointer target / array element / function return type */
    int array_len;               /* arrays; -1 = unknown yet */
    Member *members;             /* struct / union */
    int is_incomplete;
    Type *params;                /* function parameter types (linked through next) */
    int is_variadic, no_proto;
    Type *next;
    Token *name;                 /* parameter name (function parameters only) */
};
struct Member { Member *next; Type *ty; const char *name; int offset; };

extern Type *ty_void, *ty_bool, *ty_char, *ty_uchar, *ty_short, *ty_ushort,
            *ty_int, *ty_uint, *ty_long, *ty_ulong;

int is_integer(Type *t);
int is_pointerish(Type *t);                                    /* pointer or array */
Type *pointer_to(Type *base);
Type *array_of(Type *base, int len);
Type *func_type(Type *ret);

/* ---- tokens ---- */
typedef struct Hideset Hideset;
struct Hideset { Hideset *next; const char *name; };
typedef enum { TK_IDENT, TK_PUNCT, TK_NUM, TK_STR, TK_EOF } TokenKind;
struct Token {
    TokenKind kind;
    Token *next;
    const char *str; int len;    /* spelling (not NUL terminated) */
    int64_t val; Type *ty;       /* numbers */
    char *sval; int slen;        /* strings: decoded bytes including the NUL; slen counts it */
    const char *file; int line;
    int at_bol, has_space, is_float;
    Hideset *hs;
};

Token *tokenize(const char *file, char *src);                  /* src must stay alive */
int tok_is(Token *t, const char *s);

/* ---- preprocessor ---- */
void pp_add_include_path(const char *dir);
void pp_define(const char *name, const char *value);
Token *preprocess(Token *tok);

typedef struct { const char *name; const char *text; } RtFile; /* rt_embed.c */
extern const RtFile rt_files[];

/* ---- AST ---- */
typedef enum {
    ND_NUM, ND_VAR, ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD, ND_BITAND, ND_BITOR, ND_BITXOR,
    ND_SHL, ND_SHR, ND_EQ, ND_NE, ND_LT, ND_LE, ND_LOGAND, ND_LOGOR, ND_NOT, ND_BITNOT, ND_NEG,
    ND_COND, ND_COMMA, ND_ASSIGN, ND_ADDR, ND_DEREF, ND_MEMBER, ND_CAST, ND_CALL, ND_SYSCALL,
    ND_RETURN, ND_IF, ND_FOR, ND_DO, ND_SWITCH, ND_CASE, ND_BLOCK, ND_GOTO, ND_LABEL,
    ND_EXPR_STMT, ND_NULL_STMT, ND_MEMZERO
} NodeKind;

struct Node {
    NodeKind kind;
    Node *next;
    Type *ty;
    int line;
    Node *lhs, *rhs;
    Node *cond, *then, *els, *init, *inc;
    Node *body;                  /* first statement of a block / loop body */
    Obj *var;
    int64_t val;
    Member *member;
    Node *args;                  /* call arguments (linked through next) */
    int label, brk_label, cont_label;
    Node *case_next, *default_case;
    const char *name;            /* goto / label name */
    Obj *tmp;                    /* switch: hidden variable holding the controlling value */
};

struct Obj {
    Obj *next;
    const char *name;
    Type *ty;
    int is_local;
    int offset;                  /* locals: rbp offset */
    int is_function, is_definition;
    int sec;                     /* globals: 1 = data, 2 = bss */
    int doff;                    /* offset inside that section */
    int code_off;                /* functions: offset in the code buffer */
    Obj *params;                 /* functions: parameter variables */
    Node *body;
    int stack_size;
    int is_static;
};

Obj *parse(Token *tok);                                        /* all globals and functions, in order */

/* ---- code generation (codegen.c) ---- */
int  data_alloc(size_t size, int align);                       /* offset of fresh initialised data */
uint8_t *data_ptr(int off);
int  bss_alloc(size_t size, int align);
void data_fixup(int off, Obj *target, int64_t addend);         /* store &target + addend at data[off] */
int  new_label(void);
void codegen(Obj *globals);
int  write_elf(const char *path, Obj *globals);

#endif
