/* types.c — type table + name printing (§3.11 spellings). */
#include "types.h"

#include <string.h>

#include "sbuf.h"

void ty_init(TypeTable *tt, Arena *a, InternTable *it) {
    tt->a = a;
    tt->it = it;
    tt->ncomp = 0;
}

static TypeId comp_find(TypeTable *tt, const TypeEntry *want) {
    for (uint32_t i = 0; i < tt->ncomp; i++) {
        const TypeEntry *e = &tt->comp[i];
        if (e->kind == want->kind && e->inner == want->inner &&
            e->mut_ref == want->mut_ref && e->name == want->name)
            return TY_COMP_BASE + i;
    }
    if (tt->ncomp >= 256) return TY_NONE; /* out of table: checker will E8001 earlier */
    tt->comp[tt->ncomp] = *want;
    return TY_COMP_BASE + tt->ncomp++;
}

TypeId ty_slice(TypeTable *tt, TypeId inner) {
    TypeEntry e = {0};
    e.kind = TK_SLICE;
    e.inner = inner;
    return comp_find(tt, &e);
}

TypeId ty_ref(TypeTable *tt, TypeId inner, bool is_mut) {
    TypeEntry e = {0};
    e.kind = TK_REF;
    e.inner = inner;
    e.mut_ref = is_mut;
    return comp_find(tt, &e);
}

TypeId ty_struct(TypeTable *tt, InternId name) {
    TypeEntry e = {0};
    e.kind = TK_STRUCT;
    e.name = name;
    return comp_find(tt, &e);
}

const char *ty_name(TypeTable *tt, TypeId t) {
    static const char *const PRIM[] = {"?", "void", "i32", "i64", "u64",
                                       "f64", "bool", "char", "str"};
    if (t < TY_COMP_BASE) return PRIM[t];
    const TypeEntry *e = &tt->comp[t - TY_COMP_BASE];
    SB sb;
    sb_init(&sb, tt->a);
    switch (e->kind) {
    case TK_SLICE:
        sb_puts(&sb, "[]");
        sb_puts(&sb, ty_name(tt, e->inner));
        break;
    case TK_REF:
        sb_puts(&sb, e->mut_ref ? "&mut " : "&");
        sb_puts(&sb, ty_name(tt, e->inner));
        break;
    case TK_STRUCT:
        sb_puts(&sb, intern_ptr(tt->it, e->name));
        break;
    default:
        sb_puts(&sb, "?");
        break;
    }
    return sb.p;
}
