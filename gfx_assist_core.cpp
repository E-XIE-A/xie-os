// XIE Assistant brain, part 1: tiny string helpers, a calculator (own maths, no libm) and the unit converter.
// This file and gfx_assist_nlu.cpp contain NO operating-system code, so the host unit tests compile them with plain g++.
#include "gfx_assist.h"

AssistSecurity g_security = { 1, 0, 0, 0, 0, 0, "" };

// ---------- string helpers (no libc in the kernel) ----------
int  as_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
void as_cpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
bool as_eq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
char as_lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

// ---------- maths on doubles (the x87 FPU does + - * /; everything else is written here) ----------
static const double PI = 3.14159265358979323846, LN2 = 0.69314718055994530942;
static double d_abs(double x) { return x < 0 ? -x : x; }
static double d_floor(double x) {                       // largest whole number <= x
    if (x >= 4e15 || x <= -4e15) return x;
    long long i = (long long)x; double d = (double)i;
    return d > x ? d - 1 : d;
}
static double d_sqrt(double x) {                        // Newton's method after scaling x into [0.25, 4)
    if (x <= 0) return 0;
    int e = 0;
    while (x >= 4) { x *= 0.25; e++; }
    while (x < 0.25) { x *= 4; e--; }
    double g = 1;
    for (int i = 0; i < 8; i++) g = 0.5 * (g + x / g);
    while (e > 0) { g *= 2; e--; }
    while (e < 0) { g *= 0.5; e++; }
    return g;
}
static double d_exp(double x) {                         // e^x = 2^k * e^r with a small r, Taylor series
    if (x > 700) return 1e300;
    if (x < -700) return 0;
    double kf = d_floor(x / LN2 + 0.5); int k = (int)kf;
    double r = x - kf * LN2, term = 1, sum = 1;
    for (int i = 1; i < 16; i++) { term = term * r / i; sum += term; }
    while (k > 0) { sum *= 2; k--; }
    while (k < 0) { sum *= 0.5; k++; }
    return sum;
}
static double d_ln(double x) {                          // ln x = k*ln2 + 2*atanh((m-1)/(m+1))
    int k = 0;
    while (x >= 1.5) { x *= 0.5; k++; }
    while (x < 0.75) { x *= 2; k--; }
    double s = (x - 1) / (x + 1), s2 = s * s, t = s, sum = 0;
    for (int i = 1; i < 40; i += 2) { sum += t / i; t *= s2; }
    return 2 * sum + k * LN2;
}
static double d_pow(double a, double b) {
    double fb = d_floor(b);
    if (fb == b && d_abs(b) <= 100000) {                // whole exponent: repeated squaring
        long n = (long)d_abs(b); double r = 1, p = a;
        while (n) { if (n & 1) r *= p; p *= p; n >>= 1; }
        return b < 0 ? 1 / r : r;
    }
    return d_exp(b * d_ln(a));
}
static double d_sin_deg(double d) {                     // sine of an angle in degrees
    d = d - 360 * d_floor(d / 360);                     // 0..360
    if (d > 180) d -= 360;                              // -180..180
    if (d > 90) d = 180 - d;
    if (d < -90) d = -180 - d;
    double r = d * PI / 180, r2 = r * r, term = r, sum = r;
    for (int i = 1; i < 12; i++) { term = -term * r2 / ((2 * i) * (2 * i + 1)); sum += term; }
    return sum;
}

