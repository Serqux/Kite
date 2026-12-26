/* parser.c — the full Kite v0.1 grammar (Appendix C), one token of lookahead,
 * no backtracking. Error codes: E1001–E1005 (syntax), E2001 (duplicate
 * parameter), E3014 (non-lvalue assignment target), E6001 (depth cap).
 * M1 policy (§4.7): fail fast at the first error. */
#include "parser.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    Arena *a;
    Diags *d;
    InternTable *it;
    Token *t;
    uint32_t n, pos;
    int depth;
    bool failed;
    bool cond_mode; /* §4.6 R1: no struct literals at condition heads */
    InternId cur_fn;
    SrcLoc prev_end; /* end of the last consumed token (for E1002) */
} P;

/* --------------------------------------------------------------- helpers */

static Token *cur(P *p) { return &p->t[p->pos]; }

static Token *peek2(P *p) {
    return p->pos + 1 < p->n ? &p->t[p->pos + 1] : &p->t[p->n - 1];
}

static void tok_text(Token *t, char *buf, size_t cap) {
    size_t n = t->text_len;
    if (n >= cap) n = cap - 1;
    memcpy(buf, t->text, n);
    buf[n] = '\0';
}

/* "'}'" or "end of file" — describes the current token. `buf` is a caller
 * array; the guard keeps fortified snprintf destinations provably non-NULL
 * (see the fortify note in sbuf.c). */
static const char *found_desc(P *p, char *buf, size_t cap) {
    if (cur(p)->kind == TK_EOF) return "end of file";
    if (!buf || cap < 4) return "?";
    char raw[64];
    tok_text(cur(p), raw, sizeof raw);
    snprintf(buf, cap, "'%s'", raw);
    return buf;
}

static SrcLoc tok_end(Token *t) {
    uint32_t cps = 0;
    for (uint32_t i = 0; i < t->text_len; i++)
        if (((uint8_t)t->text[i] & 0xC0) != 0x80) cps++;
    if (cps == 0) cps = 1;
    return (SrcLoc){t->loc.line, t->loc.col + cps};
}

static void adv(P *p) {
    if (p->pos + 1 < p->n) p->prev_end = tok_end(&p->t[p->pos]);
    p->pos++;
}

static bool check(P *p, TokenKind k) { return cur(p)->kind == k; }

static bool eat(P *p, TokenKind k) {
    if (check(p, k)) {
        adv(p);
        return true;
    }
    return false;
}

static void fail(P *p, SrcLoc loc, uint32_t span, const char *code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    diag_error(p->d, loc, span, code, "%s", buf);
    p->failed = true;
}

static bool depth_enter(P *p) {
    if (++p->depth > KITE_MAX_DEPTH) {
        fail(p, cur(p)->loc, 1, "E6001",
             "expression or statement nesting exceeds %d", KITE_MAX_DEPTH);
        return false;
    }
    return true;
}
static void depth_leave(P *p) { p->depth--; }

static bool expect(P *p, TokenKind k, const char *what) {
    if (eat(p, k)) return true;
    char db[96];
    fail(p, cur(p)->loc, cur(p)->text_len ? cur(p)->text_len : 1, "E1001",
         "expected %s, found %s", what, found_desc(p, db, sizeof db));
    return false;
}

/* E1002 with the §6.1 note when the found token closes the current fn block. */
static void expect_stmt_semi(P *p) {
    if (eat(p, TK_SEMI)) return;
    char db[96];
    fail(p, p->prev_end, 1, "E1002", "expected ';' after statement, found %s",
         found_desc(p, db, sizeof db));
    if (cur(p)->kind == TK_RBRACE && p->cur_fn != 0)
        diag_note_last(p->d, "'}' at %u:%u closes block of '%s'", cur(p)->loc.line,
                       cur(p)->loc.col, intern_ptr(p->it, p->cur_fn));
}

static void *mk(P *p, size_t size) { return arena_alloc(p->a, size, 16); }

static Expr *new_expr(P *p, ExprKind k, SrcLoc loc) {
    Expr *e = mk(p, sizeof(Expr));
    memset(e, 0, sizeof *e);
    e->kind = k;
    e->loc = loc;
    return e;
}

static Stmt *new_stmt(P *p, StmtKind k, SrcLoc loc) {
    Stmt *s = mk(p, sizeof(Stmt));
    memset(s, 0, sizeof *s);
    s->kind = k;
    s->loc = loc;
    return s;
}

static InternId intern_tok(P *p, Token *t) {
    return intern_get(p->it, t->text, t->text_len);
}

/* ----------------------------------------------------------------- types */

