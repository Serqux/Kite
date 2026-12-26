/* lower.c — M1 code generation: textual LLVM IR (opaque pointers, LLVM 15+).
 *
 * Scope (§7): main's body only, straight-line — let, assignment, literals,
 * unary/binary arithmetic, casts, out/outln, return. Semantics per spec:
 * wrap arithmetic (D13), masked shifts (D14), checked division (R0101/R0102,
 * both i32::MIN and i64::MIN), saturating float→int casts (D15), constant
 * folding for constant operands (§7.5 requirement). Zero UB in generated code.
 */
#include "lower.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "sbuf.h"

#ifndef KITE_TARGET_TRIPLE
#define KITE_TARGET_TRIPLE ""
#endif

/* Private-global name buffers: 24 bytes is provably enough for the longest
 * form — "@.msg." + 10 digits (UINT32_MAX) + NUL = 17 — which keeps
 * -Wformat-truncation=2 + fortify quiet (16 bytes was provably too small). */
#define GNAME_CAP 24

typedef struct {
    char t[80];    /* "%3" | "5" | "-9223372036854775808" | "5.0" | "@.str.0" */
    bool is_const; /* constant (foldable) value */
} Val;

typedef struct { InternId name; char reg[16]; TypeId type; } Slot;
typedef struct { Slot *items; uint32_t n, cap; } LScope;

typedef struct {
    Arena *a;
    TypeTable *tt;
    InternTable *it;
    SB body;   /* entry-block instructions */
    SB fails;  /* runtime-error blocks */
    SB globals;
    uint32_t vreg, nblock, gstr, gloc, gmsg;
    bool use_out[7]; /* i32,i64,u64,f64,bool,char,str dispatch flags (i32 shares out_i64) */
    bool use_nl, use_rt_fail;
    bool terminated;
    LScope scopes[64];
    uint32_t nscope;
    const char *file_name;
    char loc_global[GNAME_CAP]; /* @.loc.N for kite_rt_fail */
} L;

/* -------------------------------------------------------------- SB/emits */

static void ins(L *l, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    sb_puts(&l->body, "  ");
    sb_putn(&l->body, buf, (size_t)n);
    sb_putc(&l->body, '\n');
}

static void fails_ins(L *l, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    sb_puts(&l->fails, "  ");
    sb_putn(&l->fails, buf, (size_t)n);
    sb_putc(&l->fails, '\n');
}

static Val newreg(L *l) {
    Val v = {0};
    snprintf(v.t, sizeof v.t, "%%%u", l->vreg++);
    return v;
}

static Val cval(const char *s) {
    Val v = {0};
    snprintf(v.t, sizeof v.t, "%s", s);
    v.is_const = true;
    return v;
}

static Val rreg_from(const char *s) {
    Val v = {0};
    snprintf(v.t, sizeof v.t, "%s", s);
    return v;
}

/* LLVM type name for a Kite type id. */
static const char *lty(L *l, TypeId t) {
    (void)l;
    switch (t) {
    case TY_I32: return "i32";
    case TY_I64: case TY_U64: return "i64";
    case TY_F64: return "double";
    case TY_BOOL: return "i1";
    case TY_CHAR: return "i8";
    default: return "i32";
    }
}

/* ---------------------------------------------------------------- consts */

/* Both helpers format into a caller-supplied (buf, cap) pair — always a
 * local array today, but fortify-enabled toolchains (Fedora) run null
 * analysis on snprintf destinations regardless, so guard the contract
 * first. See the fortify note at the top of sbuf.c for the full story. */

static void i32_const(char *buf, size_t cap, uint64_t bits) {
    if (!buf || cap < 12) return; /* worst case "-2147483648" + NUL */
    snprintf(buf, cap, "%" PRId32, (int32_t)(uint32_t)bits);
}
static void i64_const(char *buf, size_t cap, uint64_t bits) {
    if (!buf || cap < 21) return; /* worst case "-9223372036854775808" + NUL */
    snprintf(buf, cap, "%" PRId64, (int64_t)bits);
}

/* Constant value string for an integer magnitude under a given type. */
static Val int_val(TypeId t, uint64_t v) {
    char buf[48];
    switch (t) {
    case TY_I32: i32_const(buf, sizeof buf, v & 0xFFFFFFFFu); break;
    case TY_I64: case TY_U64: i64_const(buf, sizeof buf, v); break;
    case TY_F64: {
        double d = (double)v; /* magnitude; negative via folded unary minus */
        kite_f64_shortest(buf, sizeof buf, d);
        break;
    }
    default: snprintf(buf, sizeof buf, "%" PRIu64, v); break;
    }
    return cval(buf);
}

static void f64_const(char *buf, size_t cap, double d) {
    kite_f64_shortest(buf, cap, d);
}

static Val bool_val(bool b) { return cval(b ? "true" : "false"); }

