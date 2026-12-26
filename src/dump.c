/* dump.c — machine-checked output formats (§6.4).
 *
 * Token lines:  "line:col KIND text" (EOF has no text field).
 * AST/TAST:     s-expressions, 2-space indent per depth, one line per simple
 *               statement; closers glue to the last content line. `trail` is
 *               the exact string printed after a node's complete rendering —
 *               block-like nodes delegate their final ")" into their last
 *               child so it lands on the last content line (§7.3 fixture).
 * Trails are extended by join_close(): an arena-backed ")" + trail join
 * that replaced the old fixed 600-byte stack buffers + snprintf(")%s")
 * pairs — fortified toolchains (Fedora, -Wformat-truncation) can prove
 * those truncate for deep nesting, and truncation would silently corrupt
 * the dump. The arena owns every trail for the lifetime of the dump. */
#include "dump.h"

#include <inttypes.h>
#include <string.h>

#include "sbuf.h"

typedef struct {
    SB *b;
    TypeTable *tt;
    InternTable *it;
    bool typed;
} D;

static void ind(D *d, uint32_t depth) {
    for (uint32_t i = 0; i < depth; i++) sb_puts(d->b, "  ");
}

/* join_close — prepend one closer paren to the parent's trail, arena-backed.
 * Every nesting site (block, if, else, while, for, fn body) builds its
 * child's trail here; sizing is exact (never truncates, no fixed cap) and
 * the dump's arena owns the result. */
static const char *join_close(D *d, const char *trail) {
    size_t n = strlen(trail);
    char *t = arena_alloc(d->tt->a, n + 2, 1);
    t[0] = ')';
    memcpy(t + 1, trail, n + 1); /* n + 1 copies the NUL too */
    return t;
}

/* Kite-escaped string content for (str "...") */
static void esc_str(D *d, const char *p, uint32_t n) {
    sb_putc(d->b, '"');
    for (uint32_t i = 0; i < n; i++) {
        uint8_t c = (uint8_t)p[i];
        switch (c) {
        case '\n': sb_puts(d->b, "\\n"); break;
        case '\t': sb_puts(d->b, "\\t"); break;
        case '\r': sb_puts(d->b, "\\r"); break;
        case '\0': sb_puts(d->b, "\\0"); break;
        case '\\': sb_puts(d->b, "\\\\"); break;
        case '"': sb_puts(d->b, "\\\""); break;
        default:
            if (c < 0x20 || c == 0x7F) sb_printf(d->b, "\\x%02X", c);
            else sb_putc(d->b, (char)c);
        }
    }
    sb_putc(d->b, '"');
}

/* TypeRef source spelling for annotations and cast targets. */
static void tr_name(D *d, TypeRef *tr) {
    switch (tr->kind) {
    case TR_PRIM: {
        static const char *const P[] = {"?",     "void", "i32", "i64", "u64",
                                        "f64",   "bool", "char", "str"};
        sb_puts(d->b, P[tr->prim == TK_KW_VOID    ? 1
                        : tr->prim == TK_KW_I32   ? 2
                        : tr->prim == TK_KW_I64   ? 3
                        : tr->prim == TK_KW_U64   ? 4
                        : tr->prim == TK_KW_F64   ? 5
                        : tr->prim == TK_KW_BOOL  ? 6
                        : tr->prim == TK_KW_CHAR  ? 7
                        : tr->prim == TK_KW_STR   ? 8
                                                  : 0]);
        break;
    }
    case TR_IDENT:
        sb_puts(d->b, intern_ptr(d->it, tr->name));
        break;
    case TR_SLICE:
        sb_puts(d->b, "[]");
        tr_name(d, tr->inner);
        break;
    case TR_REF:
        sb_puts(d->b, tr->is_mut ? "&mut " : "&");
        tr_name(d, tr->inner);
        break;
    }
}

static void ty_atom(D *d, TypeId t) {
    sb_puts(d->b, " :");
    sb_puts(d->b, ty_name(d->tt, t));
}

