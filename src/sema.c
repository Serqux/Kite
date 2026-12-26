/* sema.c — M1 checker. Everything outside the M1 scope (spec §7) fails with
 * E8001 naming its milestone; everything inside is checked for real. */
#include "sema.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define UINT32_MAX_ 4294967295u
#define I32_MAX 2147483647u
#define I32_MIN_MAG 2147483648u /* 2^31 (INT_MIN rule, §3.2) */
#define I64_MAX UINT64_C(9223372036854775807)

typedef struct { InternId name; TypeId type; } Local;
typedef struct { Local *items; uint32_t n, cap; } Scope;

typedef struct {
    Arena *a;
    Diags *d;
    InternTable *it;
    TypeTable *tt;
    Module *m;
    Scope scopes[64];
    uint32_t nscope;
    bool failed;
    Item *main_fn;
} S;

static void fail(S *s, SrcLoc loc, uint32_t span, const char *code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    diag_error(s->d, loc, span, code, "%s", buf);
    s->failed = true;
}

static void gate(S *s, SrcLoc loc, uint32_t span, const char *what, const char *milestone) {
    fail(s, loc, span, "E8001", "%s land in Milestone %s", what, milestone);
}

/* ---------------------------------------------------------------- scopes */

static void push_scope(S *s) {
    if (s->nscope >= 64) {
        fail(s, (SrcLoc){1, 1}, 1, "E6001", "block nesting exceeds 64");
        return;
    }
    s->scopes[s->nscope].items = NULL;
    s->scopes[s->nscope].n = 0;
    s->scopes[s->nscope].cap = 0;
    s->nscope++;
}

static void pop_scope(S *s) { s->nscope--; }

static void declare_local(S *s, InternId name, TypeId t, SrcLoc loc, uint32_t span) {
    Scope *sc = &s->scopes[s->nscope - 1];
    for (uint32_t i = 0; i < sc->n; i++)
        if (sc->items[i].name == name) {
            fail(s, loc, span, "E2001", "duplicate definition of '%s'", intern_ptr(s->it, name));
            return;
        }
    if (sc->n == sc->cap) {
        uint32_t ncap = sc->cap ? sc->cap * 2 : 8;
        Local *nl = arena_alloc(s->a, ncap * sizeof(Local), 16);
        if (sc->n) memcpy(nl, sc->items, sc->n * sizeof(Local));
        sc->items = nl;
        sc->cap = ncap;
    }
    sc->items[sc->n].name = name;
    sc->items[sc->n].type = t;
    sc->n++;
}

static TypeId lookup_local(S *s, InternId name) {
    for (uint32_t i = s->nscope; i > 0; i--) {
        Scope *sc = &s->scopes[i - 1];
        for (uint32_t j = sc->n; j > 0; j--)
            if (sc->items[j - 1].name == name) return sc->items[j - 1].type;
    }
    return TY_NONE;
}

/* ----------------------------------------------------------- builtins/etc */

static bool is_builtin_name(const char *n) {
    static const char *const B[] = {"eof",   "exit",      "len",  "read_char",
                                     "read_f64", "read_i64", "read_line", "read_str",
                                     "read_u64"};
    for (uint32_t i = 0; i < sizeof B / sizeof B[0]; i++)
        if (strcmp(B[i], n) == 0) return true;
    return false;
}

static bool is_struct_name(S *s, InternId name) {
    for (uint32_t i = 0; i < s->m->n; i++)
        if (s->m->items[i]->kind == IT_STRUCT && s->m->items[i]->as.strct.name == name)
            return true;
    return false;
}

/* ---------------------------------------------------------------- typing */

static TypeId type_expr(S *s, Expr *e, TypeId ctx);

static TypeId prim_id(TokenKind k) {
    switch (k) {
    case TK_KW_VOID: return TY_VOID;
    case TK_KW_I32: return TY_I32;
    case TK_KW_I64: return TY_I64;
    case TK_KW_U64: return TY_U64;
    case TK_KW_F64: return TY_F64;
    case TK_KW_BOOL: return TY_BOOL;
    case TK_KW_CHAR: return TY_CHAR;
    case TK_KW_STR: return TY_STR;
    default: return TY_NONE;
    }
}