/* LLVM c"..." byte escaping */
static void llvm_escape(SB *sb, const char *p, uint32_t n, bool nul_term) {
    uint32_t total = n + (nul_term ? 1u : 0u);
    sb_printf(sb, "[%u x i8] c\"", total);
    for (uint32_t i = 0; i < total; i++) {
        uint8_t c = (uint8_t)p[i];
        if (c >= 0x20 && c < 0x7F && c != '"' && c != '\\')
            sb_putc(sb, (char)c);
        else
            sb_printf(sb, "\\%02X", c);
    }
    sb_puts(sb, "\"");
}

static Val str_global(L *l, const char *p, uint32_t n) {
    char gname[GNAME_CAP];
    snprintf(gname, sizeof gname, "@.str.%u", l->gstr++);
    sb_puts(&l->globals, gname);
    sb_puts(&l->globals, " = private unnamed_addr constant ");
    llvm_escape(&l->globals, p, n, false);
    sb_putc(&l->globals, '\n');
    return rreg_from(gname);
}

static const char *loc_global(L *l) {
    if (l->loc_global[0]) return l->loc_global;
    snprintf(l->loc_global, sizeof l->loc_global, "@.loc.%u", l->gloc++);
    sb_puts(&l->globals, l->loc_global);
    sb_puts(&l->globals, " = private unnamed_addr constant ");
    llvm_escape(&l->globals, l->file_name, (uint32_t)strlen(l->file_name), true);
    sb_putc(&l->globals, '\n');
    return l->loc_global;
}

static const char *msg_global(L *l, const char *msg) {
    char *gname = arena_alloc(l->a, GNAME_CAP, 1);
    snprintf(gname, GNAME_CAP, "@.msg.%u", l->gmsg++);
    sb_puts(&l->globals, gname);
    sb_puts(&l->globals, " = private unnamed_addr constant ");
    llvm_escape(&l->globals, msg, (uint32_t)strlen(msg), true);
    sb_putc(&l->globals, '\n');
    return gname;
}

/* ---------------------------------------------------------------- scopes */

static void push_scope(L *l) {
    if (l->nscope >= 64) return; /* sema already caps block depth */
    l->scopes[l->nscope].items = NULL;
    l->scopes[l->nscope].n = 0;
    l->scopes[l->nscope].cap = 0;
    l->nscope++;
}
static void pop_scope(L *l) { if (l->nscope) l->nscope--; }

static void declare_slot(L *l, InternId name, const char *reg, TypeId t) {
    LScope *sc = &l->scopes[l->nscope - 1];
    if (sc->n == sc->cap) {
        uint32_t ncap = sc->cap ? sc->cap * 2 : 8;
        Slot *ns = arena_alloc(l->a, ncap * sizeof(Slot), 16);
        if (sc->n) memcpy(ns, sc->items, sc->n * sizeof(Slot));
        sc->items = ns;
        sc->cap = ncap;
    }
    snprintf(sc->items[sc->n].reg, sizeof sc->items[sc->n].reg, "%.15s", reg);
    sc->items[sc->n].name = name;
    sc->items[sc->n].type = t;
    sc->n++;
}

static const Slot *lookup_slot(L *l, InternId name) {
    for (uint32_t i = l->nscope; i > 0; i--) {
        LScope *sc = &l->scopes[i - 1];
        for (uint32_t j = sc->n; j > 0; j--)
            if (sc->items[j - 1].name == name) return &sc->items[j - 1];
    }
    return NULL;
}

/* ------------------------------------------------------------ conversion */

/* Implicit widening (§3.3): i32→i64, i32/i64→f64. Consts fold. */
static Val convert_to(L *l, Val v, TypeId from, TypeId to) {
    if (from == to || v.is_const) {
        if (from == to) return v;
        /* const widening */
        if (from == TY_I32 && to == TY_I64) return cval(v.t); /* already decimal */
        if ((from == TY_I32 || from == TY_I64) && to == TY_F64) {
            /* re-derive from the stored decimal: parse and format */
            double d = strtod(v.t, NULL);
            char buf[48];
            f64_const(buf, sizeof buf, d);
            return cval(buf);
        }
        return v;
    }
    Val r = newreg(l);
    if (from == TY_I32 && to == TY_I64) ins(l, "%s = sext i32 %s to i64", r.t, v.t);
    else if (from == TY_I32 && to == TY_F64) ins(l, "%s = sitofp i32 %s to double", r.t, v.t);
    else if (from == TY_I64 && to == TY_F64) ins(l, "%s = sitofp i64 %s to double", r.t, v.t);
    else return v; /* sema guarantees this is unreachable */
    return r;
}

/* Integer width conversion for shift amounts (to the lhs type). */
static Val int_convert_to(L *l, Val v, TypeId from, TypeId to) {
    if (from == to) return v;
    if (v.is_const) {
        uint64_t x = strtoull(v.t, NULL, 10); /* magnitudes only (amounts) */
        return int_val(to, x);
    }
    Val r = newreg(l);
    if (to == TY_I32 && (from == TY_I64 || from == TY_U64))
        ins(l, "%s = trunc i64 %s to i32", r.t, v.t);
    else if ((to == TY_I64 || to == TY_U64) && from == TY_I32)
        ins(l, "%s = sext i32 %s to i64", r.t, v.t);
    else if (from == TY_U64 && to == TY_I64) return v; /* same bits */
    else return v;
    return r;
}