// ---------- number -> text ----------
int assist_format_number(double v, char* out, int max) {
    char t[48]; int n = 0;
    if (v != v) { as_cpy(out, "not a number", max); return as_len(out); }
    if (v < 0) { t[n++] = '-'; v = -v; }
    if (v < 1e-9) v = 0;
    if (v >= 1e15) {                                     // scientific: 1.5e+20
        int e = 0; while (v >= 10 && e < 300) { v /= 10; e++; }
        double ip = d_floor(v); t[n++] = (char)('0' + (int)ip);
        long fr = (long)((v - ip) * 100000 + 0.5);
        if (fr > 0) { t[n++] = '.'; char f[6]; for (int i = 4; i >= 0; i--) { f[i] = (char)('0' + fr % 10); fr /= 10; } int l = 5; while (l > 0 && f[l - 1] == '0') l--; for (int i = 0; i < l; i++) t[n++] = f[i]; }
        t[n++] = 'e'; t[n++] = '+'; if (e >= 100) t[n++] = (char)('0' + e / 100); t[n++] = (char)('0' + (e / 10) % 10); t[n++] = (char)('0' + e % 10);
        t[n] = 0; as_cpy(out, t, max); return as_len(out);
    }
    double ip = d_floor(v); long fr = (long)((v - ip) * 1000000 + 0.5);
    if (fr >= 1000000) { ip += 1; fr -= 1000000; }
    char dg[20]; int nd = 0; double q = ip;
    if (q < 1) dg[nd++] = '0';
    while (q >= 1 && nd < 19) { double nq = d_floor(q / 10); dg[nd++] = (char)('0' + (int)(q - nq * 10)); q = nq; }
    while (nd) t[n++] = dg[--nd];
    if (fr > 0) {
        char f[7]; for (int i = 5; i >= 0; i--) { f[i] = (char)('0' + fr % 10); fr /= 10; }
        int l = 6; while (l > 0 && f[l - 1] == '0') l--;
        t[n++] = '.'; for (int i = 0; i < l; i++) t[n++] = f[i];
    }
    t[n] = 0; as_cpy(out, t, max); return as_len(out);
}