static TypeId type_int_lit(S *s, Expr *e, TypeId ctx) {
    uint64_t v = e->as.int_lit.v;
    if (e->as.int_lit.suffix != ISUF_NONE) {
        TypeId t = e->as.int_lit.suffix == ISUF_I32  ? TY_I32
                   : e->as.int_lit.suffix == ISUF_I64 ? TY_I64
                                                      : TY_U64;
        if ((t == TY_I32 && v > I32_MAX) || (t == TY_I64 && v > I64_MAX)) {
            fail(s, e->loc, 1, "E3006", "integer literal '%" PRIu64 "' out of range for '%s'",
                 v, ty_name(s->tt, t));
            return TY_NONE;
        }
        e->type = t;
        return t;
    }
    switch (ctx) {
    case TY_I32:
        if (v > I32_MAX) {
            fail(s, e->loc, 1, "E3006", "integer literal '%" PRIu64 "' out of range for 'i32'", v);
            return TY_NONE;
        }
        e->type = TY_I32;
        return TY_I32;
    case TY_I64:
        if (v > I64_MAX) {
            fail(s, e->loc, 1, "E3006", "integer literal '%" PRIu64 "' out of range for 'i64'", v);
            return TY_NONE;
        }
        e->type = TY_I64;
        return TY_I64;
    case TY_U64:
        e->type = TY_U64;
        return TY_U64;
    case TY_F64:
        e->type = TY_F64; /* value converts to f64 at lowering */
        return TY_F64;
    case TY_CHAR:
        if (v > 255) {
            fail(s, e->loc, 1, "E3006", "integer literal '%" PRIu64 "' out of range for 'char'", v);
            return TY_NONE;
        }
        e->type = TY_CHAR;
        return TY_CHAR;
    case TY_BOOL:
    case TY_STR:
    case TY_VOID:
        fail(s, e->loc, 1, "E3006", "integer literal not allowed in a '%s' context",
             ty_name(s->tt, ctx));
        return TY_NONE;
    default:
        break;
    }
    /* default ladder (§3.2 step 3) */
    e->type = v <= I32_MAX ? TY_I32 : (v <= I64_MAX ? TY_I64 : TY_U64);
    return e->type;
}

static bool is_flex_int(Expr *e) {
    return e->kind == EX_INT && e->as.int_lit.suffix == ISUF_NONE && e->type == TY_I32;
}