/* ------------------------------------------------------------ float casts */

/* f64 -> i32/i64/u64: round toward zero, NaN=>0, saturating (§3.4, D15). */
static Val fptoint(L *l, Val v, TypeId to) {
    if (v.is_const) {
        double d = strtod(v.t, NULL);
        char buf[48];
        if (to == TY_U64) {
            if (isnan(d)) d = 0;
            if (d < 0) d = 0;
            if (d >= 18446744073709551616.0) snprintf(buf, sizeof buf, "18446744073709551615");
            else snprintf(buf, sizeof buf, "%" PRIu64, (uint64_t)d);
        } else if (to == TY_I32) {
            if (isnan(d)) d = 0;
            if (d < -2147483648.0) d = -2147483648.0;
            if (d >= 2147483648.0) d = 2147483647.0;
            snprintf(buf, sizeof buf, "%d", (int32_t)d);
        } else {
            if (isnan(d)) d = 0;
            if (d < -9223372036854775808.0) d = -9223372036854775808.0;
            if (d >= 9223372036854775808.0) snprintf(buf, sizeof buf, "9223372036854775807");
            else snprintf(buf, sizeof buf, "%" PRId64, (int64_t)d);
        }
        return cval(buf);
    }
    const char *dmax, *thresh, *tmin;
    if (to == TY_I32) {
        thresh = "2147483648.0"; dmax = "2147483647"; tmin = "-2147483648";
    } else if (to == TY_U64) {
        thresh = "18446744073709551616.0"; dmax = "18446744073709551615"; tmin = "0.0";
    } else {
        thresh = "9223372036854775808.0";
        dmax = "9223372036854775807"; tmin = "-9223372036854775808.0";
    }
    const char *it = lty(l, to);
    Val nn = newreg(l);
    ins(l, "%s = fcmp ord double %s, %s", nn.t, v.t, v.t);
    Val v0 = newreg(l);
    ins(l, "%s = select i1 %s, double %s, double 0.0", v0.t, nn.t, v.t);
    Val lo = newreg(l);
    ins(l, "%s = fcmp olt double %s, %s", lo.t, v0.t, tmin);
    Val v1 = newreg(l);
    ins(l, "%s = select i1 %s, double %s, double %s", v1.t, lo.t, tmin, v0.t);
    Val hi = newreg(l);
    ins(l, "%s = fcmp oge double %s, %s", hi.t, v1.t, thresh);
    Val v2 = newreg(l);
    ins(l, "%s = select i1 %s, double %s, double %s", v2.t, hi.t, thresh, v1.t);
    Val res = newreg(l);
    if (to == TY_U64) {
        /* v2 is either < 2^64 (fptoui-safe) or exactly the threshold 2^64,
           which oge selects back down to u64::MAX below via a final select */
        Val raw = newreg(l);
        ins(l, "%s = fptoui double %s to i64", raw.t, v2.t);
        ins(l, "%s = select i1 %s, i64 %s, i64 %s", res.t, hi.t, dmax, raw.t);
    } else {
        ins(l, "%s = fptosi double %s to %s", res.t, v2.t, it);
        if (to == TY_I64) {
            /* hi => MAX (fptosi of 2^63 would be poison) */
            Val sel = newreg(l);
            ins(l, "%s = select i1 %s, i64 %s, i64 %s", sel.t, hi.t, dmax, res.t);
            return sel;
        }
        if (to == TY_I32) {
            Val sel = newreg(l);
            ins(l, "%s = select i1 %s, i32 %s, i32 %s", sel.t, hi.t, dmax, res.t);
            return sel;
        }
    }
    return res;
}