static TypeRef *new_typeref(P *p, int k, SrcLoc loc);

static TypeRef *parse_type(P *p);

static TypeRef *new_typeref(P *p, int k, SrcLoc loc) {
    TypeRef *t = mk(p, sizeof(TypeRef));
    memset(t, 0, sizeof *t);
    t->kind = (TypeRefKind)k;
    t->loc = loc;
    return t;
}

/* ------------------------------------------------------------------ items */

static Stmt *parse_block(P *p);

static TypeRef *parse_type(P *p) {
    if (p->failed) return NULL;
    Token *t = cur(p);
    switch (t->kind) {
    case TK_KW_VOID: case TK_KW_I32: case TK_KW_I64: case TK_KW_U64:
    case TK_KW_F64: case TK_KW_BOOL: case TK_KW_CHAR: case TK_KW_STR: {
        adv(p);
        TypeRef *tr = new_typeref(p, TR_PRIM, t->loc);
        tr->prim = t->kind;
        return tr;
    }
    case TK_LBRACKET: {
        adv(p); /* '[' */
        if (!expect(p, TK_RBRACKET, "']' (slice types are '[]T')")) return NULL;
        TypeRef *inner = parse_type(p);
        if (!inner) return NULL;
        TypeRef *tr = new_typeref(p, TR_SLICE, t->loc);
        tr->inner = inner;
        return tr;
    }
    case TK_AMP: {
        adv(p);
        bool is_mut = false;
        if (eat(p, TK_KW_MUT)) is_mut = true;
        TypeRef *inner = parse_type(p);
        if (!inner) return NULL;
        TypeRef *tr = new_typeref(p, TR_REF, t->loc);
        tr->inner = inner;
        tr->is_mut = is_mut;
        return tr;
    }
    case TK_IDENT: {
        adv(p);
        TypeRef *tr = new_typeref(p, TR_IDENT, t->loc);
        tr->name = intern_tok(p, t);
        return tr;
    }
    default: {
        char db[96];
        fail(p, t->loc, t->text_len ? t->text_len : 1, "E1001",
             "expected a type, found %s", found_desc(p, db, sizeof db));
        return NULL;
    }
    }
}

static bool is_assign_op(TokenKind k) {
    switch (k) {
    case TK_ASSIGN: case TK_PLUSEQ: case TK_MINUSEQ: case TK_STAREQ:
    case TK_SLASHEQ: case TK_PERCENTEQ: case TK_SHLEQ: case TK_SHREQ:
    case TK_AMPEQ: case TK_PIPEEQ: case TK_CARETEQ:
        return true;
    default:
        return false;
    }
}

static bool is_lvalue(Expr *e) {
    switch (e->kind) {
    case EX_IDENT: return true;
    case EX_INDEX: return is_lvalue(e->as.index.base);
    case EX_FIELD: return is_lvalue(e->as.field.base);
    case EX_UNARY: return e->as.unary.op == U_DEREF; /* *p: referent checked at sema */
    default: return false;
    }
}

static bool parse_lvalue_or_none(P *p, Expr *e) {
    if (is_lvalue(e)) return true;
    fail(p, e->loc, 1, "E3014", "invalid assignment target (expected a variable, element, or field)");
    return false;
}

/* ------------------------------------------------------------ expressions */

static Expr *parse_expr(P *p);

static Expr *parse_arg_list(P *p) { /* at '(' of a call */
    Token *open = cur(p);
    adv(p);
    Expr **args = NULL;
    uint32_t n = 0, cap = 0;
    if (!check(p, TK_RPAREN)) {
        for (;;) {
            Expr *a = parse_expr(p);
            if (!a) return NULL;
            if (n == cap) {
                uint32_t ncap = cap ? cap * 2 : 4;
                Expr **na = mk(p, ncap * sizeof(Expr *));
                if (n) memcpy(na, args, n * sizeof(Expr *));
                args = na;
                cap = ncap;
            }
            args[n++] = a;
            if (eat(p, TK_COMMA)) {
                if (check(p, TK_RPAREN)) break; /* trailing comma */
                continue;
            }
            break;
        }
    }
    if (!expect(p, TK_RPAREN, "')' after arguments")) {
        (void)open;
        return NULL;
    }
    Expr *c = new_expr(p, EX_CALL, open->loc);
    c->as.call.args = args;
    c->as.call.argc = n;
    return c;
}

