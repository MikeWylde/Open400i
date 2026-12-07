#ifndef _MATH_H
#define _MATH_H
#define HUGE_VAL (1e308 * 10)
#define INFINITY (1e308f * 10)
#define NAN (0.0 / 0.0)
double fabs(double x);
double floor(double x);
double ceil(double x);
double fmod(double x, double y);
double sqrt(double x);
double pow(double x, double y);
double ldexp(double x, int e);
double frexp(double x, int *e);
double modf(double x, double *ip);
double log(double x);
double log10(double x);
double log2(double x);
double exp(double x);
double sin(double x);
double cos(double x);
double tan(double x);
double atan(double x);
double atan2(double y, double x);
double asin(double x);
double acos(double x);
double sinh(double x);
double cosh(double x);
double tanh(double x);
double round(double x);
double trunc(double x);
double hypot(double x, double y);
int isnan(double x);
int isinf(double x);
int isfinite(double x);
double fmin(double x, double y);
double fmax(double x, double y);
double cbrt(double x);
double expm1(double x);
double log1p(double x);
long lround(double x);
#define M_PI 3.14159265358979323846
#define M_E 2.7182818284590452354
#endif