// ---------- calculator: recursive descent ----------
// expr := term (('+'|'-') term)* ; term := unary (('*'|'/'|'%'|'@') unary | implicit multiplication)* ; unary := '-' unary | power
// power := postfix ('^' unary)? ; postfix := primary ('%' | '!')* ; primary := number | '(' expr ')' | func unary | pi | e
static const char* cp; static const char* cerr; static int cdepth;
static void cskip() { while (*cp == ' ') cp++; }
static bool operand_start(const char* p) { while (*p == ' ') p++; return (*p >= '0' && *p <= '9') || *p == '.' || *p == '(' || (*p >= 'a' && *p <= 'z'); }
static double c_expr();
static bool is_func(const char* p, const char* name) { int n = as_len(name); for (int i = 0; i < n; i++) if (p[i] != name[i]) return false; return !(p[n] >= 'a' && p[n] <= 'z'); }
static double c_primary() {
    cskip();
    if (++cdepth > 40) { cerr = "That is nested too deeply for me."; cdepth--; return 0; }
    double v = 0;
    if (*cp == '(') { cp++; v = c_expr(); cskip(); if (*cp == ')') cp++; else if (!cerr) cerr = "A bracket is left open."; }
    else if ((*cp >= '0' && *cp <= '9') || *cp == '.') {
        while (*cp >= '0' && *cp <= '9') v = v * 10 + (*cp++ - '0');
        if (*cp == '.') { cp++; double s = 0.1; while (*cp >= '0' && *cp <= '9') { v += (*cp++ - '0') * s; s *= 0.1; } }
    } else if (*cp >= 'a' && *cp <= 'z') {
        const char* p = cp;
        if (is_func(p, "pi")) { cp += 2; v = PI; }
        else if (is_func(p, "e")) { cp += 1; v = 2.718281828459045; }
        else {
            static const char* const fn[] = { "sqrt", "sin", "cos", "tan", "log", "ln", "abs", "exp" };
            int f = -1; for (int i = 0; i < 8; i++) if (is_func(p, fn[i])) { f = i; cp += as_len(fn[i]); break; }
            if (f < 0) { cerr = "I do not know that function."; cdepth--; return 0; }
            // (cp is now just after the function name; the argument follows)
            cskip(); double a;
            if (*cp == '(') { cp++; a = c_expr(); cskip(); if (*cp == ')') cp++; else if (!cerr) cerr = "A bracket is left open."; }
            else { bool neg = false; if (*cp == '-') { neg = true; cp++; } cskip();
                   // argument without brackets: a primary (so "sqrt 16 + 9" is 4 + 9)
                   cdepth--; double sub = c_primary(); cdepth++; a = neg ? -sub : sub; }
            switch (f) {
            case 0: if (a < 0) cerr = "No real square root of a negative number."; v = d_sqrt(a); break;
            case 1: v = d_sin_deg(a); break;
            case 2: v = d_sin_deg(a + 90); break;
            case 3: { double c = d_sin_deg(a + 90); if (d_abs(c) < 1e-12) { cerr = "Tangent is undefined there."; v = 0; } else v = d_sin_deg(a) / c; break; }
            case 4: if (a <= 0) { cerr = "Logs need a positive number."; v = 0; } else v = d_ln(a) / 2.302585092994046; break;
            case 5: if (a <= 0) { cerr = "Logs need a positive number."; v = 0; } else v = d_ln(a); break;
            case 6: v = d_abs(a); break;
            default: v = d_exp(a);
            }
        }
    } else { if (!cerr) cerr = "I expected a number there."; }
    cdepth--;
    return v;
}
static double c_unary();
static double c_postfix() {
    double v = c_primary();
    for (;;) {
        cskip();
        if (*cp == '!') { cp++; if (v < 0 || v > 170 || v != d_floor(v)) { cerr = "Factorial needs a whole number from 0 to 170."; return 0; } double f = 1; for (int i = 2; i <= (int)v; i++) f *= i; v = f; }
        else if (*cp == '%' && !operand_start(cp + 1)) { cp++; v /= 100; }
        else break;
    }
    return v;
}
static double c_power() {
    double b = c_postfix(); cskip();
    if (*cp == '^') {
        cp++; double e = c_unary();
        if (b == 0 && e < 0) { cerr = "Zero to a negative power? That divides by zero."; return 0; }
        if (b < 0 && e != d_floor(e)) { cerr = "A negative number to a fractional power is not real."; return 0; }
        if (b < 0) { double r = d_pow(-b, e); return (((long long)e) & 1) ? -r : r; }
        return b == 0 ? 0 : d_pow(b, e);
    }
    return b;
}
static double c_unary() { cskip(); if (*cp == '-') { cp++; return -c_unary(); } if (*cp == '+') { cp++; return c_unary(); } return c_power(); }
static double c_term() {
    double v = c_unary();
    for (;;) {
        cskip();
        if (cerr) return v;
        if (*cp == '*' || *cp == '@') { cp++; v *= c_unary(); }
        else if (*cp == '/') { cp++; double d = c_unary(); if (d == 0) { cerr = "That divides by zero. Bold, but no."; return 0; } v /= d; }
        else if (*cp == '%') { cp++; double d = c_unary(); if (d == 0) { cerr = "Modulo zero is not a thing."; return 0; } v = v - d * d_floor(v / d); }
        else if (operand_start(cp) && *cp != ')') v *= c_unary();         // implicit multiplication: 2(3+4), 2pi
        else break;
    }
    return v;
}
static double c_expr() {
    double v = c_term();
    for (;;) {
        cskip();
        if (cerr) return v;
        if (*cp == '+') { cp++; v += c_term(); }
        else if (*cp == '-') { cp++; v -= c_term(); }
        else break;
    }
    return v;
}
bool assist_calc(const char* expr, double* result, const char** error) {
    cp = expr; cerr = 0; cdepth = 0;
    double v = c_expr(); cskip();
    if (!cerr && *cp) cerr = "I could not read all of that expression.";
    if (!cerr && (v != v || v > 1e300 || v < -1e300)) cerr = "That number is too big for me.";
    if (cerr) { if (error) *error = cerr; return false; }
    if (d_abs(v) < 1e-12) v = 0;
    *result = v; return true;
}