static Expr *parse_primary(P *p) {
    if (p->failed) return NULL;
    Token *t = cur(p);
    switch (t->kind) {
    case TK_INT: {
        adv(p);
        Expr *e = new_expr(p, EX_INT, t->loc);
        e->as.int_lit.v = t->int_val;
        e->as.int_lit.suffix = t->suffix;
        return e;
    }
    case TK_FLOAT: {
        adv(p);
        Expr *e = new_expr(p, EX_FLOAT, t->loc);
        e->as.float_lit.v = t->float_val;
        return e;
    }
    case TK_STR: {
        adv(p);
        Expr *e = new_expr(p, EX_STR, t->loc);
        e->as.str_lit.p = t->str_val;
        e->as.str_lit.len = t->str_len;
        return e;
    }
    case TK_CHAR: {
        adv(p);
        Expr *e = new_expr(p, EX_CHAR, t->loc);
        e->as.char_lit.v = t->char_val;
        return e;
    }
    case TK_KW_TRUE:
    case TK_KW_FALSE: {
        adv(p);
        Expr *e = new_expr(p, EX_BOOL, t->loc);
        e->as.bool_lit.v = (t->kind == TK_KW_TRUE);
        return e;
    }
    case TK_IDENT: {
        if (peek2(p)->kind == TK_LBRACE) {
            /* struct literal — but not in a condition head (§4.6 R1) */
            if (p->cond_mode) {
                char name[64];
                tok_text(t, name, sizeof name);
                fail(p, t->loc, t->text_len, "E1004",
                     "'struct' literal in condition head must be parenthesized ('%s { ... }' is ambiguous with the block)",
                     name);
                return NULL;
            }
            adv(p); /* IDENT */
            adv(p); /* '{' */
            StructFieldInit *fs = NULL;
            uint32_t n = 0, cap = 0;
            if (!check(p, TK_RBRACE)) {
                for (;;) {
                    Token *f = cur(p);
                    if (!expect(p, TK_IDENT, "field name in struct literal")) return NULL;
                    if (!expect(p, TK_COLON, "':' after field name")) return NULL;
                    Expr *v = parse_expr(p);
                    if (!v) return NULL;
                    if (n == cap) {
                        uint32_t ncap = cap ? cap * 2 : 4;
                        StructFieldInit *nf = mk(p, ncap * sizeof *nf);
                        if (n) memcpy(nf, fs, n * sizeof *nf);
                        fs = nf;
                        cap = ncap;
                    }
                    fs[n].name = intern_tok(p, f);
                    fs[n].value = v;
                    n++;
                    if (eat(p, TK_COMMA)) {
                        if (check(p, TK_RBRACE)) break;
                        continue;
                    }
                    break;
                }
            }
            if (!expect(p, TK_RBRACE, "'}' closing struct literal")) return NULL;
            Expr *e = new_expr(p, EX_STRUCT, t->loc);
            e->as.struct_lit.name = intern_tok(p, t);
            e->as.struct_lit.f = fs;
            e->as.struct_lit.n = n;
            return e;
        }
        adv(p);
        Expr *e = new_expr(p, EX_IDENT, t->loc);
        e->as.ident.name = intern_tok(p, t);
        return e;
    }
    case TK_LPAREN: {
        adv(p);
        bool save = p->cond_mode;
        p->cond_mode = false; /* parens clear the R1 restriction */
        Expr *e = parse_expr(p);
        p->cond_mode = save;
        if (!e) return NULL;
        if (!expect(p, TK_RPAREN, "')'")) return NULL;
        return e;
    }
    case TK_LBRACKET: {
        adv(p); /* '[' */
        Expr **items = NULL;
        uint32_t n = 0, cap = 0;
        if (!check(p, TK_RBRACKET)) {
            for (;;) {
                Expr *a = parse_expr(p);
                if (!a) return NULL;
                if (n == cap) {
                    uint32_t ncap = cap ? cap * 2 : 4;
                    Expr **ni = mk(p, ncap * sizeof(Expr *));
                    if (n) memcpy(ni, items, n * sizeof(Expr *));
                    items = ni;
                    cap = ncap;
                }
                items[n++] = a;
                if (eat(p, TK_COMMA)) {
                    if (check(p, TK_RBRACKET)) break;
                    continue;
                }
                break;
            }
        }
        if (!expect(p, TK_RBRACKET, "']' closing array literal")) return NULL;
        Expr *e = new_expr(p, EX_ARRAY, t->loc);
        e->as.array_lit.items = items;
        e->as.array_lit.n = n;
        return e;
    }
    default: {
        char db[96];
        fail(p, t->loc, t->text_len ? t->text_len : 1, "E1001",
             "expected an expression, found %s", found_desc(p, db, sizeof db));
        return NULL;
    }
    }
}

static Expr *parse_primary(P *p);
static Expr *parse_postfix(P *p);