static void d_expr(D *d, Expr *e) {
    switch (e->kind) {
    case EX_INT:
        sb_printf(d->b, "(int %" PRIu64, e->as.int_lit.v);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_FLOAT: {
        char buf[32];
        kite_f64_shortest(buf, sizeof buf, e->as.float_lit.v);
        sb_puts(d->b, "(float ");
        sb_puts(d->b, buf);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    }
    case EX_STR:
        sb_puts(d->b, "(str ");
        esc_str(d, e->as.str_lit.p, e->as.str_lit.len);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_CHAR:
        sb_printf(d->b, "(char %u", e->as.char_lit.v);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_BOOL:
        sb_puts(d->b, e->as.bool_lit.v ? "(bool #t" : "(bool #f");
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_IDENT:
        sb_printf(d->b, "(ident %s", intern_ptr(d->it, e->as.ident.name));
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_UNARY:
        sb_printf(d->b, "(unary %s ", unop_name(e->as.unary.op));
        d_expr(d, e->as.unary.e);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_BINARY:
        sb_printf(d->b, "(binary %s ", binop_name(e->as.binary.op));
        d_expr(d, e->as.binary.l);
        sb_putc(d->b, ' ');
        d_expr(d, e->as.binary.r);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_CAST:
        sb_puts(d->b, "(cast ");
        d_expr(d, e->as.cast.e);
        sb_putc(d->b, ' ');
        sb_putc(d->b, ':');
        tr_name(d, e->as.cast.to);
        sb_puts(d->b, ")");
        break;
    case EX_CALL:
        sb_printf(d->b, "(call %s", e->as.call.name ? intern_ptr(d->it, e->as.call.name) : "?");
        for (uint32_t i = 0; i < e->as.call.argc; i++) {
            sb_putc(d->b, ' ');
            d_expr(d, e->as.call.args[i]);
        }
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_INDEX:
        sb_puts(d->b, "(index ");
        d_expr(d, e->as.index.base);
        sb_putc(d->b, ' ');
        d_expr(d, e->as.index.index);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_FIELD:
        sb_puts(d->b, "(field ");
        d_expr(d, e->as.field.base);
        sb_printf(d->b, " %s", intern_ptr(d->it, e->as.field.field));
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_ARRAY:
        sb_puts(d->b, "(array");
        for (uint32_t i = 0; i < e->as.array_lit.n; i++) {
            sb_putc(d->b, ' ');
            d_expr(d, e->as.array_lit.items[i]);
        }
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_STRUCT:
        sb_printf(d->b, "(struct %s", intern_ptr(d->it, e->as.struct_lit.name));
        for (uint32_t i = 0; i < e->as.struct_lit.n; i++) {
            sb_printf(d->b, " (%s ", intern_ptr(d->it, e->as.struct_lit.f[i].name));
            d_expr(d, e->as.struct_lit.f[i].value);
            sb_putc(d->b, ')');
        }
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    case EX_REF:
        sb_printf(d->b, "(ref %s ", e->as.ref.is_mut ? "#t" : "#f");
        d_expr(d, e->as.ref.target);
        if (d->typed) ty_atom(d, e->type);
        sb_puts(d->b, ")");
        break;
    }
}

/* trail: exact string printed after the node's complete rendering. */
static void d_stmt(D *d, Stmt *s, uint32_t depth, const char *trail);
static void d_block(D *d, Block *b, uint32_t depth, const char *trail);

static void d_block(D *d, Block *b, uint32_t depth, const char *trail) {
    ind(d, depth);
    sb_puts(d->b, "(block");
    if (b->n == 0) {
        sb_puts(d->b, ")");
        sb_puts(d->b, trail);
        return;
    }
    sb_putc(d->b, '\n');
    for (uint32_t i = 0; i < b->n; i++) {
        if (i == b->n - 1) {
            d_stmt(d, b->items[i], depth + 1, join_close(d, trail));
        } else {
            d_stmt(d, b->items[i], depth + 1, "\n");
        }
    }
}

