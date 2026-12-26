/* lexer.c — the Kite v0.1 lexer (spec §2, error codes §5.8 E0001–E0014).
 *
 * Deterministic, single pass, maximal munch. Newlines are pure whitespace.
 * Columns count Unicode code points (§6.1). All diagnostics are E0xxx.
 */
#include "lexer.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "sbuf.h"

typedef struct {
    Arena *a;
    Diags *d;
    const char *src;
    size_t len, pos;
    uint32_t line, col;
    TokenStream *out;
    uint32_t tok_cap;
    SB scratch; /* per-token decoded-string scratch, reset before use */
} Lexer;

/* ---------------------------------------------------------------- helpers */

static uint8_t cur(Lexer *lx) { return (uint8_t)lx->src[lx->pos]; }

static uint8_t peek_at(Lexer *lx, size_t k) {
    size_t i = lx->pos + k;
    return i < lx->len ? (uint8_t)lx->src[i] : 0;
}

static bool at_end(Lexer *lx) { return lx->pos >= lx->len; }

/* Advance one byte, tracking line/col (UTF-8 continuation bytes do not
 * count as new columns; §6.1 col = code points). */
static void adv(Lexer *lx) {
    uint8_t c = cur(lx);
    lx->pos++;
    if (c == '\n') {
        lx->line++;
        lx->col = 1;
    } else if ((c & 0xC0) != 0x80) {
        lx->col++;
    }
}