static Expr *parse_unary(P *p) {
    if (p->failed) return NULL;
    if (!depth_enter(p)) return NULL;
    Token *t = cur(p);
    UnOp op = U_NEG;
    bool is_ref = false, ref_mut = false;
    if (t->kind == TK_MINUS) op = U_NEG;
    else if (t->kind == TK_BANG) op = U_NOT;
    else if (t->kind == TK_TILDE) op = U_BITNOT;
    else if (t->kind == TK_STAR) op = U_DEREF;
    else if (t->kind == TK_AMP) {
        is_ref = true;
        ref_mut = false;
    } else {
        Expr *e = parse_postfix(p);
        depth_leave(p);
        return e;
    }
    adv(p);
    if (is_ref && check(p, TK_KW_MUT)) {
        adv(p);
        ref_mut = true;
    }
    Expr *operand = parse_unary(p);
    depth_leave(p);
    if (!operand) return NULL;
    if (is_ref) {
        Expr *r = new_expr(p, EX_REF, t->loc);
        r->as.ref.target = operand;
        r->as.ref.is_mut = ref_mut;
        return r;
    }
    Expr *e = new_expr(p, EX_UNARY, t->loc);
    e->as.unary.op = op;
    e->as.unary.e = operand;
    return e;
}

static Expr *parse_postfix(P *p) {
    Expr *e = parse_primary(p);
    if (!e) return NULL;
    for (;;) {
        if (check(p, TK_LPAREN)) {
            Expr *c = parse_arg_list(p);
            if (!c) return NULL;
            c->loc = e->loc;
            /* callee rides in as.call.name via base tracking: we re-wrap */
            if (e->kind == EX_IDENT) {
                c->as.call.name = e->as.ident.name;
            } else {
                /* syntactically a call on a non-name; sema reports E3024 */
                c->as.call.name = 0;
                (void)e;
            }
            e = c;
            continue;
        }
        if (eat(p, TK_LBRACKET)) {
            Expr *idx = parse_expr(p);
            if (!idx) return NULL;
            if (!expect(p, TK_RBRACKET, "']' closing index")) return NULL;
            Expr *ix = new_expr(p, EX_INDEX, e->loc);
            ix->as.index.base = e;
            ix->as.index.index = idx;
            e = ix;
            continue;
        }
        if (eat(p, TK_DOT)) {
            Token *f = cur(p);
            if (!expect(p, TK_IDENT, "field name after '.'")) return NULL;
            Expr *fx = new_expr(p, EX_FIELD, e->loc);
            fx->as.field.base = e;
            fx->as.field.field = intern_tok(p, f);
            e = fx;
            continue;
        }
        break;
    }
    return e;
}

static Expr *parse_cast(P *p) {
    Expr *e = parse_unary(p);
    if (!e) return NULL;
    while (check(p, TK_KW_AS)) {
        adv(p);
        TypeRef *t = parse_type(p);
        if (!t) return NULL;
        Expr *c = new_expr(p, EX_CAST, e->loc);
        c->as.cast.e = e;
        c->as.cast.to = t;
        e = c;
    }
    return e;
}

typedef struct {
    const TokenKind *ops;
    uint32_t nops;
    const TokenKind *next; /* next level's ops, NULL = multiplicative */
} BinLevel;

static const TokenKind OPS_MUL[] = {TK_STAR, TK_SLASH, TK_PERCENT};
static const TokenKind OPS_ADD[] = {TK_PLUS, TK_MINUS};
static const TokenKind OPS_SH[] = {TK_SHL, TK_SHR};
static const TokenKind OPS_AND[] = {TK_AMP};
static const TokenKind OPS_XOR[] = {TK_CARET};
static const TokenKind OPS_OR[] = {TK_PIPE};
static const TokenKind OPS_REL[] = {TK_LT, TK_LE, TK_GT, TK_GE};
static const TokenKind OPS_EQ[] = {TK_EQEQ, TK_BANGEQ};
static const TokenKind OPS_LOGAND[] = {TK_AND_AND};
static const TokenKind OPS_LOGOR[] = {TK_OR_OR};

static BinOp binop_for(TokenKind k) {
    switch (k) {
    case TK_PLUS: return B_ADD;
    case TK_MINUS: return B_SUB;
    case TK_STAR: return B_MUL;
    case TK_SLASH: return B_DIV;
    case TK_PERCENT: return B_MOD;
    case TK_SHL: return B_SHL;
    case TK_SHR: return B_SHR;
    case TK_AMP: return B_AND;
    case TK_PIPE: return B_OR;
    case TK_CARET: return B_XOR;
    case TK_EQEQ: return B_EQ;
    case TK_BANGEQ: return B_NE;
    case TK_LT: return B_LT;
    case TK_LE: return B_LE;
    case TK_GT: return B_GT;
    case TK_GE: return B_GE;
    case TK_AND_AND: return B_LOGAND;
    case TK_OR_OR: return B_LOGOR;
    default: return B_ADD;
    }
}