static void d_let_core(D *d, LetCore *lc, const char *head) {
    sb_puts(d->b, head);
    sb_putc(d->b, ' ');
    sb_puts(d->b, intern_ptr(d->it, lc->name));
    if (lc->has_ann) {
        sb_putc(d->b, ' ');
        sb_putc(d->b, ':');
        tr_name(d, lc->ann);
    }
    sb_putc(d->b, ' ');
    d_expr(d, lc->init);
    sb_puts(d->b, ")");
}

static void d_stmt(D *d, Stmt *s, uint32_t depth, const char *trail) {
    switch (s->kind) {
    case ST_LET:
        ind(d, depth);
        d_let_core(d, &s->as.let, "(let");
        sb_puts(d->b, trail);
        return;
    case ST_CONST:
        ind(d, depth);
        d_let_core(d, &s->as.let, "(const");
        sb_puts(d->b, trail);
        return;
    case ST_ASSIGN:
        ind(d, depth);
        sb_printf(d->b, "(assign %s ", tokop_name(s->as.assign.op));
        d_expr(d, s->as.assign.target);
        sb_putc(d->b, ' ');
        d_expr(d, s->as.assign.value);
        sb_puts(d->b, ")");
        sb_puts(d->b, trail);
        return;
    case ST_OUT:
        ind(d, depth);
        sb_puts(d->b, s->as.out.newline ? "(out #t" : "(out #f");
        if (s->as.out.has_value) {
            sb_putc(d->b, ' ');
            d_expr(d, s->as.out.value);
        }
        sb_puts(d->b, ")");
        sb_puts(d->b, trail);
        return;
    case ST_RETURN:
        ind(d, depth);
        sb_puts(d->b, "(return");
        if (s->as.ret.has_value) {
            sb_putc(d->b, ' ');
            d_expr(d, s->as.ret.value);
        }
        sb_puts(d->b, ")");
        sb_puts(d->b, trail);
        return;
    case ST_BREAK:
        ind(d, depth);
        sb_puts(d->b, "(break)");
        sb_puts(d->b, trail);
        return;
    case ST_CONTINUE:
        ind(d, depth);
        sb_puts(d->b, "(continue)");
        sb_puts(d->b, trail);
        return;
    case ST_CALL:
        ind(d, depth);
        d_expr(d, s->as.call);
        sb_puts(d->b, trail);
        return;
    case ST_BLOCK:
        d_block(d, &s->as.block, depth, trail);
        return;
    case ST_IF: {
        ind(d, depth);
        sb_puts(d->b, "(if ");
        d_expr(d, s->as.ifs.cond);
        sb_putc(d->b, '\n');
        if (!s->as.ifs.has_else) {
            d_stmt(d, s->as.ifs.then_blk, depth + 1, join_close(d, trail));
            return;
        }
        d_stmt(d, s->as.ifs.then_blk, depth + 1, "\n");
        ind(d, depth);
        sb_puts(d->b, "(else");
        sb_putc(d->b, '\n');
        /* (else's close, then if's own closer + trail */
        d_stmt(d, s->as.ifs.else_stmt, depth + 1, join_close(d, trail));
        return;
    }
    case ST_WHILE:
        ind(d, depth);
        sb_puts(d->b, "(while ");
        d_expr(d, s->as.whiles.cond);
        sb_putc(d->b, '\n');
        d_stmt(d, s->as.whiles.body, depth + 1, join_close(d, trail));
        return;
    case ST_FOR: {
        ind(d, depth);
        sb_puts(d->b, "(for");
        if (s->as.fors.has_init) {
            sb_putc(d->b, ' ');
            if (s->as.fors.init_is_let)
                d_let_core(d, &s->as.fors.let, "(let");
            else
                d_expr(d, s->as.fors.expr);
        }
        if (s->as.fors.has_cond) {
            sb_putc(d->b, ' ');
            d_expr(d, s->as.fors.cond);
        }
        if (s->as.fors.has_step) {
            sb_putc(d->b, ' ');
            if (s->as.fors.step_is_assign) {
                sb_printf(d->b, "(assign %s ", tokop_name(s->as.fors.step_assign.op));
                d_expr(d, s->as.fors.step_assign.target);
                sb_putc(d->b, ' ');
                d_expr(d, s->as.fors.step_assign.value);
                sb_puts(d->b, ")");
            } else {
                d_expr(d, s->as.fors.step_expr);
            }
        }
        sb_putc(d->b, '\n');
        d_stmt(d, s->as.fors.body, depth + 1, join_close(d, trail));
        return;
    }
    }
}

