/* lower.h — M1 lowering to textual LLVM IR (spec §5.6, §6.5 M1 note, §7.5).
 * Returns the module text; main.c drives clang (-x ir) for -o/--run. */
#ifndef KITE_LOWER_H
#define KITE_LOWER_H

#include "arena.h"
#include "ast.h"
#include "intern.h"
#include "types.h"

/* Returns NUL-terminated .ll text (arena-owned). */
char *lower_module(Arena *a, TypeTable *tt, InternTable *it, Module *m, const char *file_name);

#endif
