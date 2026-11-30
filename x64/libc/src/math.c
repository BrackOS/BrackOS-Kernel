/* libm for x86-64. Transcendental functions use the x87 unit with 80-bit intermediates, so results
 * are accurate to about 1 ulp. sin/cos/tan are only accurate for |x| below about 1e15. */
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

typedef long double ld;
static const ld LN2 = 0.693147180559945309417232121458176568L;

static uint64_t bits_of(double x) { uint64_t b; memcpy(&b, &x, 8); return b; }
static double from_bits(uint64_t b) { double x; memcpy(&x, &b, 8); return x; }

double fabs(double x) { return from_bits(bits_of(x) & ~(1ULL << 63)); }
double copysign(double x, double y) { return from_bits((bits_of(x) & ~(1ULL << 63)) | (bits_of(y) & (1ULL << 63))); }
double nan(const char *s) { (void)s; return __builtin_nan(""); }
double sqrt(double x) { double r; __asm__("sqrtsd %1, %0" : "=x"(r) : "x"(x)); return r; }

double trunc(double x) {
    uint64_t b = bits_of(x);
    int e = (int)((b >> 52) & 0x7FF) - 1023;
    if (e >= 52) return x;                              /* already integral, inf or nan */
    if (e < 0) return from_bits(b & (1ULL << 63));      /* |x| < 1 -> +-0 */
    return from_bits(b & ~((1ULL << (52 - e)) - 1));
}
double floor(double x) { double t = trunc(x); return (x < t) ? t - 1.0 : t; }
double ceil(double x) { double t = trunc(x); return (x > t) ? t + 1.0 : t; }
double round(double x) { double t = trunc(x); if (fabs(x - t) >= 0.5) t += copysign(1.0, x); return t; }
double rint(double x) {
    if (!(fabs(x) < 4503599627370496.0)) return x;
    double r;
    __asm__("fldl %1\n frndint\n fstpl %0" : "=m"(r) : "m"(x));
    return r == 0 ? copysign(0.0, x) : r;
}
double nearbyint(double x) { return rint(x); }
long lround(double x) { return (long)round(x); }
long long llround(double x) { return (long long)round(x); }
long lrint(double x) { return (long)rint(x); }

double fmod(double x, double y) {
    if (y == 0 || __builtin_isinf(x) || x != x || y != y) return __builtin_nan("");
    if (__builtin_isinf(y)) return x;
    ld a = x, b = fabs(y);
    __asm__("1: fprem\n fnstsw %%ax\n testb $4, %%ah\n jnz 1b" : "+t"(a) : "u"(b) : "ax", "cc");
    double r = (double)a;
    return r == 0 ? copysign(0.0, x) : r;
}
double remainder(double x, double y) {
    if (y == 0 || __builtin_isinf(x) || x != x || y != y) return __builtin_nan("");
    if (__builtin_isinf(y)) return x;
    ld a = x, b = y;
    __asm__("1: fprem1\n fnstsw %%ax\n testb $4, %%ah\n jnz 1b" : "+t"(a) : "u"(b) : "ax", "cc");
    return (double)a;
}
double fmin(double a, double b) { return a != a ? b : (b != b ? a : (a < b ? a : b)); }
double fmax(double a, double b) { return a != a ? b : (b != b ? a : (a > b ? a : b)); }

double frexp(double x, int *e) {
    uint64_t b = bits_of(x);
    int ex = (int)((b >> 52) & 0x7FF);
    if (ex == 0x7FF || x == 0) { *e = 0; return x; }
    if (ex == 0) { x *= 18014398509481984.0; b = bits_of(x); ex = (int)((b >> 52) & 0x7FF) - 54; }  /* subnormal: scale by 2^54 */
    *e = ex - 1022;
    return from_bits((b & ~(0x7FFULL << 52)) | (1022ULL << 52));
}
static ld scale2(ld x, int n) {                         /* x * 2^n using fscale */
    ld r;
    ld nn = n;
    __asm__("fscale" : "=t"(r) : "0"(x), "u"(nn));
    return r;
}
double ldexp(double x, int n) {
    if (x == 0 || __builtin_isinf(x) || x != x) return x;
    if (n > 5000) n = 5000;
    if (n < -5000) n = -5000;
    return (double)scale2(x, n);
}
double scalbn(double x, int n) { return ldexp(x, n); }
double modf(double x, double *ip) {
    if (__builtin_isinf(x)) { *ip = x; return copysign(0.0, x); }
    double t = trunc(x);
    *ip = t;
    return x != x ? x : copysign(x - t, x);
}