static void d_item(D *d, Item *it, uint32_t depth, const char *trail) {
    switch (it->kind) {
    case IT_FN:
        ind(d, depth);
        sb_printf(d->b, "(fn %s", intern_ptr(d->it, it->as.fn.name));
        for (uint32_t i = 0; i < it->as.fn.nparams; i++) {
            sb_printf(d->b, " (%s ", intern_ptr(d->it, it->as.fn.params[i].name));
            sb_putc(d->b, ':');
            tr_name(d, it->as.fn.params[i].type);
            sb_putc(d->b, ')');
        }
        sb_putc(d->b, ' ');
        sb_putc(d->b, ':');
        tr_name(d, it->as.fn.ret);
        sb_putc(d->b, '\n');
        d_stmt(d, it->as.fn.body, depth + 1, join_close(d, trail));
        return;
    case IT_STRUCT:
        ind(d, depth);
        sb_printf(d->b, "(struct %s", intern_ptr(d->it, it->as.strct.name));
        for (uint32_t i = 0; i < it->as.strct.nfields; i++) {
            sb_printf(d->b, " (%s :", intern_ptr(d->it, it->as.strct.fields[i].name));
            tr_name(d, it->as.strct.fields[i].type);
            sb_putc(d->b, ')');
        }
        sb_puts(d->b, ")");
        sb_puts(d->b, trail);
        return;
    case IT_CONST:
        ind(d, depth);
        sb_printf(d->b, "(const %s", intern_ptr(d->it, it->as.constant.name));
        if (it->as.constant.has_ann) {
            sb_putc(d->b, ' ');
            sb_putc(d->b, ':');
            tr_name(d, it->as.constant.ann);
        }
        sb_putc(d->b, ' ');
        d_expr(d, it->as.constant.init);
        sb_puts(d->b, ")");
        sb_puts(d->b, trail);
        return;
    }
}

void dump_module(const Module *m, TypeTable *tt, InternTable *it, bool typed, FILE *out) {
    Arena *a = tt->a;
    SB sb;
    sb_init(&sb, a);
    D d = {&sb, tt, it, typed};
    sb_puts(&sb, "(module\n");
    for (uint32_t i = 0; i < m->n; i++) {
        d_item(&d, m->items[i], 1, i == m->n - 1 ? ")\n" : "\n");
    }
    fputs(sb.p, out);
}

void dump_tokens(const TokenStream *ts, FILE *out) {
    for (uint32_t i = 0; i < ts->count; i++) {
        Token *t = &ts->items[i];
        if (t->kind == TK_EOF) {
            fprintf(out, "%u:%u EOF\n", t->loc.line, t->loc.col);
        } else if (t->kind == TK_STR) {
            /* decoded content, re-escaped, quoted (§6.4) */
            fprintf(out, "%u:%u %s ", t->loc.line, t->loc.col, token_kind_name(t->kind));
            for (uint32_t k = 0; k < t->str_len; k++) {
                uint8_t c = (uint8_t)t->str_val[k];
                switch (c) {
                case '\n': fputs("\\n", out); break;
                case '\t': fputs("\\t", out); break;
                case '\r': fputs("\\r", out); break;
                case '\0': fputs("\\0", out); break;
                case '\\': fputs("\\\\", out); break;
                case '"': fputs("\\\"", out); break;
                default:
                    if (c < 0x20 || c == 0x7F) fprintf(out, "\\x%02X", c);
                    else fputc(c, out);
                }
            }
            fputc('\n', out);
        } else {
            fprintf(out, "%u:%u %s %.*s\n", t->loc.line, t->loc.col,
                    token_kind_name(t->kind), (int)t->text_len, t->text);
        }
    }
}
