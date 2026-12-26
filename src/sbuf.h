/* sbuf.h — arena-backed string buffer + the shared f64 formatter.
 *
 * SB is used by the lexer (string-literal scratch), dump (s-expression
 * output) and lower (IR text). kite_f64_shortest implements the
 * shortest-round-trip format of spec §5.5 (integral values end in ".0");
 * libkrt's kite_out_f64 uses the identical algorithm, so the compiler's
 * AST dumps and the program's runtime output agree byte-for-byte.
 *
 * FORTIFY: formatting helpers must never hand a possibly-NULL destination
 * or a zero capacity to snprintf — Fedora's GCC fortifies by default and
 * rejects that pattern at compile time. sbuf.c documents the policy; the
 * kite_f64_shortest contract below is guarded inside the implementation.
 */
#ifndef KITE_SBUF_H
#define KITE_SBUF_H

#include <stddef.h>

#include "arena.h"

typedef struct {
    Arena *a;
    char *p;              /* NUL-terminated; NULL until sb_init reserves */
    size_t len, cap;      /* cap = allocated bytes incl. the NUL */
} SB;

void sb_init(SB *b, Arena *a);                 /* never leaves p == NULL */
void sb_putc(SB *b, char c);                   /* append one byte         */
void sb_puts(SB *b, const char *s);            /* append a C string        */
void sb_putn(SB *b, const char *s, size_t n);  /* append n bytes           */
void sb_printf(SB *b, const char *fmt, ...);   /* short formatted appends  */

/* Shortest decimal that round-trips; ".0" for integral values; inf/-inf/
 * nan verbatim. Contract: buf != NULL, cap >= 32 recommended (the worst
 * "%.17g" form is 24 chars + ".0"); guarded — a NULL/short buffer is a
 * no-op, never a crash. */
void kite_f64_shortest(char *buf, size_t cap, double v);

#endif