static TypeId type_expr(S *s, Expr *e, TypeId ctx) {
    if (s->failed) return TY_NONE;
    switch (e->kind) {
    case EX_INT:
        return type_int_lit(s, e, ctx);
    case EX_FLOAT:
        if (ctx != TY_NONE && ctx != TY_F64) {
            fail(s, e->loc, 1, "E3006", "float literal in a '%s' context",
                 ty_name(s->tt, ctx));
            return TY_NONE;
        }
        e->type = TY_F64;
        return TY_F64;
    case EX_STR:
        e->type = TY_STR;
        return TY_STR;
    case EX_CHAR:
        e->type = TY_CHAR;
        return TY_CHAR;
    case EX_BOOL:
        e->type = TY_BOOL;
        return TY_BOOL;
    case EX_IDENT: {
        const char *n = intern_ptr(s->it, e->as.ident.name);
        TypeId t = lookup_local(s, e->as.ident.name);
        if (t != TY_NONE) {
            e->type = t;
            return t;
        }
        if (is_builtin_name(n)) {
            fail(s, e->loc, 1, "E3002", "'%s' is a builtin function, not a value", n);
            return TY_NONE;
        }
        fail(s, e->loc, 1, "E2002", "undefined name '%s'", n);
        return TY_NONE;
    }
    case EX_UNARY: {
        switch (e->as.unary.op) {
        case U_NOT:
            gate(s, e->loc, 1, "'!' logical operators", "M2");
            return TY_NONE;
        case U_DEREF:
            gate(s, e->loc, 1, "references", "M3");
            return TY_NONE;
        case U_NEG: {
            Expr *op = e->as.unary.e;
            /* INT_MIN rule (§3.2): -2147483648 in i32 context */
            if (ctx == TY_I32 && op->kind == EX_INT && op->as.int_lit.suffix == ISUF_NONE &&
                op->as.int_lit.v == I32_MIN_MAG) {
                op->type = TY_I32;
                e->type = TY_I32;
                return TY_I32;
            }
            TypeId t = type_expr(s, op, ctx);
            if (t == TY_NONE) return TY_NONE;
            if (t == TY_U64) {
                fail(s, e->loc, 1, "E3004",
                     "unary '-' requires a signed or floating operand, found 'u64'");
                return TY_NONE;
            }
            if (t == TY_BOOL || t == TY_STR) {
                fail(s, e->loc, 1, "E3004", "unary '-' requires a numeric operand, found '%s'",
                     ty_name(s->tt, t));
                return TY_NONE;
            }
            if (t == TY_CHAR) t = TY_I32; /* promotion (§3.3 rule 2) */
            e->type = t;
            return t;
        }
        case U_BITNOT: {
            TypeId t = type_expr(s, e->as.unary.e, ctx);
            if (t == TY_NONE) return TY_NONE;
            if (t == TY_CHAR) t = TY_I32;
            if (!ty_is_int(t)) {
                fail(s, e->loc, 1, "E3004",
                     "unary '~' requires an integer operand, found '%s'", ty_name(s->tt, t));
                return TY_NONE;
            }
            e->type = t;
            return t;
        }
        }
        return TY_NONE;
    }
    case EX_BINARY: {
        BinOp op = e->as.binary.op;
        switch (op) {
        case B_EQ: case B_NE: case B_LT: case B_LE: case B_GT: case B_GE:
        case B_LOGAND: case B_LOGOR: {
            char what[32];
            if (op == B_LOGAND || op == B_LOGOR)
                snprintf(what, sizeof what, "'%s' logical operators", binop_name(op));
            else
                snprintf(what, sizeof what, "'%s' comparisons", binop_name(op));
            gate(s, e->loc, 1, what, "M2");
            return TY_NONE;
        }
        default:
            break;
        }
        Expr *l = e->as.binary.l, *r = e->as.binary.r;
        TypeId tl = type_expr(s, l, TY_NONE);
        if (tl == TY_NONE) return TY_NONE;
        TypeId tr = type_expr(s, r, TY_NONE);
        if (tr == TY_NONE) return TY_NONE;
        if (tl != tr) {
            if (is_flex_int(l) && (tr == TY_I64 || tr == TY_F64 || tr == TY_U64)) {
                tl = type_int_lit(s, l, tr);
                if (tl == TY_NONE) return TY_NONE;
            } else if (is_flex_int(r) && (tl == TY_I64 || tl == TY_F64 || tl == TY_U64)) {
                tr = type_int_lit(s, r, tl);
                if (tr == TY_NONE) return TY_NONE;
            }
        }
        if (op == B_SHL || op == B_SHR) {
            /* shift: lhs integer, rhs integer (any width), result = lhs type */
            if (!ty_is_int(tl)) {
                fail(s, l->loc, 1, "E3002", "shift requires an integer left operand, found '%s'",
                     ty_name(s->tt, tl));
                return TY_NONE;
            }
            if (!ty_is_int(tr)) {
                fail(s, r->loc, 1, "E3002",
                     "shift amount must be an integer, found '%s'", ty_name(s->tt, tr));
                return TY_NONE;
            }
            e->type = tl;
            return tl;
        }
        /* unify per §3.3 rules 1-6 */
        TypeId unified = TY_NONE;
        if (tl == tr) {
            unified = tl;
        } else if (tl == TY_CHAR && ty_is_int(tr)) {
            unified = tr;
        } else if (tr == TY_CHAR && ty_is_int(tl)) {
            unified = tl;
        } else if (tl == TY_CHAR && tr == TY_CHAR) {
            unified = TY_I32;
        } else if (tl == TY_I32 && tr == TY_I64) {
            unified = TY_I64;
        } else if (tl == TY_I64 && tr == TY_I32) {
            unified = TY_I64;
        } else if ((tl == TY_I32 || tl == TY_I64) && tr == TY_F64) {
            unified = TY_F64;
        } else if (tl == TY_F64 && (tr == TY_I32 || tr == TY_I64)) {
            unified = TY_F64;
        } else if (tl == TY_F64 && tr == TY_CHAR) {
            unified = TY_F64;
        } else if (tl == TY_CHAR && tr == TY_F64) {
            unified = TY_F64;
        }
        if (unified == TY_NONE || !ty_is_num(unified)) {
            if ((tl == TY_U64 && ty_is_int(tr) && tr != TY_U64) ||
                (tr == TY_U64 && ty_is_int(tl) && tl != TY_U64) ||
                (tl == TY_U64 && tr == TY_F64) || (tr == TY_U64 && tl == TY_F64)) {
                fail(s, e->loc, 1, "E3005",
                     "mixed signed/unsigned arithmetic: '%s' and '%s'; use an 'as' cast",
                     ty_name(s->tt, tl), ty_name(s->tt, tr));
                return TY_NONE;
            }
            if (tl == TY_CHAR && tr == TY_U64) {
                fail(s, e->loc, 1, "E3005",
                     "mixed signed/unsigned arithmetic: 'char' and 'u64'; use an 'as' cast");
                return TY_NONE;
            }
            fail(s, e->loc, 1, "E3002", "invalid operand types for '%s': '%s' and '%s'",
                 binop_name(op), ty_name(s->tt, tl), ty_name(s->tt, tr));
            return TY_NONE;
        }
        e->type = unified;
        return unified;
    }
    case EX_CAST: {
        TypeRef *to = e->as.cast.to;
        if (to->kind != TR_PRIM) {
            if (to->kind == TR_SLICE || to->kind == TR_REF)
                fail(s, to->loc, 1, "E3008", "invalid cast target '%s'",
                     to->kind == TR_SLICE ? "a slice type" : "a reference type");
            else
                fail(s, to->loc, 1, "E3008", "invalid cast target '%s'",
                     intern_ptr(s->it, to->name));
            return TY_NONE;
        }
        TypeId target = prim_id(to->prim);
        if (target == TY_VOID || target == TY_BOOL || target == TY_STR) {
            fail(s, to->loc, 1, "E3008",
                 target == TY_BOOL
                     ? "invalid cast: 'bool' converts with an expression, not 'as' (use '!= 0')"
                     : "invalid cast to '%s'", ty_name(s->tt, target));
            return TY_NONE;
        }
        TypeId from = type_expr(s, e->as.cast.e, TY_NONE);
        if (from == TY_NONE) return TY_NONE;
        if (from == TY_BOOL || from == TY_STR || from == TY_VOID) {
            fail(s, e->loc, 1, "E3008", "invalid cast from '%s'", ty_name(s->tt, from));
            return TY_NONE;
        }
        if (from == TY_F64 && target == TY_CHAR) {
            fail(s, e->loc, 1, "E3008",
                 "invalid cast 'f64' to 'char' (use 'as i32 as char')");
            return TY_NONE;
        }
        e->type = target;
        return target;
    }
    case EX_CALL:
        gate(s, e->loc, 1, "calls", "M3");
        return TY_NONE;
    case EX_INDEX:
        gate(s, e->loc, 1, "indexing", "M3");
        return TY_NONE;
    case EX_FIELD:
        gate(s, e->loc, 1, "field access", "M4");
        return TY_NONE;
    case EX_ARRAY:
        gate(s, e->loc, 1, "array literals", "M3");
        return TY_NONE;
    case EX_STRUCT:
        gate(s, e->loc, 1, "struct literals", "M4");
        return TY_NONE;
    case EX_REF:
        gate(s, e->loc, 1, "references", "M3");
        return TY_NONE;
    }
    return TY_NONE;
}