/* 2^t for a long double t, via f2xm1 and fscale */
static ld exp2_ld(ld t) {
    if (t > 20000) return __builtin_infl();
    if (t < -20000) return 0;
    ld ip;
    __asm__("frndint" : "=t"(ip) : "0"(t));
    ld fr = t - ip, m;
    __asm__("f2xm1" : "=t"(m) : "0"(fr));
    return scale2(1 + m, (int)ip);
}
static ld log2_ld(ld x) { ld r; __asm__("fld1\n fxch\n fyl2x" : "=t"(r) : "0"(x) : "st(1)"); return r; }

double exp2(double x) { return (double)exp2_ld(x); }
double exp(double x) {
    if (x != x) return x;
    if (x > 709.8) return __builtin_inf();
    if (x < -745.2) return 0.0;
    return (double)exp2_ld((ld)x * 1.44269504088896340735992468100189214L);
}
double expm1(double x) {
    if (x != x) return x;
    ld t = (ld)x * 1.44269504088896340735992468100189214L;
    if (t > -1 && t < 1) { ld m; __asm__("f2xm1" : "=t"(m) : "0"(t)); return (double)m; }
    return exp(x) - 1.0;
}
double log(double x) {
    if (x != x || x == __builtin_inf()) return x;
    if (x < 0) return __builtin_nan("");
    if (x == 0) return -__builtin_inf();
    return (double)(log2_ld(x) * LN2);
}
double log2(double x) {
    if (x != x || x == __builtin_inf()) return x;
    if (x < 0) return __builtin_nan("");
    if (x == 0) return -__builtin_inf();
    return (double)log2_ld(x);
}
double log10(double x) {
    if (x != x || x == __builtin_inf()) return x;
    if (x < 0) return __builtin_nan("");
    if (x == 0) return -__builtin_inf();
    ld r;
    __asm__("fldlg2\n fxch\n fyl2x" : "=t"(r) : "0"((ld)x) : "st(1)");
    return (double)r;
}
double log1p(double x) {
    if (x != x) return x;
    if (x < -1) return __builtin_nan("");
    if (x == -1) return -__builtin_inf();
    if (fabs(x) < 0.29) { ld r; __asm__("fldln2\n fxch\n fyl2xp1" : "=t"(r) : "0"((ld)x) : "st(1)"); return (double)r; }
    return log(1.0 + x);
}

static int is_int(double y) { return y == trunc(y); }
static int is_odd_int(double y) { return fabs(y) < 9007199254740992.0 && is_int(y) && fmod(y, 2.0) != 0; }

double pow(double x, double y) {
    if (y == 0 || x == 1) return 1.0;
    if (x != x || y != y) return __builtin_nan("");
    if (x == 0) {
        if (y < 0) return is_odd_int(y) ? copysign(__builtin_inf(), x) : __builtin_inf();
        return is_odd_int(y) ? x : 0.0;
    }
    if (__builtin_isinf(y)) {
        double ax = fabs(x);
        if (ax == 1) return 1.0;
        return ((ax > 1) == (y > 0)) ? __builtin_inf() : 0.0;
    }
    if (__builtin_isinf(x)) {
        int odd = is_odd_int(y);
        if (x > 0) return y > 0 ? __builtin_inf() : 0.0;
        if (y > 0) return odd ? -__builtin_inf() : __builtin_inf();
        return odd ? -0.0 : 0.0;
    }
    int neg = 0;
    if (x < 0) {
        if (!is_int(y)) return __builtin_nan("");
        neg = is_odd_int(y);
        x = -x;
    }
    ld r;
    if (is_int(y) && fabs(y) <= 2147483647.0) {         /* integer power: exact for small results */
        long n = (long)fabs(y);
        ld base = x, acc = 1;
        while (n) { if (n & 1) acc *= base; base *= base; n >>= 1; }
        r = y < 0 ? 1 / acc : acc;
    } else {
        r = exp2_ld((ld)y * log2_ld(x));
    }
    double d = (double)r;
    return neg ? -d : d;
}

/* Reduce x to r in [-pi/4, pi/4] and quadrant n (mod 4). pi/2 is carried as three constants (>120 bits),
 * which keeps the result accurate for |x| up to about 3e9; beyond that the x87 reduction is used. */
