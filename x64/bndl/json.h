#ifndef BNDL_JSON_H
#define BNDL_JSON_H

/* A small JSON reader for manifests and the package index. Integers only (no floating point).
 * Written in the C subset bcc understands, so bndl can be built by BrackOS' own compiler. */

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JType;

typedef struct JNode {
    JType type;
    struct JNode *next;      /* next element of the array / next member of the object */
    char *key;               /* member name when this node is an object member */
    char *str;               /* J_STR */
    long num;                /* J_NUM, and J_BOOL (0 or 1) */
    struct JNode *first;     /* J_ARR / J_OBJ: first child */
} JNode;

JNode *json_parse(const char *text, char *err, unsigned long errsz);   /* NULL on error, message in err */
JNode *json_get(const JNode *obj, const char *key);                   /* member of an object, or NULL */
const char *json_str(const JNode *obj, const char *key);              /* string member, or NULL */
long json_num(const JNode *obj, const char *key, long def);

#endif
