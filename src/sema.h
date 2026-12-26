/* sema.h — M1 semantic analysis (spec §3, §5.1, §7):
 * full-module item walk with E8001 milestone gating, contextual literal
 * typing (§3.2), unification (§3.3), casts (§3.4), main checks (§3.9).
 * Fills Expr.type / annotation types. Fail-fast at the first error. */
#ifndef KITE_SEMA_H
#define KITE_SEMA_H

#include <stdbool.h>

#include "arena.h"
#include "ast.h"
#include "diag.h"
#include "intern.h"
#include "types.h"

bool sema_module(Arena *a, Diags *d, InternTable *it, TypeTable *tt, Module *m);

#endif