static ld reduce(double x, int *quad) {
    if (fabs(x) > 3.0e9) {
        ld a = x, r;
        if (fabs(x) >= 9.2e18) a = fmod(x, 6.283185307179586);
        __asm__("fprem1" : "+t"(a) : "u"((ld)6.283185307179586476925286766559L) : "cc");   /* one pass is enough to get below 2^63 */
        r = a; *quad = 0; return r;
    }
    ld xl = x, nl;
    __asm__("frndint" : "=t"(nl) : "0"(xl * 0.636619772367581343075535053490057L));
    ld r = xl - nl * 0x1921fb544p-32L;
    r -= nl * 0x42d18469p-64L;
    r -= nl * 0x898cc51701b839a2p-128L;
    *quad = (int)((long long)nl & 3);
    return r;
}
static ld sin_ld(ld r) { ld o; __asm__("fsin" : "=t"(o) : "0"(r)); return o; }
static ld cos_ld(ld r) { ld o; __asm__("fcos" : "=t"(o) : "0"(r)); return o; }

double sin(double x) {
    if (x != x || __builtin_isinf(x)) return __builtin_nan("");
    if (x == 0) return x;
    int q; ld r = reduce(x, &q);
    switch (q) { case 0: return (double)sin_ld(r); case 1: return (double)cos_ld(r); case 2: return (double)-sin_ld(r); default: return (double)-cos_ld(r); }
}
double cos(double x) {
    if (x != x || __builtin_isinf(x)) return __builtin_nan("");
    int q; ld r = reduce(x, &q);
    switch (q) { case 0: return (double)cos_ld(r); case 1: return (double)-sin_ld(r); case 2: return (double)-cos_ld(r); default: return (double)sin_ld(r); }
}
double tan(double x) {
    if (x != x || __builtin_isinf(x)) return __builtin_nan("");
    if (x == 0) return x;
    int q; ld r = reduce(x, &q);
    ld t = sin_ld(r) / cos_ld(r);
    return (double)((q & 1) ? -1 / t : t);
}
static ld atan2_ld(ld y, ld x) {
    ld r;
    __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}
static ld sqrt_ld(ld x) { ld r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
double atan2(double y, double x) { return (double)atan2_ld(y, x); }
double atan(double x) { return atan2(x, 1.0); }
double asin(double x) {
    if (x != x || fabs(x) > 1) return __builtin_nan("");
    ld xl = x;
    return (double)atan2_ld(xl, sqrt_ld((1 - xl) * (1 + xl)));
}
double acos(double x) {
    if (x != x || fabs(x) > 1) return __builtin_nan("");
    ld xl = x;
    return (double)atan2_ld(sqrt_ld((1 - xl) * (1 + xl)), xl);
}
double sinh(double x) { if (fabs(x) < 1e-5) return x; double e = exp(x); return (e - 1 / e) / 2; }
double cosh(double x) { double e = exp(x); return (e + 1 / e) / 2; }
double tanh(double x) {
    if (fabs(x) < 1e-5) return x;
    if (x > 20) return 1.0;
    if (x < -20) return -1.0;
    double e = expm1(2 * x);
    return e / (e + 2);
}
double asinh(double x) { double a = fabs(x); if (a > 1e8) return copysign(log(a) + M_LN2, x); double r = log1p(a + a * a / (1 + sqrt(1 + a * a))); return copysign(r, x); }
double acosh(double x) { if (x < 1) return __builtin_nan(""); return log(x + sqrt(x * x - 1)); }
double atanh(double x) { double a = fabs(x); return copysign(0.5 * log1p(2 * a / (1 - a)), x); }
double hypot(double x, double y) {
    if (__builtin_isinf(x) || __builtin_isinf(y)) return __builtin_inf();
    ld a = x, b = y, s = a * a + b * b, r;
    __asm__("fsqrt" : "=t"(r) : "0"(s));
    return (double)r;
}
double cbrt(double x) {
    if (x == 0 || x != x || __builtin_isinf(x)) return x;
    double a = fabs(x);
    double r = (double)exp2_ld(log2_ld(a) / 3);
    r = r - (r * r * r - a) / (3 * r * r);              /* one Newton step */
    return copysign(r, x);
}

#define F1(n) float n##f(float x) { return (float)n((double)x); }
#define F2(n) float n##f(float x, float y) { return (float)n((double)x, (double)y); }
F1(sin) F1(cos) F1(tan) F1(asin) F1(acos) F1(atan) F2(atan2)
F1(sinh) F1(cosh) F1(tanh) F1(asinh) F1(acosh) F1(atanh)
F1(exp) F1(exp2) F1(expm1) F1(log) F1(log2) F1(log10) F1(log1p) F2(pow)
F1(sqrt) F1(cbrt) F2(hypot) F1(fabs) F1(floor) F1(ceil) F1(trunc) F1(round) F1(rint) F1(nearbyint)
F2(fmod) F2(copysign) F2(fmin) F2(fmax) F2(remainder)
float frexpf(float x, int *e) { return (float)frexp((double)x, e); }
float ldexpf(float x, int n) { return (float)ldexp((double)x, n); }
