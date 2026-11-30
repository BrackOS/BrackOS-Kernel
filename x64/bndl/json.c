#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "json.h"

typedef struct { const char *p; char *err; unsigned long errsz; int failed; } JP;

static void jfail(JP *j, const char *msg) {
    if (j->failed) return;
    j->failed = 1;
    snprintf(j->err, j->errsz, "%s", msg);
}

static void skip_ws(JP *j) { while (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r') j->p++; }

static JNode *new_node(JType t) {
    JNode *n = calloc(1, sizeof(JNode));
    if (!n) { fprintf(stderr, "out of memory\n"); exit(1); }
    n->type = t;
    return n;
}

static int hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

static char *parse_string(JP *j) {
    j->p++;                                                    /* opening quote */
    char *out = malloc(strlen(j->p) + 1);
    int n = 0;
    while (*j->p != '"') {
        unsigned char c = (unsigned char)*j->p;
        if (c == 0) { jfail(j, "unterminated string"); free(out); return 0; }
        if (c < 32) { jfail(j, "control character in string"); free(out); return 0; }
        if (c != '\\') { out[n++] = (char)c; j->p++; continue; }
        j->p++;
        switch (*j->p) {
            case '"': out[n++] = '"'; break;
            case '\\': out[n++] = '\\'; break;
            case '/': out[n++] = '/'; break;
            case 'b': out[n++] = '\b'; break;
            case 'f': out[n++] = '\f'; break;
            case 'n': out[n++] = '\n'; break;
            case 'r': out[n++] = '\r'; break;
            case 't': out[n++] = '\t'; break;
            case 'u': {
                int v = hex4(j->p + 1);
                if (v < 0) { jfail(j, "bad \\u escape"); free(out); return 0; }
                j->p += 4;
                if (v < 0x80) out[n++] = (char)v;
                else if (v < 0x800) { out[n++] = (char)(0xC0 | (v >> 6)); out[n++] = (char)(0x80 | (v & 0x3F)); }
                else { out[n++] = (char)(0xE0 | (v >> 12)); out[n++] = (char)(0x80 | ((v >> 6) & 0x3F)); out[n++] = (char)(0x80 | (v & 0x3F)); }
                break;
            }
            default: jfail(j, "bad escape in string"); free(out); return 0;
        }
        j->p++;
    }
    j->p++;                                                    /* closing quote */
    out[n] = 0;
    return out;
}

static JNode *parse_value(JP *j, int depth);

static JNode *parse_container(JP *j, int depth, int is_obj) {
    char close = is_obj ? '}' : ']';
    JNode *n = new_node(is_obj ? J_OBJ : J_ARR);
    j->p++;
    skip_ws(j);
    if (*j->p == close) { j->p++; return n; }
    JNode *last = 0;
    for (;;) {
        skip_ws(j);
        char *key = 0;
        if (is_obj) {
            if (*j->p != '"') { jfail(j, "expected a member name"); return 0; }
            key = parse_string(j);
            if (!key) return 0;
            skip_ws(j);
            if (*j->p != ':') { jfail(j, "expected ':'"); return 0; }
            j->p++;
        }
        JNode *v = parse_value(j, depth + 1);
        if (!v) return 0;
        v->key = key;
        if (last) last->next = v; else n->first = v;
        last = v;
        skip_ws(j);
        if (*j->p == ',') { j->p++; continue; }
        if (*j->p == close) { j->p++; return n; }
        jfail(j, is_obj ? "expected ',' or '}'" : "expected ',' or ']'");
        return 0;
    }
}

static JNode *parse_value(JP *j, int depth) {
    if (depth > 32) { jfail(j, "nested too deeply"); return 0; }
    skip_ws(j);
    char c = *j->p;
    if (c == '{') return parse_container(j, depth, 1);
    if (c == '[') return parse_container(j, depth, 0);
    if (c == '"') {
        char *s = parse_string(j);
        if (!s) return 0;
        JNode *n = new_node(J_STR);
        n->str = s;
        return n;
    }
    if (!strncmp(j->p, "true", 4)) { j->p += 4; JNode *n = new_node(J_BOOL); n->num = 1; return n; }
    if (!strncmp(j->p, "false", 5)) { j->p += 5; return new_node(J_BOOL); }
    if (!strncmp(j->p, "null", 4)) { j->p += 4; return new_node(J_NULL); }
    if (c == '-' || (c >= '0' && c <= '9')) {
        int neg = 0;
        if (c == '-') { neg = 1; j->p++; }
        if (*j->p < '0' || *j->p > '9') { jfail(j, "bad number"); return 0; }
        long v = 0;
        while (*j->p >= '0' && *j->p <= '9') {
            if (v > 922337203685477580L) { jfail(j, "number too large"); return 0; }
            v = v * 10 + (*j->p - '0');
            j->p++;
        }
        if (*j->p == '.' || *j->p == 'e' || *j->p == 'E') { jfail(j, "floating point numbers are not supported"); return 0; }
        JNode *n = new_node(J_NUM);
        n->num = neg ? -v : v;
        return n;
    }
    jfail(j, "unexpected character");
    return 0;
}

JNode *json_parse(const char *text, char *err, unsigned long errsz) {
    JP j;
    j.p = text; j.err = err; j.errsz = errsz; j.failed = 0;
    if (errsz) err[0] = 0;
    JNode *n = parse_value(&j, 0);
    if (n) { skip_ws(&j); if (*j.p) { jfail(&j, "extra text after the value"); n = 0; } }
    if (!n && !j.failed) jfail(&j, "invalid JSON");
    return n;
}

JNode *json_get(const JNode *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return 0;
    for (JNode *n = obj->first; n; n = n->next) if (n->key && !strcmp(n->key, key)) return n;
    return 0;
}

const char *json_str(const JNode *obj, const char *key) {
    JNode *n = json_get(obj, key);
    return n && n->type == J_STR ? n->str : 0;
}

long json_num(const JNode *obj, const char *key, long def) {
    JNode *n = json_get(obj, key);
    return n && n->type == J_NUM ? n->num : def;
}
