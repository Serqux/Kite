/* types.h — interned type table (spec §6.3).
 *
 * TypeId: 1..8 are the primitives (fixed ids, spec §3.1); composites start
 * at 100 (100 + index). TY_SLICE/TY_REF/TY_STRUCT are composite *kinds*,
 * never TypeIds. */
#ifndef KITE_TYPES_H
#define KITE_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "intern.h"

typedef uint32_t TypeId;
#define TY_NONE 0u

/* primitive ids (fixed, §3.1 order) */
enum {
    TY_VOID = 1, TY_I32, TY_I64, TY_U64, TY_F64, TY_BOOL, TY_CHAR, TY_STR,
};
/* composite kinds (not TypeIds) */
enum { TK_SLICE = 1, TK_REF, TK_STRUCT };

#define TY_COMP_BASE 100u

typedef struct {
    uint32_t kind; /* TK_SLICE / TK_REF / TK_STRUCT */
    TypeId inner;  /* SLICE / REF element */
    bool mut_ref;  /* REF */
    InternId name; /* STRUCT */
} TypeEntry;

typedef struct {
    Arena *a;
    InternTable *it;
    TypeEntry comp[256];
    uint32_t ncomp;
} TypeTable;

void ty_init(TypeTable *tt, Arena *a, InternTable *it);
TypeId ty_slice(TypeTable *tt, TypeId inner);
TypeId ty_ref(TypeTable *tt, TypeId inner, bool is_mut);
TypeId ty_struct(TypeTable *tt, InternId name);
const char *ty_name(TypeTable *tt, TypeId t); /* arena-stable */

static inline bool ty_is_int(TypeId t) {
    return t == TY_I32 || t == TY_I64 || t == TY_U64;
}
static inline bool ty_is_num(TypeId t) { return ty_is_int(t) || t == TY_F64; }

#endif
