#include "internal.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include <fcntl.h>
#include <unistd.h>
#include <inttypes.h>

/* ---- integer parsing ---- */
static unsigned long long parse_int(const char *s, char **end, int base, int *neg, int *ovf) {
    const char *p = s;
    unsigned long long v = 0;
    int any = 0;
    *neg = 0; *ovf = 0;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '-') { *neg = 1; p++; } else if (*p == '+') p++;
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && isxdigit((unsigned char)p[2])) { p += 2; base = 16; }
    else if (base == 0) base = (p[0] == '0') ? 8 : 10;
    if (base < 2 || base > 36) { if (end) *end = (char *)s; errno = EINVAL; return 0; }
    for (;; p++) {
        int d;
        if (isdigit((unsigned char)*p)) d = *p - '0';
        else if (isalpha((unsigned char)*p)) d = tolower((unsigned char)*p) - 'a' + 10;
        else break;
        if (d >= base) break;
        any = 1;
        if (v > (ULLONG_MAX - (unsigned)d) / (unsigned)base) *ovf = 1;
        else v = v * (unsigned)base + (unsigned)d;
    }
    if (end) *end = (char *)(any ? p : s);
    return v;
}

unsigned long long strtoull(const char *s, char **end, int base) {
    int neg, ovf;
    unsigned long long v = parse_int(s, end, base, &neg, &ovf);
    if (ovf) { errno = ERANGE; return ULLONG_MAX; }
    return neg ? -v : v;
}
long long strtoll(const char *s, char **end, int base) {
    int neg, ovf;
    unsigned long long v = parse_int(s, end, base, &neg, &ovf);
    if (ovf || (!neg && v > (unsigned long long)LLONG_MAX) || (neg && v > (unsigned long long)LLONG_MAX + 1)) {
        errno = ERANGE;
        return neg ? LLONG_MIN : LLONG_MAX;
    }
    return neg ? (long long)(0 - v) : (long long)v;
}
unsigned long strtoul(const char *s, char **e, int b) { return (unsigned long)strtoull(s, e, b); }
long strtol(const char *s, char **e, int b) { return (long)strtoll(s, e, b); }
intmax_t strtoimax(const char *s, char **e, int b) { return strtoll(s, e, b); }
uintmax_t strtoumax(const char *s, char **e, int b) { return strtoull(s, e, b); }
int atoi(const char *s) { return (int)strtol(s, NULL, 10); }
long atol(const char *s) { return strtol(s, NULL, 10); }
long long atoll(const char *s) { return strtoll(s, NULL, 10); }
double atof(const char *s) { return strtod(s, NULL); }

/* ---- floating-point parsing ----
 * Up to 19 significant digits are kept. Values with <= 15 digits and a small exponent are exact
 * (one rounding, in double). Everything else goes through 80-bit long double, which can be 1 ulp
 * off after the final rounding to double. */
static int ci_prefix(const char *s, const char *word) {
    int i = 0;
    while (word[i] && tolower((unsigned char)s[i]) == word[i]) i++;
    return word[i] ? 0 : i;
}

static long double pow10_ld(int e) {                /* e >= 0 */
    long double r = 1.0L, b = 10.0L;
    while (e) { if (e & 1) r *= b; b *= b; e >>= 1; }
    return r;
}

