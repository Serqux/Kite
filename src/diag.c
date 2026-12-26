/* diag.c — diagnostic formatting per spec §6.1. */
#include "diag.h"

#include <stdarg.h>
#include <string.h>

static char *vfmt_arena(Arena *a, const char *fmt, va_list ap) {
    char buf[512];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    if (n < 0) n = 0;
    if ((size_t)n >= sizeof buf) n = (int)sizeof buf - 1;
    return arena_strndup(a, buf, (size_t)n);
}

void diags_init(Diags *d, Arena *a, const char *file, const char *src, size_t src_len) {
    d->a = a;
    d->file = file;
    d->src = src;
    d->src_len = src_len;
    d->items = NULL;
    d->count = 0;
    d->cap = 0;
    d->capped = false;
}

void diag_error(Diags *d, SrcLoc loc, uint32_t span, const char *code, const char *fmt, ...) {
    if (d->count >= KITE_MAX_DIAGS) {
        if (!d->capped) {
            d->capped = true;
        }
        return;
    }
    if (d->count == d->cap) {
        uint32_t ncap = d->cap ? d->cap * 2 : 16;
        Diag *ni = arena_alloc(d->a, ncap * sizeof *ni, 16);
        if (d->count) memcpy(ni, d->items, d->count * sizeof *ni);
        d->items = ni;
        d->cap = ncap;
    }
    va_list ap;
    va_start(ap, fmt);
    char *msg = vfmt_arena(d->a, fmt, ap);
    va_end(ap);
    d->items[d->count] = (Diag){.loc = loc, .span = span ? span : 1, .code = code, .msg = msg, .note = NULL};
    d->count++;
}

void diag_note_last(Diags *d, const char *fmt, ...) {
    if (d->count == 0) return;
    va_list ap;
    va_start(ap, fmt);
    d->items[d->count - 1].note = vfmt_arena(d->a, fmt, ap);
    va_end(ap);
}

static void print_snippet(const Diags *d, const Diag *dg, FILE *out) {
    if (dg->loc.line == 0 || !d->src) return;
    const char *p = d->src;
    const char *end = d->src + d->src_len;
    uint32_t line = 1;
    while (p < end && line < dg->loc.line) {
        if (*p == '\n') line++;
        p++;
    }
    if (p >= end) return;
    fputs("    ", out);
    while (p < end && *p != '\n') fputc(*p++, out);
    fputc('\n', out);
    fputs("    ", out);
    for (uint32_t i = 1; i < dg->loc.col; i++) fputc(' ', out);
    for (uint32_t i = 0; i < dg->span; i++) fputc('^', out);
    fputc('\n', out);
}

void diags_print(const Diags *d, FILE *out) {
    for (uint32_t i = 0; i < d->count; i++) {
        const Diag *dg = &d->items[i];
        fprintf(out, "%s:%u:%u: error[%s]: %s\n", d->file, dg->loc.line, dg->loc.col,
                dg->code, dg->msg);
        print_snippet(d, dg, out);
        if (dg->note) fprintf(out, "note: %s\n", dg->note);
    }
    if (d->capped) {
        fprintf(out, "kitec: diagnostic cap of %u reached; stopping\n", KITE_MAX_DIAGS);
    }
}

bool diags_ok(const Diags *d) { return d->count == 0; }