static const BinLevel LEVELS[] = {
    {OPS_LOGOR, 1, NULL},
    {OPS_LOGAND, 1, NULL},
    {OPS_EQ, 2, NULL},
    {OPS_REL, 4, NULL},
    {OPS_OR, 1, NULL},
    {OPS_XOR, 1, NULL},
    {OPS_AND, 1, NULL},
    {OPS_SH, 2, NULL},
    {OPS_ADD, 2, NULL},
    {OPS_MUL, 3, NULL},
};
#define LEVELS_N (int)(sizeof LEVELS / sizeof LEVELS[0])

static bool level_has(const BinLevel *lv, TokenKind k) {
    for (uint32_t i = 0; i < lv->nops; i++)
        if (lv->ops[i] == k) return true;
    return false;
}

static Expr *parse_binlevel(P *p, int level) {
    if (p->failed) return NULL;
    if (level == 0) return parse_cast(p); /* bottom of the chain (§4.4) */
    if (!depth_enter(p)) return NULL;
    Expr *left = parse_binlevel(p, level - 1);
    depth_leave(p);
    if (!left) return NULL;
    /* level LEVELS_N (from parse_expr) = logical_or == LEVELS[0];
       level 1 = multiplicative == LEVELS[LEVELS_N-1] */
    const BinLevel *lv = &LEVELS[LEVELS_N - level];
    for (;;) {
        TokenKind k = cur(p)->kind;
        if (!level_has(lv, k)) break;
        adv(p);
        if (!depth_enter(p)) return NULL;
        Expr *right = parse_binlevel(p, level - 1);
        depth_leave(p);
        if (!right) return NULL;
        Expr *b = new_expr(p, EX_BINARY, left->loc);
        b->as.binary.op = binop_for(k);
        b->as.binary.l = left;
        b->as.binary.r = right;
        left = b;
    }
    return left;
}

static Expr *parse_expr(P *p) {
    if (p->failed) return NULL;
    if (!depth_enter(p)) return NULL;
    Expr *e = parse_binlevel(p, LEVELS_N);
    depth_leave(p);
    return e;
}

static Expr *parse_condition(P *p) {
    bool save = p->cond_mode;
    p->cond_mode = true;
    Expr *e = parse_expr(p);
    p->cond_mode = save;
    return e;
}

/* ------------------------------------------------------------- statements */

static Stmt *parse_stmt(P *p);
static LetCore parse_let_core(P *p);

static LetCore parse_let_core(P *p) {
    LetCore lc = {0};
    Token *name = cur(p);
    if (!expect(p, TK_IDENT, "a name after 'let'")) return lc;
    lc.name = intern_tok(p, name);
    if (eat(p, TK_COLON)) {
        lc.ann = parse_type(p);
        if (!lc.ann) return lc;
        lc.has_ann = true;
    }
    if (!expect(p, TK_ASSIGN, "'=' in declaration")) return lc;
    lc.init = parse_expr(p);
    return lc;
}

static Stmt *parse_if_stmt(P *p) {
    if (p->failed) return NULL;
    if (!depth_enter(p)) return NULL;
    Token *t = cur(p);
    adv(p); /* 'if' */
    Expr *cond = parse_condition(p);
    if (!cond) return NULL;
    Stmt *then_blk = parse_block(p);
    if (!then_blk) return NULL;
    Stmt *s = new_stmt(p, ST_IF, t->loc);
    s->as.ifs.cond = cond;
    s->as.ifs.then_blk = then_blk;
    s->as.ifs.has_else = false;
    if (eat(p, TK_KW_ELSE)) {
        s->as.ifs.has_else = true;
        if (check(p, TK_KW_IF))
            s->as.ifs.else_stmt = parse_if_stmt(p);
        else
            s->as.ifs.else_stmt = parse_block(p);
        if (!s->as.ifs.else_stmt) return NULL;
    }
    depth_leave(p);
    return s;
}

