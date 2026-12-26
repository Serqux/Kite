/* krt.c — libkrt for Kite v0.1 (spec §5.5). Zero hidden behavior: the
 * allocation is a bump arena freed by process exit (D11); f64 printing is
 * the shortest round-trip form with ".0" for integral values; runtime
 * errors print the §6.1-shaped diagnostic and exit(101). */
#include "krt.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ alloc */

static unsigned char *g_heap = NULL;
static size_t g_heap_used = 0;
static size_t g_heap_cap = 0;

void *kite_alloc(int64_t size, int64_t align) {
    if (size <= 0) {
        /* zero-size: return a stable, aligned, non-null pointer */
        static unsigned char pad[64];
        return pad;
    }
    if (align < 1) align = 1;
    if (align > 4096) align = 4096;
    if (!g_heap) {
        size_t cap = (size_t)size + (size_t)align + 4096u;
        size_t want = 1u << 20; /* start at 1 MiB, double until it fits */
        while (want < cap) want *= 2;
        for (;;) {
            g_heap = calloc(1, want); /* zero-initialized (§5.4) */
            if (g_heap) {
                g_heap_cap = want;
                break;
            }
            want /= 2;
            if (want < cap) {
                fflush(stdout);
                fprintf(stderr, "kite: runtime error[R0202]: allocation of %" PRId64
                               " bytes failed\n", size);
                exit(101);
            }
        }
    }
    size_t base = (size_t)g_heap + g_heap_used;
    size_t aligned = (base + (size_t)align - 1) & ~((size_t)align - 1);
    size_t off = aligned - (size_t)g_heap;
    if (off + (size_t)size > g_heap_cap) {
        size_t cap = (size_t)size + (size_t)align;
        size_t want = g_heap_cap ? g_heap_cap * 2 : (1u << 20);
        while (want < cap) want *= 2;
        unsigned char *nb = calloc(1, want);
        if (!nb) {
            fflush(stdout);
            fprintf(stderr,
                    "kite: runtime error[R0202]: allocation of %" PRId64 " bytes failed\n",
                    size);
            exit(101);
        }
        if (g_heap_used) memcpy(nb, g_heap, g_heap_used);
        g_heap = nb;
        g_heap_cap = want;
        base = (size_t)g_heap + g_heap_used;
        aligned = (base + (size_t)align - 1) & ~((size_t)align - 1);
        off = aligned - (size_t)g_heap;
    }
    g_heap_used = off + (size_t)size;
    return g_heap + off;
}

/* ------------------------------------------------------------------- out */

void kite_out_i64(int64_t v) { fprintf(stdout, "%" PRId64, v); }
void kite_out_u64(uint64_t v) { fprintf(stdout, "%" PRIu64, v); }

static void out_f64(double v) {
    if (isnan(v)) {
        fputs("nan", stdout);
        return;
    }
    if (isinf(v)) {
        fputs(v < 0 ? "-inf" : "inf", stdout);
        return;
    }
    char buf[64];
    for (int prec = 1; prec <= 17; prec++) {
        snprintf(buf, sizeof buf, "%.*g", prec, v);
        if (strtod(buf, NULL) == v) break;
    }
    if (!strpbrk(buf, ".eE")) strcat(buf, ".0"); /* integral => 5.0 (§5.5) */
    fputs(buf, stdout);
}

void kite_out_f64(double v) { out_f64(v); }
void kite_out_char(uint8_t c) { fputc((int)c, stdout); }
void kite_out_str(const uint8_t *p, int64_t n) { fwrite(p, 1, (size_t)n, stdout); }
void kite_out_bool(uint8_t b) { fputs(b ? "true" : "false", stdout); }
void kite_nl(void) { fputc('\n', stdout); }

/* ------------------------------------------------------------------- in */

static int g_peek = -2; /* one-byte lookahead cache, -2 = empty */

static int nextc(void) {
    if (g_peek != -2) {
        int c = g_peek;
        g_peek = -2;
        return c;
    }
    return fgetc(stdin);
}

static int peekc(void) {
    if (g_peek == -2) g_peek = fgetc(stdin);
    return g_peek;
}

static void skip_ws(void) {
    int c;
    while ((c = peekc()) != EOF && (c == ' ' || c == '\t' || c == '\n' || c == '\r'))
        nextc();
}

uint8_t kite_in_eof(void) { return peekc() == EOF ? 1 : 0; }

int32_t kite_in_char(void) {
    int c = nextc();
    return c == EOF ? -1 : (int32_t)(uint8_t)c;
}

/* scratch buffer for tokens/lines, grown as needed; valid until next call */
static unsigned char *g_tok = NULL;
static size_t g_tok_cap = 0;