/* Explicit cast (§3.4). */
static Val emit_cast(L *l, Val v, TypeId from, TypeId to) {
    if (from == to) return v;
    if ((from == TY_I64 && to == TY_U64) || (from == TY_U64 && to == TY_I64)) return v;
    if (v.is_const) {
        char buf[48];
        if (from == TY_I32 && to == TY_I64) return cval(v.t); /* sign preserved already */
        if (from == TY_F64) return fptoint(l, v, to);
        if (to == TY_F64) {
            double d;
            if (from == TY_U64) d = (double)strtoull(v.t, NULL, 10);
            else d = (double)(int64_t)strtoll(v.t, NULL, 10);
            if (from == TY_I32) d = (double)(int32_t)strtol(v.t, NULL, 10);
            if (from == TY_CHAR) d = (double)(uint8_t)strtol(v.t, NULL, 10);
            f64_const(buf, sizeof buf, d);
            return cval(buf);
        }
        if (to == TY_CHAR) {
            uint64_t x = strtoull(v.t, NULL, 10);
            snprintf(buf, sizeof buf, "%u", (unsigned)(x & 0xFFu));
            return cval(buf);
        }
        if (from == TY_CHAR) {
            uint64_t x = strtoull(v.t, NULL, 10);
            return int_val(to, x);
        }
        if (from == TY_I32 && to == TY_U64) {
            int64_t x = strtoll(v.t, NULL, 10);
            snprintf(buf, sizeof buf, "%" PRIu64, (uint64_t)x);
            return cval(buf);
        }
        if ((from == TY_I64 || from == TY_U64) && to == TY_I32) {
            uint64_t x = strtoull(v.t, NULL, 10);
            i32_const(buf, sizeof buf, x);
            return cval(buf);
        }
        return v;
    }
    Val r = newreg(l);
    switch (to) {
    case TY_I64:
        if (from == TY_I32) ins(l, "%s = sext i32 %s to i64", r.t, v.t);
        else if (from == TY_U64) return v;
        else if (from == TY_F64) return fptoint(l, v, TY_I64);
        else if (from == TY_CHAR) ins(l, "%s = zext i8 %s to i64", r.t, v.t);
        break;
    case TY_U64:
        if (from == TY_I32) ins(l, "%s = sext i32 %s to i64", r.t, v.t);
        else if (from == TY_I64) return v;
        else if (from == TY_F64) return fptoint(l, v, TY_U64);
        else if (from == TY_CHAR) ins(l, "%s = zext i8 %s to i64", r.t, v.t);
        break;
    case TY_I32:
        if (from == TY_I64 || from == TY_U64) ins(l, "%s = trunc i64 %s to i32", r.t, v.t);
        else if (from == TY_F64) return fptoint(l, v, TY_I32);
        else if (from == TY_CHAR) ins(l, "%s = zext i8 %s to i32", r.t, v.t);
        break;
    case TY_CHAR:
        ins(l, "%s = trunc %s %s to i8", r.t, lty(l, from), v.t);
        break;
    case TY_F64:
        if (from == TY_U64) ins(l, "%s = uitofp i64 %s to double", r.t, v.t);
        else if (from == TY_CHAR) {
            Val wide = newreg(l);
            ins(l, "%s = zext i8 %s to i64", wide.t, v.t);
            ins(l, "%s = sitofp i64 %s to double", r.t, wide.t);
        } else
            ins(l, "%s = sitofp %s %s to double", r.t, lty(l, from), v.t);
        break;
    default:
        return v;
    }
    return r;
}

/* -------------------------------------------------------------- folding */

static uint64_t asr_bits(uint64_t x, uint64_t s, uint32_t bits) {
    if (s == 0) return x;
    uint64_t sign = (x >> (bits - 1)) & 1u;
    uint64_t logical = x >> s;
    if (!sign) return logical;
    uint64_t mask = (~(uint64_t)0) << (bits - s);
    uint64_t m = bits == 64 ? mask : (mask & ((UINT64_C(1) << bits) - 1));
    return logical | m;
}

static void emit_div_check(L *l, Val a, TypeId t, Val b, bool signedt, SrcLoc loc) {
    /* R0101 (div by zero) and R0102 (INT::MIN / -1, i32 and i64) — separate
     * fail blocks so the reported code is exact. */
    l->use_rt_fail = true;
    const char *it = lty(l, t);
    uint64_t min = (t == TY_I64) ? (uint64_t)INT64_MIN : (uint64_t)(int32_t)INT32_MIN;
    char minc[32];
    i64_const(minc, sizeof minc, min);
    uint32_t nb = l->nblock++;

    char fz[24], c1[24], c2[24], cont[24], fo[24];
    snprintf(fz, sizeof fz, "failzero%u", nb);
    snprintf(c1, sizeof c1, "ckz%u", nb);
    snprintf(c2, sizeof c2, "ckm%u", nb);
    snprintf(cont, sizeof cont, "contdiv%u", nb);
    snprintf(fo, sizeof fo, "failovf%u", nb);

    Val z = newreg(l);
    ins(l, "%s = icmp eq %s %s, 0", z.t, it, b.t);
    if (signedt) {
        ins(l, "br i1 %s, label %%%s, label %%%s", z.t, fz, c1);
        sb_printf(&l->body, "%s:\n", c1);
        Val nm1 = newreg(l);
        ins(l, "%s = icmp eq %s %s, -1", nm1.t, it, b.t);
        ins(l, "br i1 %s, label %%%s, label %%%s", nm1.t, c2, cont);
        sb_printf(&l->body, "%s:\n", c2);
        Val lmn = newreg(l);
        ins(l, "%s = icmp eq %s %s, %s", lmn.t, it, a.t, minc);
        ins(l, "br i1 %s, label %%%s, label %%%s", lmn.t, fo, cont);
    } else {
        ins(l, "br i1 %s, label %%%s, label %%%s", z.t, fz, cont);
    }
    sb_printf(&l->body, "%s:\n", cont);

    sb_printf(&l->fails, "%s:\n", fz);
    fails_ins(l, "call void @kite_rt_fail(i32 101, ptr %s, i32 %u, i32 %u, ptr %s)",
              loc_global(l), loc.line, loc.col,
              msg_global(l, "integer division by zero"));
    fails_ins(l, "unreachable");
    if (signedt) {
        sb_printf(&l->fails, "%s:\n", fo);
        fails_ins(l, "call void @kite_rt_fail(i32 102, ptr %s, i32 %u, i32 %u, ptr %s)",
                  loc_global(l), loc.line, loc.col,
                  msg_global(l, "signed division overflow"));
        fails_ins(l, "unreachable");
    }
}
static bool fold_int_binop(BinOp op, uint64_t a, uint64_t b, uint32_t bits, bool unsignedt,
                           uint64_t *res, bool *runtime_fail) {
    uint64_t mask = bits == 64 ? ~(uint64_t)0 : ((UINT64_C(1) << bits) - 1);
    switch (op) {
    case B_ADD: *res = (a + b) & mask; return true;
    case B_SUB: *res = (a - b) & mask; return true;
    case B_MUL: *res = (a * b) & mask; return true;
    case B_DIV: case B_MOD: {
        if (b == 0) { *runtime_fail = true; return false; }
        /* signed MIN / -1 overflows (R0102) — leave to the runtime check */
        uint64_t min = bits == 64 ? (uint64_t)INT64_MIN : (uint64_t)INT32_MIN;
        if (!unsignedt && ((b & mask) == ((uint64_t)(-1) & mask)) && ((a & mask) == min)) {
            *runtime_fail = true;
            return false;
        }
        if (unsignedt) {
            *res = op == B_DIV ? (a / b) & mask : (a % b) & mask;
        } else {
            int64_t sa = bits == 64 ? (int64_t)a : (int32_t)(uint32_t)a;
            int64_t sb = bits == 64 ? (int64_t)b : (int32_t)(uint32_t)b;
            if (sb == -1) { *res = (uint64_t)(0 - sa) & mask; return true; }
            int64_t q = op == B_DIV ? sa / sb : sa % sb;
            *res = ((uint64_t)q) & mask;
        }
        return true;
    }
    case B_SHL: *res = (a << (b & (bits - 1))) & mask; return true;
    case B_SHR: {
        uint64_t s = b & (bits - 1);
        *res = unsignedt ? (a >> s) : asr_bits(a, s, bits);
        return true;
    }
    case B_AND: *res = a & b; return true;
    case B_OR: *res = a | b; return true;
    case B_XOR: *res = a ^ b; return true;
    default: return false;
    }
}