/* implicit conversion for value positions (§3.3): value of type `from`
 * assigned/passed/returned where `to` is expected. */
static bool convertible(TypeId from, TypeId to) {
    if (from == to) return true;
    if (from == TY_I32 && (to == TY_I64 || to == TY_F64)) return true;
    if (from == TY_I64 && to == TY_F64) return true;
    return false;
}

/* TypeRef in annotation position (M1: primitives only). */
static TypeId resolve_ann(S *s, TypeRef *tr) {
    if (tr->kind == TR_PRIM) {
        TypeId t = prim_id(tr->prim);
        if (t == TY_VOID) {
            fail(s, tr->loc, 1, "E3001", "'void' is not a value type");
            return TY_NONE;
        }
        return t;
    }
    if (tr->kind == TR_SLICE) gate(s, tr->loc, 1, "slice types", "M3");
    else if (tr->kind == TR_REF) gate(s, tr->loc, 1, "reference types", "M3");
    else if (is_struct_name(s, tr->name)) gate(s, tr->loc, 1, "struct types", "M4");
    else fail(s, tr->loc, 1, "E2002", "undefined name '%s'", intern_ptr(s->it, tr->name));
    return TY_NONE;
}

/* ------------------------------------------------------------ statements */

static bool is_printable(TypeId t) {
    return t == TY_I32 || t == TY_I64 || t == TY_U64 || t == TY_F64 ||
           t == TY_BOOL || t == TY_CHAR || t == TY_STR;
}