static unsigned char *tok_reserve(size_t n) {
    if (n + 1 > g_tok_cap) {
        size_t want = g_tok_cap ? g_tok_cap : 256;
        while (want < n + 1) want *= 2;
        unsigned char *nb = malloc(want);
        if (!nb) {
            fflush(stdout);
            fputs("kite: runtime error[R0202]: allocation for input buffer failed\n", stderr);
            exit(101);
        }
        g_tok = nb;
        g_tok_cap = want;
    }
    return g_tok;
}

const uint8_t *kite_in_token(int64_t *n) {
    skip_ws();
    if (peekc() == EOF) {
        fflush(stdout);
        fputs("kite: runtime error[R0301]: unexpected end of input\n", stderr);
        exit(101);
    }
    size_t len = 0;
    int c;
    while ((c = peekc()) != EOF && c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        unsigned char *buf = tok_reserve(len + 1);
        buf[len++] = (unsigned char)nextc();
        (void)buf;
    }
    g_tok[len] = '\0';
    if (n) *n = (int64_t)len;
    return g_tok;
}

const uint8_t *kite_in_line(int64_t *n) {
    if (peekc() == EOF) {
        fflush(stdout);
        fputs("kite: runtime error[R0301]: unexpected end of input\n", stderr);
        exit(101);
    }
    size_t len = 0;
    int c;
    while ((c = peekc()) != EOF && c != '\n') {
        unsigned char *buf = tok_reserve(len + 1);
        buf[len++] = (unsigned char)nextc();
        (void)buf;
    }
    if (c == '\n') nextc(); /* consume the newline */
    g_tok[len] = '\0';
    if (n) *n = (int64_t)len;
    return g_tok;
}

static _Noreturn void fail_num(const char *what) {
    fflush(stdout);
    fprintf(stderr, "kite: runtime error[R0302]: %s\n", what);
    exit(101);
}

int64_t kite_in_i64(void) {
    skip_ws();
    if (peekc() == EOF) {
        fflush(stdout);
        fputs("kite: runtime error[R0301]: unexpected end of input\n", stderr);
        exit(101);
    }
    /* read the token into scratch */
    size_t len = 0;
    int c;
    while ((c = peekc()) != EOF && c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        unsigned char *buf = tok_reserve(len + 1);
        buf[len++] = (unsigned char)nextc();
        (void)buf;
    }
    g_tok[len] = '\0';
    errno = 0;
    char *endp = NULL;
    long long v = strtoll((const char *)g_tok, &endp, 10);
    if (errno == ERANGE || !endp || *endp != '\0' || endp == (char *)g_tok)
        fail_num("invalid integer in input");
    return (int64_t)v;
}

uint64_t kite_in_u64(void) {
    skip_ws();
    if (peekc() == EOF) {
        fflush(stdout);
        fputs("kite: runtime error[R0301]: unexpected end of input\n", stderr);
        exit(101);
    }
    size_t len = 0;
    int c;
    while ((c = peekc()) != EOF && c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        unsigned char *buf = tok_reserve(len + 1);
        buf[len++] = (unsigned char)nextc();
        (void)buf;
    }
    g_tok[len] = '\0';
    errno = 0;
    char *endp = NULL;
    unsigned long long v = strtoull((const char *)g_tok, &endp, 10);
    if (errno == ERANGE || !endp || *endp != '\0' || endp == (char *)g_tok)
        fail_num("invalid integer in input");
    return (uint64_t)v;
}

double kite_in_f64(void) {
    skip_ws();
    if (peekc() == EOF) {
        fflush(stdout);
        fputs("kite: runtime error[R0301]: unexpected end of input\n", stderr);
        exit(101);
    }
    size_t len = 0;
    int c;
    while ((c = peekc()) != EOF && c != ' ' && c != '\t' && c != '\n' && c != '\r') {
        unsigned char *buf = tok_reserve(len + 1);
        buf[len++] = (unsigned char)nextc();
        (void)buf;
    }
    g_tok[len] = '\0';
    char *endp = NULL;
    double v = strtod((const char *)g_tok, &endp);
    if (!endp || *endp != '\0' || endp == (char *)g_tok) {
        fflush(stdout);
        fputs("kite: runtime error[R0303]: invalid floating-point number in input\n", stderr);
        exit(101);
    }
    return v;
}

/* ------------------------------------------------------------- lifecycle */

_Noreturn void kite_exit(int32_t code) {
    fflush(stdout);
    exit(code);
}

_Noreturn void kite_rt_fail(int32_t rcode, const uint8_t *file, int32_t line,
                            int32_t col, const uint8_t *msg) {
    fflush(stdout);
    if (file && file[0])
        fprintf(stderr, "%s:%d:%d: runtime error[R%04d]: %s\n", (const char *)file,
                (int)line, (int)col, (int)rcode, (const char *)msg);
    else
        fprintf(stderr, "kite: runtime error[R%04d]: %s\n", (int)rcode, (const char *)msg);
    exit(101);
}