static Stmt *parse_stmt(P *p) {
    if (p->failed) return NULL;
    if (!depth_enter(p)) return NULL;
    Stmt *s = NULL;
    Token *t = cur(p);
    switch (t->kind) {
    case TK_KW_LET: {
        adv(p);
        LetCore lc = parse_let_core(p);
        if (p->failed) return NULL;
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        s = new_stmt(p, ST_LET, t->loc);
        s->as.let = lc;
        break;
    }
    case TK_KW_CONST: {
        adv(p);
        LetCore lc = parse_let_core(p);
        if (p->failed) return NULL;
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        s = new_stmt(p, ST_CONST, t->loc);
        s->as.let = lc;
        break;
    }
    case TK_KW_IF:
        s = parse_if_stmt(p);
        break;
    case TK_KW_WHILE: {
        adv(p);
        Expr *cond = parse_condition(p);
        if (!cond) return NULL;
        Stmt *body = parse_block(p);
        if (!body) return NULL;
        s = new_stmt(p, ST_WHILE, t->loc);
        s->as.whiles.cond = cond;
        s->as.whiles.body = body;
        break;
    }
    case TK_KW_FOR: {
        adv(p);
        if (!expect(p, TK_LPAREN, "'(' after 'for'")) return NULL;
        s = new_stmt(p, ST_FOR, t->loc);
        s->as.fors.has_init = false;
        s->as.fors.has_cond = false;
        s->as.fors.has_step = false;
        if (check(p, TK_KW_LET)) {
            adv(p);
            s->as.fors.init_is_let = true;
            s->as.fors.has_init = true;
            s->as.fors.let = parse_let_core(p);
            if (p->failed) return NULL;
        } else if (!check(p, TK_SEMI)) {
            s->as.fors.init_is_let = false;
            s->as.fors.has_init = true;
            s->as.fors.expr = parse_expr(p);
            if (p->failed) return NULL;
        }
        if (!expect(p, TK_SEMI, "';' after 'for' initializer")) return NULL;
        if (!check(p, TK_SEMI)) {
            s->as.fors.has_cond = true;
            s->as.fors.cond = parse_condition(p);
            if (p->failed) return NULL;
        }
        if (!expect(p, TK_SEMI, "';' after 'for' condition")) return NULL;
        if (!check(p, TK_RPAREN)) {
            s->as.fors.has_step = true;
            Expr *e = parse_expr(p);
            if (p->failed) return NULL;
            if (is_assign_op(cur(p)->kind)) {
                if (!parse_lvalue_or_none(p, e)) return NULL;
                Token *op = cur(p);
                adv(p);
                Expr *v = parse_expr(p);
                if (p->failed) return NULL;
                s->as.fors.step_is_assign = true;
                s->as.fors.step_assign.target = e;
                s->as.fors.step_assign.op = op->kind;
                s->as.fors.step_assign.value = v;
            } else {
                s->as.fors.step_is_assign = false;
                s->as.fors.step_expr = e;
            }
        }
        if (!expect(p, TK_RPAREN, "')' closing 'for' clauses")) return NULL;
        s->as.fors.body = parse_block(p);
        if (!s->as.fors.body) return NULL;
        break;
    }
    case TK_KW_BREAK:
        adv(p);
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        s = new_stmt(p, ST_BREAK, t->loc);
        break;
    case TK_KW_CONTINUE:
        adv(p);
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        s = new_stmt(p, ST_CONTINUE, t->loc);
        break;
    case TK_KW_RETURN: {
        adv(p);
        s = new_stmt(p, ST_RETURN, t->loc);
        if (!check(p, TK_SEMI)) {
            s->as.ret.has_value = true;
            s->as.ret.value = parse_expr(p);
            if (p->failed) return NULL;
        }
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        break;
    }
    case TK_KW_OUT:
    case TK_KW_OUTLN: {
        adv(p);
        s = new_stmt(p, ST_OUT, t->loc);
        s->as.out.newline = (t->kind == TK_KW_OUTLN);
        s->as.out.has_value = false;
        if (!check(p, TK_SEMI)) {
            s->as.out.has_value = true;
            s->as.out.value = parse_expr(p);
            if (p->failed) return NULL;
        }
        if (!s->as.out.has_value && !s->as.out.newline) {
            fail(p, t->loc, 3, "E1001", "expected an expression after 'out'");
            return NULL;
        }
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        break;
    }
    case TK_LBRACE:
        s = parse_block(p);
        break;
    default: {
        /* expression statement: assignment or call only */
        Expr *e = parse_expr(p);
        if (p->failed) return NULL;
        if (is_assign_op(cur(p)->kind)) {
            if (!parse_lvalue_or_none(p, e)) return NULL;
            Token *op = cur(p);
            adv(p);
            Expr *v = parse_expr(p);
            if (p->failed) return NULL;
            expect_stmt_semi(p);
            if (p->failed) return NULL;
            s = new_stmt(p, ST_ASSIGN, e->loc);
            s->as.assign.target = e;
            s->as.assign.op = op->kind;
            s->as.assign.value = v;
            break;
        }
        if (e->kind != EX_CALL) {
            fail(p, e->loc, 1, "E1005",
                 "expression statement must be a function call (other expressions have no effect)");
            return NULL;
        }
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        s = new_stmt(p, ST_CALL, e->loc);
        s->as.call = e;
        break;
    }
    }
    depth_leave(p);
    return s;
}

