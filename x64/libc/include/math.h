#ifndef _MATH_H
#define _MATH_H
#define M_E 2.7182818284590452354
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_SQRT2 1.41421356237309504880
#define HUGE_VAL (__builtin_huge_val())
#define HUGE_VALF (__builtin_huge_valf())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))
#define FP_NAN 0
#define FP_INFINITE 1
#define FP_ZERO 2
#define FP_SUBNORMAL 3
#define FP_NORMAL 4
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define isnormal(x) __builtin_isnormal(x)
#define signbit(x) __builtin_signbit(x)
#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
typedef double double_t;
typedef float float_t;
#define D1(n) double n(double); float n##f(float);
#define D2(n) double n(double, double); float n##f(float, float);
D1(sin) D1(cos) D1(tan) D1(asin) D1(acos) D1(atan) D2(atan2)
D1(sinh) D1(cosh) D1(tanh) D1(asinh) D1(acosh) D1(atanh)
D1(exp) D1(exp2) D1(expm1) D1(log) D1(log2) D1(log10) D1(log1p) D2(pow)
D1(sqrt) D1(cbrt) D2(hypot)
D1(fabs) D1(floor) D1(ceil) D1(trunc) D1(round) D1(rint) D1(nearbyint) D2(fmod) D2(copysign) D2(fmin) D2(fmax) D2(remainder)
double frexp(double, int *); double ldexp(double, int); double scalbn(double, int);
double modf(double, double *);
long lround(double); long long llround(double); long lrint(double);
double nan(const char *);
float frexpf(float, int *); float ldexpf(float, int);
#undef D1
#undef D2
#endif