long double strtold(const char *s, char **end) {
    const char *p = s;
    int neg = 0;
    while (isspace((unsigned char)*p)) p++;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;

    int n;
    if ((n = ci_prefix(p, "infinity")) || (n = ci_prefix(p, "inf"))) {
        if (end) *end = (char *)(p + n);
        return neg ? -__builtin_infl() : __builtin_infl();
    }
    if ((n = ci_prefix(p, "nan"))) {
        p += n;
        if (*p == '(') { const char *q = p + 1; while (isalnum((unsigned char)*q) || *q == '_') q++; if (*q == ')') p = q + 1; }
        if (end) *end = (char *)p;
        return __builtin_nanl("");
    }

    /* hexadecimal float */
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && (isxdigit((unsigned char)p[2]) || (p[2] == '.' && isxdigit((unsigned char)p[3])))) {
        const char *q = p + 2;
        long double m = 0;
        int e2 = 0, any = 0, seen_dot = 0;
        for (;; q++) {
            if (*q == '.' && !seen_dot) { seen_dot = 1; continue; }
            if (!isxdigit((unsigned char)*q)) break;
            int d = isdigit((unsigned char)*q) ? *q - '0' : tolower((unsigned char)*q) - 'a' + 10;
            m = m * 16 + d;
            if (seen_dot) e2 -= 4;
            any = 1;
        }
        if (!any) { if (end) *end = (char *)s; return 0; }
        if (*q == 'p' || *q == 'P') {
            const char *r = q + 1;
            int en = 0, ev = 0;
            if (*r == '-') { en = 1; r++; } else if (*r == '+') r++;
            if (isdigit((unsigned char)*r)) {
                while (isdigit((unsigned char)*r)) { if (ev < 100000) ev = ev * 10 + (*r - '0'); r++; }
                e2 += en ? -ev : ev;
                q = r;
            }
        }
        if (end) *end = (char *)q;
        {                                              /* m *= 2^e2 */
            long double f = e2 > 0 ? 2.0L : 0.5L;
            for (int k = e2 < 0 ? -e2 : e2; k; k >>= 1) { if (k & 1) m *= f; f *= f; }
        }
        return neg ? -m : m;
    }

    unsigned long long m = 0;
    int digits = 0, dropped = 0, frac = 0, seen_dot = 0, any = 0;
    const char *q = p;
    for (;; q++) {
        if (*q == '.' && !seen_dot) { seen_dot = 1; continue; }
        if (!isdigit((unsigned char)*q)) break;
        any = 1;
        if (digits < 19) { if (m || *q != '0') digits++; m = m * 10 + (unsigned)(*q - '0'); if (seen_dot) frac++; }
        else { dropped++; if (seen_dot) { /* digit beyond precision after the point: ignored */ } }
    }
    if (!any) { if (end) *end = (char *)s; return 0; }
    int exp10 = 0;
    if (*q == 'e' || *q == 'E') {
        const char *r = q + 1;
        int en = 0, ev = 0;
        if (*r == '-') { en = 1; r++; } else if (*r == '+') r++;
        if (isdigit((unsigned char)*r)) {
            while (isdigit((unsigned char)*r)) { if (ev < 100000) ev = ev * 10 + (*r - '0'); r++; }
            exp10 = en ? -ev : ev;
            q = r;
        }
    }
    if (end) *end = (char *)q;
    exp10 += dropped - frac;
    if (m == 0) return neg ? -0.0L : 0.0L;

    static const double p10[23] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14,
                                    1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    long double r;
    if (m < (1ULL << 53) && exp10 >= -22 && exp10 <= 22) {
        double d = (double)m;
        d = exp10 < 0 ? d / p10[-exp10] : d * p10[exp10];
        r = d;
    } else {
        r = (long double)m;
        if (exp10 > 5000) exp10 = 5000;
        if (exp10 < -5000) exp10 = -5000;
        if (exp10 < 0) r /= pow10_ld(-exp10); else r *= pow10_ld(exp10);
    }
    return neg ? -r : r;
}

double strtod(const char *s, char **end) {
    long double v = strtold(s, end);
    if (v > __DBL_MAX__ || v < -__DBL_MAX__) {
        const char *t = s;
        while (isspace((unsigned char)*t)) t++;
        if (*t == '-' || *t == '+') t++;
        if (!__builtin_isinf(v) || ci_prefix(t, "inf") == 0) errno = ERANGE;
        return (double)v;
    }
    double d = (double)v;
    if (v != 0 && (d == 0 || (d > -__DBL_MIN__ && d < __DBL_MIN__ && (long double)d != v))) errno = ERANGE;   /* underflow */
    return d;
}
float strtof(const char *s, char **end) { return (float)strtod(s, end); }

/* ---- arithmetic ---- */
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
long long llabs(long long x) { return x < 0 ? -x : x; }
div_t div(int a, int b) { div_t r = { a / b, a % b }; return r; }
ldiv_t ldiv(long a, long b) { ldiv_t r = { a / b, a % b }; return r; }
lldiv_t lldiv(long long a, long long b) { lldiv_t r = { a / b, a % b }; return r; }

/* ---- random numbers (xorshift64*; not for cryptography: use getrandom) ---- */
static unsigned long long rand_state = 0x9E3779B97F4A7C15ULL;
void srand(unsigned seed) { rand_state = ((unsigned long long)seed << 32 | seed) ^ 0x9E3779B97F4A7C15ULL; if (!rand_state) rand_state = 1; }
int rand(void) {
    rand_state ^= rand_state >> 12;
    rand_state ^= rand_state << 25;
    rand_state ^= rand_state >> 27;
    return (int)((rand_state * 0x2545F4914F6CDD1DULL) >> 33);
}