static Stmt *parse_block(P *p) {
    if (p->failed) return NULL;
    Token *t = cur(p);
    if (!expect(p, TK_LBRACE, "'{' to begin a block")) return NULL;
    Stmt **items = NULL;
    uint32_t n = 0, cap = 0;
    while (!check(p, TK_RBRACE) && !check(p, TK_EOF)) {
        Stmt *s = parse_stmt(p);
        if (!s) return NULL;
        if (n == cap) {
            uint32_t ncap = cap ? cap * 2 : 8;
            Stmt **ni = mk(p, ncap * sizeof(Stmt *));
            if (n) memcpy(ni, items, n * sizeof(Stmt *));
            items = ni;
            cap = ncap;
        }
        items[n++] = s;
    }
    if (!expect(p, TK_RBRACE, "'}' closing block")) return NULL;
    Stmt *b = new_stmt(p, ST_BLOCK, t->loc);
    b->as.block.items = items;
    b->as.block.n = n;
    return b;
}

/* ------------------------------------------------------------------ items */

static Item *parse_item(P *p) {
    if (p->failed) return NULL;
    Token *t = cur(p);
    Item *it = mk(p, sizeof(Item));
    memset(it, 0, sizeof *it);
    it->loc = t->loc;
    switch (t->kind) {
    case TK_KW_FN: {
        adv(p);
        Token *name = cur(p);
        if (!expect(p, TK_IDENT, "function name after 'fn'")) return NULL;
        it->kind = IT_FN;
        it->as.fn.name = intern_tok(p, name);
        if (!expect(p, TK_LPAREN, "'(' after function name")) return NULL;
        Param *params = NULL;
        uint32_t np = 0, cap = 0;
        if (!check(p, TK_RPAREN)) {
            for (;;) {
                Token *pn = cur(p);
                if (!expect(p, TK_IDENT, "parameter name")) return NULL;
                if (!expect(p, TK_COLON, "':' after parameter name")) return NULL;
                TypeRef *ty = parse_type(p);
                if (!ty) return NULL;
                if (np == cap) {
                    uint32_t ncap = cap ? cap * 2 : 4;
                    Param *npar = mk(p, ncap * sizeof(Param));
                    if (np) memcpy(npar, params, np * sizeof(Param));
                    params = npar;
                    cap = ncap;
                }
                params[np].name = intern_tok(p, pn);
                params[np].type = ty;
                np++;
                if (eat(p, TK_COMMA)) {
                    if (check(p, TK_RPAREN)) break;
                    continue;
                }
                break;
            }
        }
        if (!expect(p, TK_RPAREN, "')' after parameters")) return NULL;
        if (!expect(p, TK_ARROW, "'->' before return type")) return NULL;
        it->as.fn.ret = parse_type(p);
        if (!it->as.fn.ret) return NULL;
        it->as.fn.params = params;
        it->as.fn.nparams = np;
        /* duplicate parameter check (E2001) */
        for (uint32_t i = 0; i < np; i++)
            for (uint32_t j = i + 1; j < np; j++)
                if (params[i].name == params[j].name) {
                    fail(p, t->loc, name->text_len, "E2001",
                         "duplicate parameter '%s'", intern_ptr(p->it, params[i].name));
                    return NULL;
                }
        InternId save_fn = p->cur_fn;
        p->cur_fn = it->as.fn.name;
        it->as.fn.body = parse_block(p);
        p->cur_fn = save_fn;
        if (!it->as.fn.body) return NULL;
        return it;
    }
    case TK_KW_STRUCT: {
        adv(p);
        Token *name = cur(p);
        if (!expect(p, TK_IDENT, "struct name after 'struct'")) return NULL;
        it->kind = IT_STRUCT;
        it->as.strct.name = intern_tok(p, name);
        if (!expect(p, TK_LBRACE, "'{' after struct name")) return NULL;
        FieldDecl *fields = NULL;
        uint32_t nf = 0, cap = 0;
        if (!check(p, TK_RBRACE)) {
            for (;;) {
                Token *fn_ = cur(p);
                if (!expect(p, TK_IDENT, "field name")) return NULL;
                if (!expect(p, TK_COLON, "':' after field name")) return NULL;
                TypeRef *ty = parse_type(p);
                if (!ty) return NULL;
                if (nf == cap) {
                    uint32_t ncap = cap ? cap * 2 : 4;
                    FieldDecl *nfd = mk(p, ncap * sizeof(FieldDecl));
                    if (nf) memcpy(nfd, fields, nf * sizeof(FieldDecl));
                    fields = nfd;
                    cap = ncap;
                }
                fields[nf].name = intern_tok(p, fn_);
                fields[nf].type = ty;
                nf++;
                if (eat(p, TK_COMMA)) {
                    if (check(p, TK_RBRACE)) break;
                    continue;
                }
                break;
            }
        }
        if (!expect(p, TK_RBRACE, "'}' closing struct definition")) return NULL;
        it->as.strct.fields = fields;
        it->as.strct.nfields = nf;
        return it;
    }
    case TK_KW_CONST: {
        adv(p);
        it->kind = IT_CONST;
        Token *name = cur(p);
        if (!expect(p, TK_IDENT, "constant name after 'const'")) return NULL;
        it->as.constant.name = intern_tok(p, name);
        if (eat(p, TK_COLON)) {
            it->as.constant.ann = parse_type(p);
            if (!it->as.constant.ann) return NULL;
            it->as.constant.has_ann = true;
        }
        if (!expect(p, TK_ASSIGN, "'=' in constant declaration")) return NULL;
        it->as.constant.init = parse_expr(p);
        if (p->failed) return NULL;
        expect_stmt_semi(p);
        if (p->failed) return NULL;
        return it;
    }
    default: {
        char db[96];
        fail(p, t->loc, t->text_len ? t->text_len : 1, "E1001",
             "expected 'fn', 'struct', or 'const' at module level, found %s",
             found_desc(p, db, sizeof db));
        return NULL;
    }
    }
}

