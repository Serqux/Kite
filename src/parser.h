/* parser.h — recursive-descent parser for the full v0.1 grammar (spec §4).
 * LL(1) with one context flag: condition mode (struct literals must be
 * parenthesized in if/while/for heads, §4.6 R1). Fail-fast in M1: the first
 * error stops the parse (§4.7 allows this for M1). */
#ifndef KITE_PARSER_H
#define KITE_PARSER_H

#include <stdbool.h>

#include "arena.h"
#include "ast.h"
#include "diag.h"
#include "intern.h"
#include "token.h"

bool parse_module(Arena *a, Diags *d, InternTable *it, const TokenStream *ts, Module *out);

#endif
