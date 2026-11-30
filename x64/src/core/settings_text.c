#include "settings_text.h"

static int is_name_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}
static int is_blank(char c) { return c == ' ' || c == '\t'; }

/* One parsed line */
typedef struct {
    const char *key; size_t key_len;
    const char *val; size_t val_len;
    size_t val_off;                         /* offset of the value inside the whole text */
    size_t next;                            /* offset of the following line */
    int valid;                              /* 1 if this line is a name=value setting */
} line_t;

static void parse_line(const char *t, size_t len, size_t pos, line_t *l) {
    size_t end = pos;
    while (end < len && t[end] != '\n') end++;
    l->next = end < len ? end + 1 : len;
    l->valid = 0;

    size_t line_end = end;
    if (line_end > pos && t[line_end - 1] == '\r') line_end--;

    size_t p = pos;
    while (p < line_end && is_blank(t[p])) p++;
    if (p >= line_end || t[p] == '#') return;

    size_t ks = p;
    while (p < line_end && is_name_char(t[p])) p++;
    size_t ke = p;
    if (ke == ks) return;
    while (p < line_end && is_blank(t[p])) p++;
    if (p >= line_end || t[p] != '=') return;
    p++;
    while (p < line_end && is_blank(t[p])) p++;
    size_t vs = p, ve = line_end;
    while (ve > vs && is_blank(t[ve - 1])) ve--;

    l->key = t + ks; l->key_len = ke - ks;
    l->val = t + vs; l->val_len = ve - vs;
    l->val_off = vs;
    l->valid = 1;
}

static int key_equals(const line_t *l, const char *key) {
    size_t i = 0;
    while (i < l->key_len && key[i] && key[i] == l->key[i]) i++;
    return i == l->key_len && key[i] == 0;
}

static int key_is_valid(const char *key) {
    if (!key || !*key) return 0;
    for (const char *p = key; *p; p++) if (!is_name_char(*p)) return 0;
    return 1;
}

int settings_text_get(const char *text, size_t len, const char *key, char *out, size_t cap) {
    line_t found; int have = 0;
    size_t pos = 0;
    while (pos < len) {
        line_t l;
        parse_line(text, len, pos, &l);
        if (l.valid && key_equals(&l, key)) { found = l; have = 1; }      /* the last one wins */
        pos = l.next;
    }
    if (!have) return -1;
    if (cap) {
        size_t n = found.val_len < cap - 1 ? found.val_len : cap - 1;
        for (size_t i = 0; i < n; i++) out[i] = found.val[i];
        out[n] = 0;
    }
    return (int)found.val_len;
}

int settings_text_each(const char *text, size_t len, settings_text_cb cb, void *ctx) {
    int count = 0;
    size_t pos = 0;
    while (pos < len) {
        line_t l;
        parse_line(text, len, pos, &l);
        if (l.valid) {
            char k[64], v[256];
            size_t kn = l.key_len < sizeof(k) - 1 ? l.key_len : sizeof(k) - 1;
            size_t vn = l.val_len < sizeof(v) - 1 ? l.val_len : sizeof(v) - 1;
            for (size_t i = 0; i < kn; i++) k[i] = l.key[i];
            for (size_t i = 0; i < vn; i++) v[i] = l.val[i];
            k[kn] = 0; v[vn] = 0;
            cb(k, v, ctx);
            count++;
        }
        pos = l.next;
    }
    return count;
}

long settings_text_set(const char *text, size_t len, const char *key, const char *value, char *out, size_t cap) {
    if (!key_is_valid(key) || !value) return -1;
    size_t vlen = 0;
    for (; value[vlen]; vlen++) if (value[vlen] == '\n' || value[vlen] == '\r') return -1;
    while (vlen && is_blank(value[vlen - 1])) vlen--;
    while (vlen && is_blank(*value)) { value++; vlen--; }

    /* find the last line that sets this key */
    size_t at = 0; int have = 0; size_t old_len = 0;
    size_t pos = 0;
    while (pos < len) {
        line_t l;
        parse_line(text, len, pos, &l);
        if (l.valid && key_equals(&l, key)) { at = l.val_off; old_len = l.val_len; have = 1; }
        pos = l.next;
    }

    size_t o = 0;
    if (have) {
        size_t new_len = len - old_len + vlen;
        if (new_len > cap) return -1;
        for (size_t i = 0; i < at; i++) out[o++] = text[i];
        for (size_t i = 0; i < vlen; i++) out[o++] = value[i];
        for (size_t i = at + old_len; i < len; i++) out[o++] = text[i];
        return (long)o;
    }

    size_t klen = 0;
    while (key[klen]) klen++;
    int need_nl = (len > 0 && text[len - 1] != '\n');
    size_t new_len = len + (need_nl ? 1 : 0) + klen + 1 + vlen + 1;
    if (new_len > cap) return -1;
    for (size_t i = 0; i < len; i++) out[o++] = text[i];
    if (need_nl) out[o++] = '\n';
    for (size_t i = 0; i < klen; i++) out[o++] = key[i];
    out[o++] = '=';
    for (size_t i = 0; i < vlen; i++) out[o++] = value[i];
    out[o++] = '\n';
    return (long)o;
}

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int word_is(const char *v, const char *w) {
    while (*w) { if (lower(*v) != *w) return 0; v++; w++; }
    return *v == 0;
}

int settings_parse_bool(const char *v, int def) {
    if (!v) return def;
    if (word_is(v, "y") || word_is(v, "yes") || word_is(v, "true") || word_is(v, "on") || word_is(v, "1")) return 1;
    if (word_is(v, "n") || word_is(v, "no") || word_is(v, "false") || word_is(v, "off") || word_is(v, "0")) return 0;
    return def;
}

long settings_parse_int(const char *v, long def, long min, long max) {
    if (!v || !*v) return def;
    int neg = 0;
    if (*v == '-') { neg = 1; v++; } else if (*v == '+') v++;
    if (*v < '0' || *v > '9') return def;
    long n = 0;
    for (; *v >= '0' && *v <= '9'; v++) { n = n * 10 + (*v - '0'); if (n > 1000000000L) n = 1000000000L; }
    if (*v) return def;                                    /* trailing junk: not a number */
    if (neg) n = -n;
    if (n < min) n = min;
    if (n > max) n = max;
    return n;
}

uint32_t settings_parse_color(const char *v, uint32_t def) {
    if (!v) return def;
    if (*v == '#') v++;
    uint32_t c = 0;
    int n = 0;
    for (; *v; v++, n++) {
        char ch = lower(*v);
        int d;
        if (ch >= '0' && ch <= '9') d = ch - '0';
        else if (ch >= 'a' && ch <= 'f') d = ch - 'a' + 10;
        else return def;
        c = (c << 4) | (uint32_t)d;
    }
    return n == 6 ? c : def;
}