/* --------------------------------------------------------------- exprs */

static Val emit_expr(L *l, Expr *e);

static Val emit_binary(L *l, Expr *e) {
    BinOp op = e->as.binary.op;
    Expr *le = e->as.binary.l, *re = e->as.binary.r;
    Val a = emit_expr(l, le);
    Val b = emit_expr(l, re);
    TypeId t = e->type;

    /* constant folding (§7.5 requires folded constants in M1) */
    if (a.is_const && b.is_const && ty_is_num(t)) {
        if (t == TY_F64) {
            double x = strtod(a.t, NULL), y = strtod(b.t, NULL);
            double d = 0;
            switch (op) {
            case B_ADD: d = x + y; break;
            case B_SUB: d = x - y; break;
            case B_MUL: d = x * y; break;
            case B_DIV: d = x / y; break; /* IEEE, never traps (§3.5) */
            case B_MOD: d = fmod(x, y); break;
            default: goto emit_op;
            }
            char buf[48];
            f64_const(buf, sizeof buf, d);
            return cval(buf);
        }
        uint32_t bits = t == TY_I32 ? 32 : 64;
        bool uns = t == TY_U64;
        uint64_t x = strtoull(a.t, NULL, 10);
        uint64_t y = strtoull(b.t, NULL, 10);
        uint64_t res = 0;
        bool rt_fail = false;
        if (fold_int_binop(op, x, y, bits, uns, &res, &rt_fail)) {
            char buf[48];
            if (t == TY_I32) i32_const(buf, sizeof buf, res);
            else i64_const(buf, sizeof buf, res);
            return cval(buf);
        }
        /* rt_fail (const 0 divisor / MIN / -1): fall through to the checked
         * runtime sequence so the R0101/R0102 abort fires at run time */
    }
emit_op:
    /* unify operand widths to the unified result type (implicit conversions
     * of §3.3: i32->i64, i32/i64->f64; sema guarantees these are the only
     * mixed pairs reaching here) */
    a = convert_to(l, a, le->type, t);
    if (op != B_SHL && op != B_SHR)
        b = convert_to(l, b, re->type, t);
    if (op == B_SHL || op == B_SHR) {
        /* mask the amount to the lhs width (D14); result type = lhs type */
        if (b.is_const) {
            uint64_t s = strtoull(b.t, NULL, 10) & (t == TY_I32 ? 31u : 63u);
            if (s == 0) return a; /* x << 0 == x */
            b = int_val(t, s);
        } else {
            b = int_convert_to(l, b, re->type, t);
            Val m = newreg(l);
            ins(l, "%s = and %s %s, %u", m.t, lty(l, t), b.t, t == TY_I32 ? 31u : 63u);
            b = m;
        }
        Val r = newreg(l);
        if (op == B_SHL) ins(l, "%s = shl %s %s, %s", r.t, lty(l, t), a.t, b.t);
        else if (t == TY_U64) ins(l, "%s = lshr i64 %s, %s", r.t, a.t, b.t);
        else ins(l, "%s = ashr %s %s, %s", r.t, lty(l, t), a.t, b.t);
        return r;
    }
    if (op == B_DIV || op == B_MOD) {
        if (t == TY_F64) {
            Val r = newreg(l);
            ins(l, "%s = %s double %s, %s", r.t,
                op == B_DIV ? "fdiv" : "frem", a.t, b.t);
            return r;
        }
        bool signedt = t != TY_U64;
        emit_div_check(l, a, t, b, signedt, e->loc);
        Val r = newreg(l);
        const char *iop = op == B_DIV ? (signedt ? "sdiv" : "udiv")
                                      : (signedt ? "srem" : "urem");
        ins(l, "%s = %s %s %s, %s", r.t, iop, lty(l, t), a.t, b.t);
        return r;
    }
    const char *iop;
    if (t == TY_F64)
        iop = op == B_ADD ? "fadd" : op == B_SUB ? "fsub" : "fmul";
    else
        iop = op == B_ADD ? "add" : op == B_SUB ? "sub" : op == B_MUL ? "mul"
                     : op == B_AND ? "and" : op == B_OR ? "or" : op == B_XOR ? "xor" : "?";
    Val r = newreg(l);
    ins(l, "%s = %s %s %s, %s", r.t, iop, lty(l, t), a.t, b.t);
    return r;
}

