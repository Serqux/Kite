/* diag.h — diagnostics (spec §6.1): file:line:col: error[E####]: message,
 * snippet line, caret line, optional note. Emitted in source order. */
#ifndef KITE_DIAG_H
#define KITE_DIAG_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "arena.h"
#include "common.h"

typedef struct {
    SrcLoc loc;        /* loc.line == 0 => no snippet */
    uint32_t span;     /* caret width in code points (>=1) */
    const char *code;  /* "E1002" — static string, lives forever */
    char *msg;         /* arena-owned */
    char *note;        /* arena-owned or NULL */
} Diag;

typedef struct {
    Arena *a;
    const char *file;      /* basename, arena-owned */
    const char *src;       /* whole source, arena-owned, stable */
    size_t src_len;
    Diag *items;
    uint32_t count, cap;
    bool capped;
} Diags;

void diags_init(Diags *d, Arena *a, const char *file, const char *src, size_t src_len);
void diag_error(Diags *d, SrcLoc loc, uint32_t span, const char *code, const char *fmt, ...);
void diag_note_last(Diags *d, const char *fmt, ...);
void diags_print(const Diags *d, FILE *out);
bool diags_ok(const Diags *d);

#endif