static void check_stmt(S *s, Stmt *st);

static void check_block(S *s, Block *b) {
    push_scope(s);
    for (uint32_t i = 0; i < b->n && !s->failed; i++) check_stmt(s, b->items[i]);
    pop_scope(s);
}

static void check_stmt(S *s, Stmt *st) {
    if (s->failed) return;
    switch (st->kind) {
    case ST_LET: {
        LetCore *lc = &st->as.let;
        TypeId ann = TY_NONE;
        if (lc->has_ann) {
            ann = resolve_ann(s, lc->ann);
            if (s->failed) return;
        }
        TypeId t = type_expr(s, lc->init, ann);
        if (s->failed) return;
        if (ann != TY_NONE && !convertible(t, ann)) {
            fail(s, lc->init->loc, 1, "E3001",
                 "type mismatch: cannot initialize '%s' with '%s' (use an 'as' cast)",
                 ty_name(s->tt, ann), ty_name(s->tt, t));
            return;
        }
        declare_local(s, lc->name, ann != TY_NONE ? ann : t, st->loc, 1);
        return;
    }
    case ST_CONST:
        gate(s, st->loc, 1, "'const' locals", "M2");
        return;
    case ST_ASSIGN: {
        Expr *target = st->as.assign.target;
        switch (target->kind) {
        case EX_IDENT:
            break;
        case EX_INDEX:
            gate(s, target->loc, 1, "indexing", "M3");
            return;
        case EX_FIELD:
            gate(s, target->loc, 1, "field access", "M4");
            return;
        case EX_UNARY:
            gate(s, target->loc, 1, "references", "M3");
            return;
        default:
            fail(s, target->loc, 1, "E3014", "invalid assignment target");
            return;
        }
        TypeId tt = lookup_local(s, target->as.ident.name);
        if (tt == TY_NONE) {
            fail(s, target->loc, 1, "E2002", "undefined name '%s'",
                 intern_ptr(s->it, target->as.ident.name));
            return;
        }
        target->type = tt;
        bool compound = st->as.assign.op != TK_ASSIGN;
        TypeId vt = type_expr(s, st->as.assign.value, compound ? TY_NONE : tt);
        if (s->failed) return;
        if (!compound) {
            if (!convertible(vt, tt)) {
                fail(s, st->as.assign.value->loc, 1, "E3001",
                     "type mismatch: cannot assign '%s' to '%s' (use an 'as' cast)",
                     ty_name(s->tt, vt), ty_name(s->tt, tt));
            }
            return;
        }
        /* compound: x op= v  checks as  x = x op v  (D07: no implicit narrowing,
         * so the unified result must be implicitly convertible back to x) */
        TypeId lt = tt;
        TypeId rt = vt;
        TypeId unified = TY_NONE;
        if (lt == rt) unified = lt;
        else if ((lt == TY_I32 && rt == TY_I64) || (lt == TY_I64 && rt == TY_I32)) unified = TY_I64;
        else if ((lt == TY_I32 && rt == TY_F64) || (lt == TY_I64 && rt == TY_F64) ||
                 (lt == TY_F64 && rt == TY_I32) || (lt == TY_F64 && rt == TY_I64)) unified = TY_F64;
        else if (lt == TY_CHAR && ty_is_int(rt)) unified = rt; /* §3.3 rule 2, incl. u64 */
        else if (rt == TY_CHAR && ty_is_int(lt)) unified = lt;
        else if (lt == TY_CHAR && rt == TY_CHAR) unified = TY_I32;
        if (unified == TY_NONE) {
            if (lt == TY_U64 || rt == TY_U64)
                fail(s, st->loc, 1, "E3005",
                     "mixed signed/unsigned arithmetic: '%s' and '%s'; use an 'as' cast",
                     ty_name(s->tt, lt), ty_name(s->tt, rt));
            else
                fail(s, st->loc, 1, "E3002",
                     "invalid operand types for '%s': '%s' and '%s'",
                     tokop_name(st->as.assign.op), ty_name(s->tt, lt), ty_name(s->tt, rt));
            return;
        }
        if (!convertible(unified, lt)) {
            fail(s, st->loc, 1, "E3001",
                 "type mismatch: '%s=' on '%s' with '%s' (compound assignment does not implicitly narrow)",
                 tokop_name(st->as.assign.op), ty_name(s->tt, lt), ty_name(s->tt, rt));
            return;
        }
        return;
    }
    case ST_OUT: {
        if (!st->as.out.has_value) return; /* bare outln; */
        TypeId t = type_expr(s, st->as.out.value, TY_NONE);
        if (s->failed) return;
        if (!is_printable(t)) {
            fail(s, st->as.out.value->loc, 1, "E3022",
                 "cannot print type '%s' with 'out'", ty_name(s->tt, t));
        }
        return;
    }
    case ST_RETURN:
        if (st->as.ret.has_value) {
            fail(s, st->loc, 1, "E3011",
                 "'main' returns 'void'; 'return' cannot carry a value");
        }
        return;
    case ST_IF:
        gate(s, st->loc, 1, "'if' statements", "M2");
        return;
    case ST_WHILE:
        gate(s, st->loc, 1, "'while' statements", "M2");
        return;
    case ST_FOR:
        gate(s, st->loc, 1, "'for' statements", "M2");
        return;
    case ST_BREAK:
        gate(s, st->loc, 1, "'break' statements", "M2");
        return;
    case ST_CONTINUE:
        gate(s, st->loc, 1, "'continue' statements", "M2");
        return;
    case ST_CALL:
        gate(s, st->loc, 1, "calls", "M3");
        return;
    case ST_BLOCK:
        check_block(s, &st->as.block);
        return;
    }
}