static Val emit_expr(L *l, Expr *e) {
    switch (e->kind) {
    case EX_INT:
        return int_val(e->type, e->as.int_lit.v);
    case EX_FLOAT: {
        char buf[48];
        f64_const(buf, sizeof buf, e->as.float_lit.v);
        return cval(buf);
    }
    case EX_STR:
        return str_global(l, e->as.str_lit.p, e->as.str_lit.len);
    case EX_CHAR:
        return int_val(TY_CHAR, e->as.char_lit.v);
    case EX_BOOL:
        return bool_val(e->as.bool_lit.v);
    case EX_IDENT: {
        const Slot *s = lookup_slot(l, e->as.ident.name);
        if (!s) return cval("0"); /* unreachable: sema resolved all names */
        Val r = newreg(l);
        ins(l, "%s = load %s, ptr %s", r.t, lty(l, s->type), s->reg);
        return r;
    }
    case EX_UNARY: {
        Val v = emit_expr(l, e->as.unary.e);
        TypeId t = e->type;
        if (v.is_const) {
            if (e->as.unary.op == U_NEG) {
                if (t == TY_F64) {
                    double d = -strtod(v.t, NULL);
                    char buf[48];
                    f64_const(buf, sizeof buf, d);
                    return cval(buf);
                }
                uint32_t bits = t == TY_I32 ? 32 : 64;
                uint64_t mask = bits == 64 ? ~(uint64_t)0 : ((UINT64_C(1) << bits) - 1);
                uint64_t x = strtoull(v.t, NULL, 10);
                uint64_t res = (0 - x) & mask;
                char buf[48];
                if (t == TY_I32) i32_const(buf, sizeof buf, res);
                else i64_const(buf, sizeof buf, res);
                return cval(buf);
            }
            if (e->as.unary.op == U_BITNOT) {
                uint32_t bits = t == TY_I32 ? 32 : 64;
                uint64_t mask = bits == 64 ? ~(uint64_t)0 : ((UINT64_C(1) << bits) - 1);
                uint64_t x = strtoull(v.t, NULL, 10);
                uint64_t res = (~x) & mask;
                char buf[48];
                if (t == TY_I32) i32_const(buf, sizeof buf, res);
                else i64_const(buf, sizeof buf, res);
                return cval(buf);
            }
        }
        Val r = newreg(l);
        if (e->as.unary.op == U_NEG) {
            if (t == TY_F64) ins(l, "%s = fneg double %s", r.t, v.t);
            else ins(l, "%s = sub %s 0, %s", r.t, lty(l, t), v.t);
        } else { /* BITNOT */
            ins(l, "%s = xor %s %s, -1", r.t, lty(l, t), v.t);
        }
        return r;
    }
    case EX_BINARY:
        return emit_binary(l, e);
    case EX_CAST: {
        Val v = emit_expr(l, e->as.cast.e);
        return emit_cast(l, v, e->as.cast.e->type, e->type);
    }
    default:
        /* gated by sema (E8001) before lowering — unreachable in M1 */
        return cval("0");
    }
}

/* ------------------------------------------------------------ statements */

static void emit_stmt(L *l, Stmt *s);