static bool is_digit(uint8_t c) { return c >= '0' && c <= '9'; }
static bool is_hex(uint8_t c) {
    return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
static bool is_oct(uint8_t c) { return c >= '0' && c <= '7'; }
static bool is_bin(uint8_t c) { return c == '0' || c == '1'; }
static bool is_ident_start(uint8_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static bool is_ident_char(uint8_t c) { return is_ident_start(c) || is_digit(c); }

static Token *push_tok(Lexer *lx, TokenKind k, size_t start, uint32_t line, uint32_t col) {
    if (lx->out->count == lx->tok_cap) {
        uint32_t ncap = lx->tok_cap ? lx->tok_cap * 2 : 128;
        Token *ni = arena_alloc(lx->a, ncap * sizeof *ni, 16);
        if (lx->out->count)
            memcpy(ni, lx->out->items, lx->out->count * sizeof *ni);
        lx->out->items = ni;
        lx->tok_cap = ncap;
    }
    Token *t = &lx->out->items[lx->out->count++];
    memset(t, 0, sizeof *t);
    t->kind = k;
    t->loc = (SrcLoc){line, col};
    t->text = lx->src + start;
    t->text_len = (uint32_t)(lx->pos - start);
    return t;
}

static void diag_here(Lexer *lx, uint32_t line, uint32_t col, uint32_t span,
                      const char *code, const char *fmt, ...)
    __attribute__((format(printf, 6, 7)));

static void diag_here(Lexer *lx, uint32_t line, uint32_t col, uint32_t span,
                      const char *code, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[256];
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    diag_error(lx->d, (SrcLoc){line, col}, span, code, "%s", buf);
}

/* --------------------------------------------------------------- keywords */

typedef struct {
    const char *name;
    TokenKind kind;
} KwEntry;

/* §2.3 — 25 keywords. */
static const KwEntry KEYWORDS[] = {
    {"as", TK_KW_AS},       {"bool", TK_KW_BOOL}, {"break", TK_KW_BREAK},
    {"char", TK_KW_CHAR},   {"const", TK_KW_CONST}, {"continue", TK_KW_CONTINUE},
    {"else", TK_KW_ELSE},   {"false", TK_KW_FALSE}, {"fn", TK_KW_FN},
    {"for", TK_KW_FOR},     {"i32", TK_KW_I32},   {"i64", TK_KW_I64},
    {"if", TK_KW_IF},       {"let", TK_KW_LET},    {"mut", TK_KW_MUT},
    {"out", TK_KW_OUT},     {"outln", TK_KW_OUTLN}, {"return", TK_KW_RETURN},
    {"str", TK_KW_STR},     {"struct", TK_KW_STRUCT}, {"true", TK_KW_TRUE},
    {"u64", TK_KW_U64},     {"void", TK_KW_VOID}, {"while", TK_KW_WHILE},
    {"f64", TK_KW_F64},
};

/* §2.9 — reserved identifiers (E0013). */
static const char *const RESERVED[] = {
    "async", "await", "case", "catch", "class", "default", "defer", "do",
    "enum", "extern", "f128", "f32", "gen", "i8", "i16", "impl", "inline",
    "interface", "loop", "match", "mod", "new", "nil", "none", "null",
    "operator", "pub", "self", "static", "super", "switch", "this",
    "throw", "trait", "try", "type", "u8", "u16", "u32", "unsafe", "use",
    "usize", "where", "yield",
};

#define KEYWORDS_N (sizeof KEYWORDS / sizeof KEYWORDS[0])
#define RESERVED_N (sizeof RESERVED / sizeof RESERVED[0])

static TokenKind keyword_for(const char *s) {
    for (uint32_t i = 0; i < KEYWORDS_N; i++)
        if (strcmp(KEYWORDS[i].name, s) == 0) return KEYWORDS[i].kind;
    return 0;
}

static bool is_reserved(const char *s) {
    for (uint32_t i = 0; i < RESERVED_N; i++)
        if (strcmp(RESERVED[i], s) == 0) return true;
    return false;
}

/* ---------------------------------------------------------------- escapes */

/* Decode one escape sequence starting at the byte after '\'. Writes 1..4
 * bytes to out; returns false and emits E0006 on error. \u is rejected in
 * char literals per §2.4.4. */
static bool decode_escape(Lexer *lx, size_t *i, bool allow_u, uint8_t *out, uint32_t *outn) {
    uint8_t c = (uint8_t)lx->src[*i];
    *outn = 0;
    switch (c) {
    case 'n': out[(*outn)++] = '\n'; (*i)++; return true;
    case 't': out[(*outn)++] = '\t'; (*i)++; return true;
    case 'r': out[(*outn)++] = '\r'; (*i)++; return true;
    case '0': out[(*outn)++] = '\0'; (*i)++; return true;
    case '\\': out[(*outn)++] = '\\'; (*i)++; return true;
    case '\'': out[(*outn)++] = '\''; (*i)++; return true;
    case '"': out[(*outn)++] = '"'; (*i)++; return true;
    case 'x': {
        (*i)++;
        uint8_t h1 = (uint8_t)lx->src[*i], h2 = (uint8_t)lx->src[*i + 1];
        if (!is_hex(h1) || !is_hex(h2)) {
            diag_here(lx, lx->line, lx->col, 1, "E0006",
                      "invalid escape: '\\x' requires two hex digits");
            return false;
        }
        uint8_t v = (uint8_t)((h1 <= '9' ? h1 - '0' : (h1 | 32) - 'a' + 10) * 16 +
                              (h2 <= '9' ? h2 - '0' : (h2 | 32) - 'a' + 10));
        out[(*outn)++] = v;
        *i += 2;
        return true;
    }
    case 'u': {
        if (!allow_u) {
            diag_here(lx, lx->line, lx->col, 1, "E0006",
                      "invalid escape '\\u' in char literal ('\\u{...}' is valid in string literals only)");
            return false;
        }
        (*i)++;
        if ((uint8_t)lx->src[*i] != '{') {
            diag_here(lx, lx->line, lx->col, 1, "E0006",
                      "invalid escape: '\\u' requires '{...}'");
            return false;
        }
        (*i)++;
        uint32_t v = 0;
        uint32_t ndig = 0;
        while (is_hex((uint8_t)lx->src[*i]) && ndig < 6) {
            uint8_t h = (uint8_t)lx->src[*i];
            v = v * 16 + (uint32_t)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
            ndig++;
            (*i)++;
        }
        if (ndig == 0 || (uint8_t)lx->src[*i] != '}' || v > 0x10FFFF ||
            (v >= 0xD800 && v <= 0xDFFF)) {
            diag_here(lx, lx->line, lx->col, 1, "E0006",
                      "invalid escape: '\\u{...}' must contain 1-6 hex digits, a non-surrogate scalar <= U+10FFFF");
            return false;
        }
        (*i)++; /* '}' */
        if (v < 0x80) {
            out[(*outn)++] = (uint8_t)v;
        } else if (v < 0x800) {
            out[(*outn)++] = (uint8_t)(0xC0 | (v >> 6));
            out[(*outn)++] = (uint8_t)(0x80 | (v & 0x3F));
        } else if (v < 0x10000) {
            out[(*outn)++] = (uint8_t)(0xE0 | (v >> 12));
            out[(*outn)++] = (uint8_t)(0x80 | ((v >> 6) & 0x3F));
            out[(*outn)++] = (uint8_t)(0x80 | (v & 0x3F));
        } else {
            out[(*outn)++] = (uint8_t)(0xF0 | (v >> 18));
            out[(*outn)++] = (uint8_t)(0x80 | ((v >> 12) & 0x3F));
            out[(*outn)++] = (uint8_t)(0x80 | ((v >> 6) & 0x3F));
            out[(*outn)++] = (uint8_t)(0x80 | (v & 0x3F));
        }
        return true;
    }
    default:
        diag_here(lx, lx->line, lx->col, 1, "E0006", "invalid escape '\\%c'", c ? (char)c : '?');
        return false;
    }
}

/* --------------------------------------------------------------- strings */

static void lex_string(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t sline = lx->line, scol = lx->col;
    adv(lx); /* opening quote */
    lx->scratch.len = 0;
    for (;;) {
        if (at_end(lx) || cur(lx) == '\n') {
            diag_here(lx, sline, scol, 1, "E0007", "unterminated string literal");
            return;
        }
        if (cur(lx) == '"') {
            adv(lx);
            if (lx->scratch.len > KITE_MAX_STRLEN) {
                diag_here(lx, sline, scol, 1, "E0003",
                          "string literal exceeds %u bytes", KITE_MAX_STRLEN);
                return;
            }
            Token *t = push_tok(lx, TK_STR, start, sline, scol);
            t->str_val = arena_strndup(lx->a, lx->scratch.p ? lx->scratch.p : "",
                                       lx->scratch.len);
            t->str_len = (uint32_t)lx->scratch.len;
            return;
        }
        if (cur(lx) == '\0') {
            diag_here(lx, lx->line, lx->col, 1, "E0011", "NUL byte in source");
            return;
        }
        if (cur(lx) == '\\') {
            adv(lx);
            uint8_t out[4];
            uint32_t outn = 0;
            size_t i = lx->pos;
            if (!decode_escape(lx, &i, true, out, &outn)) return;
            for (uint32_t k = 0; k < outn; k++) sb_putc(&lx->scratch, (char)out[k]);
            while (lx->pos < i) adv(lx);
            continue;
        }
        sb_putc(&lx->scratch, (char)cur(lx));
        adv(lx);
    }
}

static void lex_char(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t sline = lx->line, scol = lx->col;
    adv(lx); /* opening quote */
    if (at_end(lx) || cur(lx) == '\n' || cur(lx) == '\0') {
        if (!at_end(lx) && cur(lx) == '\0')
            diag_here(lx, lx->line, lx->col, 1, "E0011", "NUL byte in source");
        else
            diag_here(lx, sline, scol, 1, "E0009", "unterminated character literal");
        return;
    }
    uint8_t v = 0;
    if (cur(lx) == '\'') {
        diag_here(lx, sline, scol, 2, "E0010", "empty character literal");
        adv(lx); /* closing quote */
        return;
    }
    if (cur(lx) == '\\') {
        adv(lx);
        uint8_t out[4];
        uint32_t outn = 0;
        size_t i = lx->pos;
        if (!decode_escape(lx, &i, false, out, &outn)) return; /* E0006 (incl. \u) */
        if (outn != 1) { /* can only happen via \u — already rejected */
            diag_here(lx, sline, scol, 3, "E0006", "invalid character literal");
            return;
        }
        v = out[0];
        while (lx->pos < i) adv(lx);
    } else if ((cur(lx) & 0x80) != 0) {
        diag_here(lx, sline, scol, 1, "E0006",
                  "invalid character literal: multi-byte UTF-8 is not one byte");
        return;
    } else {
        v = cur(lx);
        adv(lx);
    }
    if (at_end(lx) || cur(lx) != '\'') {
        diag_here(lx, sline, scol, 3, "E0006",
                  "invalid character literal: must contain exactly one byte");
        return;
    }
    adv(lx); /* closing quote */
    Token *t = push_tok(lx, TK_CHAR, start, sline, scol);
    t->char_val = v;
}

/* ---------------------------------------------------------------- numbers */

/* Match word `w` at lx->pos + off; returns word length iff the word ends at
 * a non-identifier character. */
static uint32_t match_word(Lexer *lx, uint32_t off, const char *w) {
    size_t wl = strlen(w);
    if (lx->pos + off + wl > lx->len) return 0;
    if (memcmp(lx->src + lx->pos + off, w, wl) != 0) return 0;
    size_t after = lx->pos + off + wl;
    if (after < lx->len && is_ident_char((uint8_t)lx->src[after])) return 0;
    return (uint32_t)wl;
}

/* Consume a run of valid digits with underscore rules (§2.4.1). Returns
 * false on E0005. `clean` collects digits without underscores. */
static bool scan_digits(Lexer *lx, bool (*valid)(uint8_t), char *clean, uint32_t *nd) {
    if (at_end(lx) || !valid(cur(lx))) {
        diag_here(lx, lx->line, lx->col, 1, "E0005",
                  "malformed numeric literal (digit required)");
        return false;
    }
    while (!at_end(lx)) {
        uint8_t c = cur(lx);
        if (valid(c)) {
            if (*nd >= 100) {
                diag_here(lx, lx->line, lx->col, 1, "E0005", "numeric literal too long");
                return false;
            }
            clean[(*nd)++] = (char)c;
            adv(lx);
        } else if (c == '_') {
            adv(lx);
            if (at_end(lx) || !valid(cur(lx))) {
                diag_here(lx, lx->line, lx->col, 1, "E0005",
                          "malformed numeric literal: '_' must sit between digits");
                return false;
            }
        } else {
            break;
        }
    }
    return true;
}

static uint64_t parse_uint(Lexer *lx, const char *clean, uint32_t nd, int base,
                           bool *ok) {
    (void)lx;
    char buf[104];
    if (nd >= sizeof buf) { *ok = false; return 0; }
    memcpy(buf, clean, nd);
    buf[nd] = '\0';
    errno = 0;
    char *endp = NULL;
    unsigned long long v = strtoull(buf, &endp, base);
    if (errno == ERANGE || (endp && *endp != '\0')) {
        *ok = false;
        return 0;
    }
    *ok = true;
    return (uint64_t)v;
}

static void lex_number(Lexer *lx) {
    size_t start = lx->pos;
    uint32_t sline = lx->line, scol = lx->col;
    char clean[104];
    uint32_t nd = 0;
    bool is_float = false;

    if (cur(lx) == '0' && (peek_at(lx, 1) == 'x' || peek_at(lx, 1) == 'X' ||
                           peek_at(lx, 1) == 'b' || peek_at(lx, 1) == 'B' ||
                           peek_at(lx, 1) == 'o' || peek_at(lx, 1) == 'O')) {
        uint8_t p = peek_at(lx, 1);
        int base = (p == 'x' || p == 'X') ? 16 : (p == 'b' || p == 'B') ? 2 : 8;
        adv(lx);
        adv(lx);
        bool (*valid)(uint8_t) = base == 16 ? is_hex : base == 2 ? is_bin : is_oct;
        if (!scan_digits(lx, valid, clean, &nd)) return;
        IntSuffix suf = ISUF_NONE;
        if (!at_end(lx) && is_ident_start(cur(lx))) {
            if (match_word(lx, 0, "i32")) {
                suf = ISUF_I32;
            } else if (match_word(lx, 0, "i64")) {
                suf = ISUF_I64;
            } else if (match_word(lx, 0, "u64")) {
                suf = ISUF_U64;
            } else {
                adv(lx);
                diag_here(lx, sline, scol, (uint32_t)(lx->pos - start) + 3, "E0005",
                          "malformed numeric literal (radix literals take i32/i64/u64 suffixes only)");
                return;
            }
            adv(lx);
            adv(lx);
            adv(lx);
        }
        bool ok = false;
        uint64_t v = parse_uint(lx, clean, nd, base, &ok);
        if (!ok) {
            diag_here(lx, sline, scol, (uint32_t)(lx->pos - start), "E0004",
                      "integer literal out of range for 'u64'");
            return;
        }
        Token *t = push_tok(lx, TK_INT, start, sline, scol);
        t->int_val = v;
        t->suffix = suf;
        return;
    }

    /* decimal */
    if (!scan_digits(lx, is_digit, clean, &nd)) return;
    if (!at_end(lx) && cur(lx) == '.' && is_digit(peek_at(lx, 1))) {
        is_float = true;
        adv(lx);
        if (nd + 1 >= sizeof clean) { diag_here(lx, sline, scol, 1, "E0005", "numeric literal too long"); return; }
        clean[nd++] = '.';
        if (!scan_digits(lx, is_digit, clean, &nd)) return;
    } else if (!at_end(lx) && cur(lx) == '.' && !is_ident_start(peek_at(lx, 1)) &&
               peek_at(lx, 1) != '.') {
        /* "1." with no digits after the dot (and not the ".." of something) */
        adv(lx);
        diag_here(lx, sline, scol, (uint32_t)(lx->pos - start), "E0012",
                  "malformed float literal: digits required after '.'");
        return;
    }
    if (!at_end(lx) && (cur(lx) == 'e' || cur(lx) == 'E')) {
        uint32_t k = 1;
        if (peek_at(lx, 1) == '+' || peek_at(lx, 1) == '-') k = 2;
        if (!is_digit(peek_at(lx, k))) {
            adv(lx);
            diag_here(lx, sline, scol, (uint32_t)(lx->pos - start), "E0012",
                      "malformed float literal: exponent requires digits");
            return;
        }
        is_float = true;
        if (nd + 2 >= sizeof clean) { diag_here(lx, sline, scol, 1, "E0005", "numeric literal too long"); return; }
        clean[nd++] = 'e';
        adv(lx);
        if (cur(lx) == '+' || cur(lx) == '-') {
            clean[nd++] = (cur(lx) == '-') ? '-' : '+';
            adv(lx);
        }
        if (!scan_digits(lx, is_digit, clean, &nd)) return;
    }
    IntSuffix suf = ISUF_NONE;
    if (!at_end(lx) && is_ident_start(cur(lx))) {
        if (match_word(lx, 0, "f64")) {
            /* f64 suffix: keeps a float a float, or promotes an int-shaped
             * literal to float ("2f64", §2.4.2). */
            is_float = true;
            adv(lx);
            adv(lx);
            adv(lx);
        } else if (!is_float && match_word(lx, 0, "i32")) {
            suf = ISUF_I32;
            adv(lx); adv(lx); adv(lx);
        } else if (!is_float && match_word(lx, 0, "i64")) {
            suf = ISUF_I64;
            adv(lx); adv(lx); adv(lx);
        } else if (!is_float && match_word(lx, 0, "u64")) {
            suf = ISUF_U64;
            adv(lx); adv(lx); adv(lx);
        } else {
            const char *code = (is_float || cur(lx) == 'f') ? "E0012" : "E0005";
            adv(lx);
            diag_here(lx, sline, scol, (uint32_t)(lx->pos - start), code,
                      "malformed numeric literal (invalid suffix)");
            return;
        }
    }

    if (is_float) {
        char fbuf[128];
        uint32_t fn = 0;
        for (uint32_t i = 0; i < nd && fn + 1 < sizeof fbuf; i++) fbuf[fn++] = clean[i];
        fbuf[fn] = '\0';
        errno = 0;
        double v = strtod(fbuf, NULL);
        if (isinf(v)) {
            diag_here(lx, sline, scol, (uint32_t)(lx->pos - start), "E0014",
                      "float literal out of range");
            return;
        }
        Token *t = push_tok(lx, TK_FLOAT, start, sline, scol);
        t->float_val = v;
        return;
    }
    bool ok = false;
    uint64_t v = parse_uint(lx, clean, nd, 10, &ok);
    if (!ok) {
        diag_here(lx, sline, scol, (uint32_t)(lx->pos - start), "E0004",
                  "integer literal out of range for 'u64'");
        return;
    }
    Token *t = push_tok(lx, TK_INT, start, sline, scol);
    t->int_val = v;
    t->suffix = suf;
}

/* -------------------------------------------------------------- operators */

typedef struct {
    const char *sp;
    uint32_t n;
    TokenKind kind;
} OpEntry;

/* Longest first (maximal munch, §2.6). */
static const OpEntry OPS[] = {
    {">>=", 3, TK_SHREQ}, {"<<=", 3, TK_SHLEQ},
    {"+=", 2, TK_PLUSEQ}, {"-=", 2, TK_MINUSEQ}, {"*=", 2, TK_STAREQ},
    {"/=", 2, TK_SLASHEQ}, {"%=", 2, TK_PERCENTEQ}, {"&=", 2, TK_AMPEQ},
    {"|=", 2, TK_PIPEEQ}, {"^=", 2, TK_CARETEQ},
    {"==", 2, TK_EQEQ}, {"!=", 2, TK_BANGEQ}, {"<=", 2, TK_LE}, {">=", 2, TK_GE},
    {"&&", 2, TK_AND_AND}, {"||", 2, TK_OR_OR}, {"<<", 2, TK_SHL}, {">>", 2, TK_SHR},
    {"->", 2, TK_ARROW},
    {"+", 1, TK_PLUS}, {"-", 1, TK_MINUS}, {"*", 1, TK_STAR}, {"/", 1, TK_SLASH},
    {"%", 1, TK_PERCENT}, {"&", 1, TK_AMP}, {"|", 1, TK_PIPE}, {"^", 1, TK_CARET},
    {"~", 1, TK_TILDE}, {"<", 1, TK_LT}, {">", 1, TK_GT}, {"=", 1, TK_ASSIGN},
    {"!", 1, TK_BANG},
    {".", 1, TK_DOT}, {",", 1, TK_COMMA}, {";", 1, TK_SEMI}, {":", 1, TK_COLON},
    {"(", 1, TK_LPAREN}, {")", 1, TK_RPAREN}, {"{", 1, TK_LBRACE}, {"}", 1, TK_RBRACE},
    {"[", 1, TK_LBRACKET}, {"]", 1, TK_RBRACKET},
};
#define OPS_N (sizeof OPS / sizeof OPS[0])

/* ------------------------------------------------------------------- main */

static uint32_t utf8_cp(const char *p, size_t len, uint32_t *bytelen) {
    uint8_t c = (uint8_t)p[0];
    if (c < 0x80) { *bytelen = 1; return c; }
    if ((c & 0xE0) == 0xC0 && len >= 2) { *bytelen = 2; return ((c & 0x1F) << 6) | ((uint8_t)p[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && len >= 3) { *bytelen = 3; return ((c & 0x0F) << 12) | (((uint8_t)p[1] & 0x3F) << 6) | ((uint8_t)p[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && len >= 4) { *bytelen = 4; return ((c & 0x07) << 18) | (((uint8_t)p[1] & 0x3F) << 12) | (((uint8_t)p[2] & 0x3F) << 6) | ((uint8_t)p[3] & 0x3F); }
    *bytelen = 1;
    return c;
}

bool lex_source(Arena *a, Diags *d, const char *src, size_t len, TokenStream *out) {
    Lexer lx;
    lx.a = a;
    lx.d = d;
    lx.src = src;
    lx.len = len;
    lx.pos = 0;
    lx.line = 1;
    lx.col = 1;
    lx.out = out;
    lx.tok_cap = 0;
    sb_init(&lx.scratch, a);
    out->items = NULL;
    out->count = 0;

    /* UTF-8 BOM (§2.1) */
    if (len >= 3 && (uint8_t)src[0] == 0xEF && (uint8_t)src[1] == 0xBB &&
        (uint8_t)src[2] == 0xBF) {
        lx.pos = 3;
        lx.col = 4;
    }

    while (!at_end(&lx)) {
        uint8_t c = cur(&lx);
        size_t iter_pos = lx.pos;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            adv(&lx);
            continue;
        }
        if (c == '/' && peek_at(&lx, 1) == '/') {
            while (!at_end(&lx) && cur(&lx) != '\n') adv(&lx);
            continue;
        }
        if (c == '/' && peek_at(&lx, 1) == '*') {
            uint32_t oline = lx.line, ocol = lx.col;
            adv(&lx);
            adv(&lx);
            bool closed = false;
            while (!at_end(&lx)) {
                if (cur(&lx) == '*' && peek_at(&lx, 1) == '/') {
                    adv(&lx);
                    adv(&lx);
                    closed = true;
                    break;
                }
                adv(&lx);
            }
            if (!closed)
                diag_here(&lx, oline, ocol, 2, "E0008", "unterminated block comment");
            continue;
        }
        if (c == '"') { lex_string(&lx); continue; }
        if (c == '\'') { lex_char(&lx); continue; }
        if (is_digit(c)) { lex_number(&lx); continue; }
        if (is_ident_start(c)) {
            size_t start = lx.pos;
            uint32_t sline = lx.line, scol = lx.col;
            while (!at_end(&lx) && is_ident_char(cur(&lx))) adv(&lx);
            uint32_t n = (uint32_t)(lx.pos - start);
            char buf[KITE_MAX_IDENT + 2];
            if (n > KITE_MAX_IDENT) {
                diag_here(&lx, sline, scol, n > 60 ? 60 : n, "E0002",
                          "identifier exceeds %u bytes", KITE_MAX_IDENT);
                /* still emit the token so parsing can recover */
            }
            if (n < sizeof buf) {
                memcpy(buf, lx.src + start, n);
                buf[n] = '\0';
                TokenKind kw = keyword_for(buf);
                if (kw) {
                    push_tok(&lx, kw, start, sline, scol);
                    continue;
                }
                if (is_reserved(buf)) {
                    diag_here(&lx, sline, scol, n, "E0013",
                              "'%s' is reserved for future use", buf);
                }
                push_tok(&lx, TK_IDENT, start, sline, scol);
            } else {
                push_tok(&lx, TK_IDENT, start, sline, scol);
            }
            continue;
        }
        if (c == '.') {
            /* ".5" is invalid (§2.4.2) */
            if (is_digit(peek_at(&lx, 1))) {
                diag_here(&lx, lx.line, lx.col, 2, "E0012",
                          "malformed float literal: digits required before '.'");
                adv(&lx);
                adv(&lx);
                continue;
            }
        }
        if (c == '\0') {
            diag_here(&lx, lx.line, lx.col, 1, "E0011", "NUL byte in source");
            adv(&lx);
            continue;
        }
        bool matched = false;
        for (uint32_t i = 0; i < OPS_N; i++) {
            if (lx.len - lx.pos >= OPS[i].n &&
                memcmp(lx.src + lx.pos, OPS[i].sp, OPS[i].n) == 0) {
                size_t start = lx.pos;
                uint32_t sline = lx.line, scol = lx.col;
                for (uint32_t k = 0; k < OPS[i].n; k++) adv(&lx);
                push_tok(&lx, OPS[i].kind, start, sline, scol);
                matched = true;
                break;
            }
        }
        if (matched) {
            if (lx.pos == iter_pos) adv(&lx); /* progress guarantee */
            continue;
        }
        /* invalid character (E0001) with U+XXXX */
        {
            uint32_t blen = 0;
            uint32_t cp = utf8_cp(lx.src + lx.pos, lx.len - lx.pos, &blen);
            char ch[5];
            uint32_t cl = blen > 4 ? 4 : blen;
            for (uint32_t k = 0; k < cl; k++) ch[k] = lx.src[lx.pos + k];
            ch[cl] = '\0';
            diag_here(&lx, lx.line, lx.col, 1, "E0001",
                      "invalid character '%s' (U+%04X)", ch, cp);
            for (uint32_t k = 0; k < blen; k++) adv(&lx);
        }
    }

    push_tok(&lx, TK_EOF, lx.pos, lx.line, lx.col);
    return diags_ok(d);
}
