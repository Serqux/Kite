/* dump.h — --emit-tokens / --emit-ast / --emit-tast output (spec §6.4). */
#ifndef KITE_DUMP_H
#define KITE_DUMP_H

#include <stdio.h>

#include "ast.h"
#include "intern.h"
#include "token.h"
#include "types.h"

void dump_tokens(const TokenStream *ts, FILE *out);
/* typed=false: post-parse AST (no :type atoms); typed=true: post-sema TAST. */
void dump_module(const Module *m, TypeTable *tt, InternTable *it, bool typed, FILE *out);

#endif