static void emit_out(L *l, Stmt *s) {
    if (!s->as.out.has_value) {
        l->use_nl = true;
        ins(l, "call void @kite_nl()");
        return;
    }
    Expr *e = s->as.out.value;
    Val v = emit_expr(l, e);
    switch (e->type) {
    case TY_I32: {
        l->use_out[0] = true;
        Val w = convert_to(l, v, TY_I32, TY_I64);
        ins(l, "call void @kite_out_i64(i64 %s)", w.t);
        break;
    }
    case TY_I64:
        l->use_out[1] = true;
        ins(l, "call void @kite_out_i64(i64 %s)", v.t);
        break;
    case TY_U64:
        l->use_out[2] = true;
        ins(l, "call void @kite_out_u64(i64 %s)", v.t);
        break;
    case TY_F64:
        l->use_out[3] = true;
        ins(l, "call void @kite_out_f64(double %s)", v.t);
        break;
    case TY_BOOL: {
        l->use_out[4] = true;
        if (v.is_const) {
            ins(l, "call void @kite_out_bool(i8 %s)", strcmp(v.t, "true") == 0 ? "1" : "0");
        } else {
            Val w = newreg(l);
            ins(l, "%s = zext i1 %s to i8", w.t, v.t);
            ins(l, "call void @kite_out_bool(i8 %s)", w.t);
        }
        break;
    }
    case TY_CHAR:
        l->use_out[5] = true;
        ins(l, "call void @kite_out_char(i8 %s)", v.t);
        break;
    case TY_STR: {
        l->use_out[6] = true;
        char len[24];
        snprintf(len, sizeof len, "%u", e->as.str_lit.len);
        ins(l, "call void @kite_out_str(ptr %s, i64 %s)", v.t, len);
        break;
    }
    default:
        break;
    }
    if (s->as.out.newline) {
        l->use_nl = true;
        ins(l, "call void @kite_nl()");
    }
}

static void emit_assign(L *l, Stmt *s) {
    const Slot *slot = lookup_slot(l, s->as.assign.target->as.ident.name);
    if (!slot) return;
    TypeId t = slot->type;
    if (s->as.assign.op == TK_ASSIGN) {
        Val v = emit_expr(l, s->as.assign.value);
        v = convert_to(l, v, s->as.assign.value->type, t);
        ins(l, "store %s %s, ptr %s", lty(l, t), v.t, slot->reg);
        return;
    }
    /* Compound: sema guarantees the unified type equals the slot type (the
     * result must be implicitly convertible back), so the op runs in t. */
    Val old = newreg(l);
    ins(l, "%s = load %s, ptr %s", old.t, lty(l, t), slot->reg);
    Val v = emit_expr(l, s->as.assign.value);
    v = convert_to(l, v, s->as.assign.value->type, t);
    Val a = old;

    TokenKind op = s->as.assign.op;
    if (op == TK_SLASHEQ || op == TK_PERCENTEQ) {
        Val r = newreg(l);
        if (t == TY_F64) {
            ins(l, "%s = %s double %s, %s", r.t,
                op == TK_SLASHEQ ? "fdiv" : "frem", a.t, v.t);
        } else {
            bool signedt = t != TY_U64;
            emit_div_check(l, a, t, v, signedt, s->loc);
            const char *iop = op == TK_SLASHEQ ? (signedt ? "sdiv" : "udiv")
                                              : (signedt ? "srem" : "urem");
            ins(l, "%s = %s %s %s, %s", r.t, iop, lty(l, t), a.t, v.t);
        }
        ins(l, "store %s %s, ptr %s", lty(l, t), r.t, slot->reg);
        return;
    }
    Val r = newreg(l);
    if (op == TK_SHLEQ || op == TK_SHREQ) {
        if (v.is_const) {
            uint64_t sv = strtoull(v.t, NULL, 10) & (t == TY_I32 ? 31u : 63u);
            if (sv == 0) return; /* x <<= 0 */
            v = int_val(t, sv);
        } else {
            Val m = newreg(l);
            ins(l, "%s = and %s %s, %u", m.t, lty(l, t), v.t, t == TY_I32 ? 31u : 63u);
            v = m;
        }
        const char *iop = op == TK_SHLEQ ? "shl" : (t == TY_U64 ? "lshr" : "ashr");
        ins(l, "%s = %s %s %s, %s", r.t, iop, lty(l, t), a.t, v.t);
        ins(l, "store %s %s, ptr %s", lty(l, t), r.t, slot->reg);
        return;
    }
    const char *iop;
    if (t == TY_F64)
        iop = op == TK_PLUSEQ ? "fadd" : op == TK_MINUSEQ ? "fsub" : "fmul";
    else
        iop = op == TK_PLUSEQ ? "add" : op == TK_MINUSEQ ? "sub"
              : op == TK_STAREQ ? "mul" : op == TK_AMPEQ ? "and"
              : op == TK_PIPEEQ ? "or" : op == TK_CARETEQ ? "xor" : "?";
    ins(l, "%s = %s %s %s, %s", r.t, iop, lty(l, t), a.t, v.t);
    ins(l, "store %s %s, ptr %s", lty(l, t), r.t, slot->reg);
}

