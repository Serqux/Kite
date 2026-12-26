/* sbuf.c — arena string buffer + the shared shortest-round-trip f64 formatter
 * (spec §5.5: integral values print as "5.0", shortest decimal that
 * round-trips).
 *
 * FORTIFY-SAFE FORMATTING (why this file looks the way it does)
 * ------------------------------------------------------------------
 * Some distro toolchains (notably Fedora's GCC, which defines
 * _FORTIFY_SOURCE by default whenever -O1+ is set) rewrite every
 * snprintf into the checked __snprintf_chk builtin. That builtin is
 * declared with a NON-NULL destination, so GCC's format checking
 * (-Wformat-truncation, included in -Wall) runs value-range analysis on
 * the destination pointer. A raw, unchecked `(char *buf, size_t cap)`
 * parameter pair provably *may* be NULL, and the build fails with
 *   error: null destination pointer [-Werror=format-truncation=]
 * Toolchains without default fortify (e.g. Debian's) never run that
 * analysis, which is why this compiled clean in CI and failed locally.
 *
 * Policy in this file, applied everywhere:
 *   1. guard the (buf, cap) contract before first use, and
 *   2. format into a fixed-size STACK staging buffer (never NULL, size
 *      known), then copy once into the caller's buffer with a single
 *      bounded snprintf.
 * No snprintf in this file ever receives a possibly-NULL destination or
 * a zero capacity, at any fortify level.
 */
#include "sbuf.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- SB growth
 * Arena-backed growth: on overflow we allocate a doubled block and copy;
 * the old block becomes unreachable waste — exactly what the arena is
 * for (no realloc, no free; malloc lives only in arena.c). */

static void sb_reserve(SB *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t ncap = b->cap ? b->cap : 64;
    while (b->len + extra + 1 > ncap) ncap *= 2;
    char *np = arena_alloc(b->a, ncap, 1);
    if (b->len) memcpy(np, b->p, b->len);
    np[b->len] = '\0';
    b->p = np;
    b->cap = ncap;
}

void sb_init(SB *b, Arena *a) {
    b->a = a;
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
    sb_reserve(b, 0); /* ensure a non-NULL buffer from the start */
}

void sb_putc(SB *b, char c) {
    sb_reserve(b, 1);
    b->p[b->len++] = c;
    b->p[b->len] = '\0';
}

void sb_putn(SB *b, const char *s, size_t n) {
    sb_reserve(b, n);
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

void sb_puts(SB *b, const char *s) { sb_putn(b, s, strlen(s)); }

/* sb_printf — formatted append.
 *
 * The classic length-probe idiom (vsnprintf(NULL, 0, fmt, ap)) is legal
 * C but is precisely the NULL-destination pattern fortify objects to,
 * so it is banned here. Instead: format into a stack staging buffer.
 * Invariant: every call site in kitec formats a short string (diagnostic
 * line, IR instruction, s-expression fragment — all well under 512
 * bytes); if a future call site needs more, revisit this constant.
 */
void sb_printf(SB *b, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return; /* encoding error: append nothing */
    sb_putn(b, buf, (size_t)n < sizeof buf - 1 ? (size_t)n : sizeof buf - 1);
}

/* ---------------------------------------------- kite_f64_shortest (§5.5)
 * Shortest decimal that reads back as the same double: try %.*g with
 * increasing precision until strtod round-trips. Integral results get
 * ".0" appended (5 -> "5.0") unless they use an exponent ("1e+100" is
 * left alone). inf/-inf/nan print verbatim. Deterministic: pure double
 * <-> string conversion, no locale dependency.
 *
 * Contract: buf != NULL and cap >= 32 recommended (the longest "%.17g"
 * form is 24 chars; integral forms add ".0"). Guarded below anyway.
 */
void kite_f64_shortest(char *buf, size_t cap, double v) {
    if (!buf || cap < 2) return; /* guard first: see the fortify note above */

    char tmp[40]; /* staging: "%.17g" of |DBL_MAX| is 24 chars */

    if (isnan(v)) {
        snprintf(tmp, sizeof tmp, "nan");
    } else if (isinf(v)) {
        snprintf(tmp, sizeof tmp, v < 0 ? "-inf" : "inf");
    } else {
        for (int prec = 1; prec <= 17; prec++) {
            snprintf(tmp, sizeof tmp, "%.*g", prec, v);
            if (strtod(tmp, NULL) == v) break;
        }
        if (!strpbrk(tmp, ".eE")) { /* integral: force the ".0" suffix */
            size_t n = strlen(tmp);
            if (n + 3 <= sizeof tmp) {
                tmp[n] = '.';
                tmp[n + 1] = '0';
                tmp[n + 2] = '\0';
            }
        }
    }

    /* single bounded copy into caller space — the only write to `buf` */
    snprintf(buf, cap, "%s", tmp);
}