/* ---- sorting and searching ---- */
static void swap_bytes(char *a, char *b, size_t w) {
    while (w >= 8) { uint64_t t = *(uint64_t *)a; *(uint64_t *)a = *(uint64_t *)b; *(uint64_t *)b = t; a += 8; b += 8; w -= 8; }
    while (w--) { char t = *a; *a++ = *b; *b++ = t; }
}

typedef int (*cmpfn)(const void *, const void *);

static void sift_down(char *base, size_t w, size_t n, size_t i, cmpfn cmp) {
    for (;;) {
        size_t l = 2 * i + 1, big = i;
        if (l < n && cmp(base + l * w, base + big * w) > 0) big = l;
        if (l + 1 < n && cmp(base + (l + 1) * w, base + big * w) > 0) big = l + 1;
        if (big == i) return;
        swap_bytes(base + i * w, base + big * w, w);
        i = big;
    }
}
static void heap_sort(char *base, size_t n, size_t w, cmpfn cmp) {
    for (size_t i = n / 2; i-- > 0;) sift_down(base, w, n, i, cmp);
    for (size_t e = n; e-- > 1;) { swap_bytes(base, base + e * w, w); sift_down(base, w, e, 0, cmp); }
}
static void insertion(char *base, size_t n, size_t w, cmpfn cmp) {
    for (size_t i = 1; i < n; i++)
        for (size_t j = i; j > 0 && cmp(base + (j - 1) * w, base + j * w) > 0; j--) swap_bytes(base + (j - 1) * w, base + j * w, w);
}
static void quick(char *base, size_t n, size_t w, cmpfn cmp, int depth) {
    while (n > 16) {
        if (depth-- == 0) { heap_sort(base, n, w, cmp); return; }
        char *a = base, *m = base + (n / 2) * w, *z = base + (n - 1) * w;
        if (cmp(a, m) > 0) swap_bytes(a, m, w);
        if (cmp(m, z) > 0) { swap_bytes(m, z, w); if (cmp(a, m) > 0) swap_bytes(a, m, w); }
        swap_bytes(m, z - w, w);                       /* pivot goes to n-2 */
        char *pivot = z - w;
        size_t i = 0, j = n - 2;
        for (;;) {
            while (cmp(base + ++i * w, pivot) < 0) ;
            while (j > 0 && cmp(base + --j * w, pivot) > 0) ;
            if (i >= j) break;
            swap_bytes(base + i * w, base + j * w, w);
        }
        swap_bytes(base + i * w, pivot, w);
        size_t left = i, right = n - i - 1;
        if (left < right) { quick(base, left, w, cmp, depth); base += (i + 1) * w; n = right; }
        else { quick(base + (i + 1) * w, right, w, cmp, depth); n = left; }
    }
    insertion(base, n, w, cmp);
}
void qsort(void *base, size_t n, size_t w, cmpfn cmp) {
    if (n < 2 || w == 0) return;
    int depth = 0;
    for (size_t k = n; k; k >>= 1) depth += 2;
    quick(base, n, w, cmp, depth);
}
void *bsearch(const void *key, const void *base, size_t n, size_t w, cmpfn cmp) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char *p = (const char *)base + mid * w;
        int c = cmp(key, p);
        if (c == 0) return (void *)p;
        if (c < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}

/* ---- odds and ends ---- */
int system(const char *cmd) {
    if (!cmd) return 0;                  /* there is no command interpreter to run */
    errno = ENOSYS;
    return -1;
}
int mblen(const char *s, size_t n) { (void)n; return s ? (*s ? 1 : 0) : 0; }

int mkstemp(char *tmpl) {
    size_t l = strlen(tmpl);
    if (l < 6 || strcmp(tmpl + l - 6, "XXXXXX")) { errno = EINVAL; return -1; }
    static const char cs[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    for (int tries = 0; tries < 100; tries++) {
        unsigned char rnd[6];
        if (__sc3(SYS_getrandom, rnd, 6, 0) != 6) for (int i = 0; i < 6; i++) rnd[i] = (unsigned char)rand();
        for (int i = 0; i < 6; i++) tmpl[l - 6 + i] = cs[rnd[i] % (sizeof(cs) - 1)];
        int fd = open(tmpl, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST) return fd;
    }
    return -1;
}