static void emit_stmt(L *l, Stmt *s) {
    if (l->terminated) return;
    switch (s->kind) {
    case ST_LET: {
        Val v = emit_expr(l, s->as.let.init);
        TypeId t = s->as.let.init->type;
        if (s->as.let.has_ann) {
            /* annotation is the declared type; convert implicitly if needed */
            TypeId ann = TY_NONE;
            switch (s->as.let.ann->prim) {
            case TK_KW_I32: ann = TY_I32; break;
            case TK_KW_I64: ann = TY_I64; break;
            case TK_KW_U64: ann = TY_U64; break;
            case TK_KW_F64: ann = TY_F64; break;
            case TK_KW_BOOL: ann = TY_BOOL; break;
            case TK_KW_CHAR: ann = TY_CHAR; break;
            case TK_KW_STR: ann = TY_STR; break;
            default: ann = t; break;
            }
            v = convert_to(l, v, t, ann);
            t = ann;
        }
        Val slot = newreg(l);
        ins(l, "%s = alloca %s", slot.t, lty(l, t));
        ins(l, "store %s %s, ptr %s", lty(l, t), v.t, slot.t);
        declare_slot(l, s->as.let.name, slot.t, t);
        return;
    }
    case ST_ASSIGN:
        emit_assign(l, s);
        return;
    case ST_OUT:
        emit_out(l, s);
        return;
    case ST_RETURN:
        ins(l, "ret i32 0");
        l->terminated = true;
        return;
    case ST_BLOCK:
        push_scope(l);
        for (uint32_t i = 0; i < s->as.block.n; i++) emit_stmt(l, s->as.block.items[i]);
        pop_scope(l);
        return;
    default:
        return; /* gated by sema (E8001) */
    }
}

/* ---------------------------------------------------------------- module */

char *lower_module(Arena *a, TypeTable *tt, InternTable *it, Module *m, const char *file_name) {
    L l;
    memset(&l, 0, sizeof l);
    l.a = a;
    l.tt = tt;
    l.it = it;
    l.file_name = file_name;
    l.vreg = 0;
    l.nblock = 0;
    l.gstr = 0;
    l.gloc = 0;
    l.gmsg = 0;
    l.terminated = false;
    l.nscope = 0;
    sb_init(&l.body, a);
    sb_init(&l.fails, a);
    sb_init(&l.globals, a);

    Item *main_fn = NULL;
    for (uint32_t i = 0; i < m->n; i++)
        if (m->items[i]->kind == IT_FN) {
            const char *n = intern_ptr(it, m->items[i]->as.fn.name);
            if (strcmp(n, "main") == 0) main_fn = m->items[i];
        }

    SB out;
    sb_init(&out, a);
    if (!main_fn) return out.p; /* sema guarantees main exists */

    sb_printf(&out, "; ModuleID = '%s'\n", file_name);
    sb_printf(&out, "source_filename = \"%s\"\n", file_name);
    if (KITE_TARGET_TRIPLE[0])
        sb_printf(&out, "target triple = \"%s\"\n", KITE_TARGET_TRIPLE);
    sb_putc(&out, '\n');

    /* emit the body first: we learn which runtime decls are used */
    push_scope(&l);
    for (uint32_t i = 0; i < main_fn->as.fn.body->as.block.n; i++)
        emit_stmt(&l, main_fn->as.fn.body->as.block.items[i]);
    pop_scope(&l);
    if (!l.terminated) {
        sb_puts(&l.body, "  ret i32 0\n");
        l.terminated = true;
    }

    /* use_out flags: 0=i32 1=i64 (both -> out_i64), 2=u64, 3=f64, 4=bool,
       5=char, 6=str; emitted in this fixed order for determinism. */
    static const char *const DECLS[] = {
        "declare void @kite_out_i64(i64)",
        "declare void @kite_out_u64(i64)",
        "declare void @kite_out_f64(double)",
        "declare void @kite_out_bool(i8)",
        "declare void @kite_out_char(i8)",
        "declare void @kite_out_str(ptr, i64)",
        "declare void @kite_nl()",
    };
    bool use[7] = {
        (l.use_out[0] || l.use_out[1]), /* i32/i64 share kite_out_i64 (§5.5) */
        l.use_out[2],                   /* u64 */
        l.use_out[3],                   /* f64 */
        l.use_out[4],                   /* bool */
        l.use_out[5],                   /* char */
        l.use_out[6],                   /* str */
        l.use_nl,
    };
    for (int i = 0; i < 7; i++) {
        if (use[i]) {
            sb_puts(&out, DECLS[i]);
            sb_putc(&out, '\n');
        }
    }
    if (l.use_rt_fail) {
        sb_puts(&out, "declare void @kite_rt_fail(i32, ptr, i32, i32, ptr)\n");
    }
    if (l.globals.len) {
        sb_putc(&out, '\n');
        sb_putn(&out, l.globals.p, l.globals.len);
    }
    sb_putc(&out, '\n');
    sb_puts(&out, "define i32 @main() {\nentry:\n");
    sb_putn(&out, l.body.p, l.body.len);
    if (l.fails.len) {
        sb_putn(&out, l.fails.p, l.fails.len);
    }
    sb_puts(&out, "}\n");
    return out.p;
}