/* ------------------------------------------------------------------ items */

bool sema_module(Arena *a, Diags *d, InternTable *it, TypeTable *tt, Module *m) {
    S s;
    s.a = a;
    s.d = d;
    s.it = it;
    s.tt = tt;
    s.m = m;
    s.nscope = 0;
    s.failed = false;
    s.main_fn = NULL;

    bool has_main = false;

    /* Pass 1 — name-level checks only (§5.8 ordering: E2001/E2004/E2005 are
     * reported before any E8001 milestone gate, so a main-less program gets
     * the §7.7 fixture's E2004 rather than a cascade of E8001s). */
    for (uint32_t i = 0; i < m->n && !s.failed; i++) {
        Item *item = m->items[i];
        if (item->kind != IT_FN) continue;
        const char *name = intern_ptr(it, item->as.fn.name);
        if (strcmp(name, "main") == 0) {
            if (has_main) {
                fail(&s, item->loc, 1, "E2001", "duplicate definition of 'main'");
                break;
            }
            has_main = true;
            s.main_fn = item;
            if (item->as.fn.nparams != 0 || item->as.fn.ret->kind != TR_PRIM ||
                prim_id(item->as.fn.ret->prim) != TY_VOID) {
                fail(&s, item->loc, 1, "E2005",
                     "'main' must be declared as 'fn main() -> void'");
                break;
            }
        } else if (is_builtin_name(name)) {
            fail(&s, item->loc, 1, "E2005", "'%s' is a reserved builtin name", name);
            break;
        }
    }
    if (s.failed) return false;

    if (!has_main) {
        fail(&s, (SrcLoc){1, 1}, 1, "E2004", "missing entry point 'main'");
        return false;
    }

    /* Pass 2 — milestone gating for items outside M1 (E8001). */
    for (uint32_t i = 0; i < m->n && !s.failed; i++) {
        Item *item = m->items[i];
        switch (item->kind) {
        case IT_STRUCT:
            gate(&s, item->loc, 1, "struct definitions", "M4");
            break;
        case IT_CONST:
            gate(&s, item->loc, 1, "top-level 'const' declarations", "M5");
            break;
        case IT_FN:
            if (strcmp(intern_ptr(it, item->as.fn.name), "main") != 0)
                gate(&s, item->loc, 1, "functions other than 'main'", "M3");
            break;
        }
    }
    if (s.failed) return false;

    push_scope(&s);
    check_block(&s, &s.main_fn->as.fn.body->as.block);
    pop_scope(&s);
    return !s.failed;
}
