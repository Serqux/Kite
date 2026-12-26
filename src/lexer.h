/* lexer.h — token stream production (spec §2). */
#ifndef KITE_LEXER_H
#define KITE_LEXER_H

#include <stdbool.h>

#include "arena.h"
#include "diag.h"
#include "token.h"

/* Lex the whole source. Returns false if any diagnostic was emitted
 * (the token stream is still best-effort complete for recovery). */
bool lex_source(Arena *a, Diags *d, const char *src, size_t len, TokenStream *out);

#endif