/* ------------------------------------------------------------------ entry */

bool parse_module(Arena *a, Diags *d, InternTable *it, const TokenStream *ts, Module *out) {
    P p;
    p.a = a;
    p.d = d;
    p.it = it;
    p.t = ts->items;
    p.n = ts->count;
    p.pos = 0;
    p.depth = 0;
    p.failed = false;
    p.cond_mode = false;
    p.cur_fn = 0;
    p.prev_end = (SrcLoc){1, 1};
    out->items = NULL;
    out->n = 0;

    uint32_t cap = 0;
    while (!check(&p, TK_EOF)) {
        Item *item = parse_item(&p);
        if (!item) return false;
        if (out->n == cap) {
            uint32_t ncap = cap ? cap * 2 : 8;
            Item **ni = arena_alloc(a, ncap * sizeof(Item *), 16);
            if (out->n) memcpy(ni, out->items, out->n * sizeof(Item *));
            out->items = ni;
            cap = ncap;
        }
        out->items[out->n++] = item;
    }
    if (out->n == 0) {
        fail(&p, (SrcLoc){1, 1}, 1, "E1001",
             "expected at least one item ('fn main() -> void { ... }'), found end of file");
        return false;
    }
    return true;
}

const char *unop_name(UnOp op) {
    switch (op) {
    case U_NEG: return "-";
    case U_NOT: return "!";
    case U_BITNOT: return "~";
    case U_DEREF: return "*";
    }
    return "?";
}

const char *binop_name(BinOp op) {
    switch (op) {
    case B_ADD: return "+";
    case B_SUB: return "-";
    case B_MUL: return "*";
    case B_DIV: return "/";
    case B_MOD: return "%";
    case B_SHL: return "<<";
    case B_SHR: return ">>";
    case B_AND: return "&";
    case B_OR: return "|";
    case B_XOR: return "^";
    case B_EQ: return "==";
    case B_NE: return "!=";
    case B_LT: return "<";
    case B_LE: return "<=";
    case B_GT: return ">";
    case B_GE: return ">=";
    case B_LOGAND: return "&&";
    case B_LOGOR: return "||";
    }
    return "?";
}

const char *tokop_name(TokenKind tk) {
    switch (tk) {
    case TK_ASSIGN: return "=";
    case TK_PLUSEQ: return "+=";
    case TK_MINUSEQ: return "-=";
    case TK_STAREQ: return "*=";
    case TK_SLASHEQ: return "/=";
    case TK_PERCENTEQ: return "%=";
    case TK_SHLEQ: return "<<=";
    case TK_SHREQ: return ">>=";
    case TK_AMPEQ: return "&=";
    case TK_PIPEEQ: return "|=";
    case TK_CARETEQ: return "^=";
    default: return "=";
    }
}
