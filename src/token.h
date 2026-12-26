/* token.h — token kinds (spec §6.2, Appendix A) and the Token struct.
 *
 * The enum's order is load-bearing in exactly one place: the kind list
 * must stay in 1:1 correspondence with Appendix A's table, because
 * `--emit-tokens` prints `token_kind_name(kind)` (the TK_ prefix
 * stripped) and the §7.2 fixture compares those names byte-for-byte.
 * token.c's name switch is exhaustive and compiled with -Werror, so
 * adding a kind without naming it (or vice versa) breaks the build.
 */
#ifndef KITE_TOKEN_H
#define KITE_TOKEN_H

#include "common.h"

typedef enum {
    /* stream terminator — always present exactly once, at the very end */
    TK_EOF,

    /* literals (§2.4): identifiers + int/float/string/char tokens */
    TK_IDENT, TK_INT, TK_FLOAT, TK_STR, TK_CHAR,

    /* keywords — control subset (§2.3; Monarch category `keyword`) */
    TK_KW_LET, TK_KW_CONST, TK_KW_FN, TK_KW_STRUCT,
    TK_KW_IF, TK_KW_ELSE, TK_KW_WHILE, TK_KW_FOR,
    TK_KW_BREAK, TK_KW_CONTINUE, TK_KW_RETURN,
    TK_KW_OUT, TK_KW_OUTLN, TK_KW_TRUE, TK_KW_FALSE, TK_KW_AS, TK_KW_MUT,

    /* keywords — the 8 type names (§2.3; Monarch `keyword.type`) */
    TK_KW_VOID, TK_KW_I32, TK_KW_I64, TK_KW_U64, TK_KW_F64,
    TK_KW_BOOL, TK_KW_CHAR, TK_KW_STR,

    /* arithmetic operators (§2.6; lexer matches 3-char, then 2, then 1) */
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,

    /* bitwise + shift operators */
    TK_AMP, TK_PIPE, TK_CARET, TK_TILDE, TK_SHL, TK_SHR,

    /* comparisons (bind looser than bitwise — precedence levels §4.5) */
    TK_EQEQ, TK_BANGEQ, TK_LT, TK_LE, TK_GT, TK_GE,

    /* logical operators and negation */
    TK_AND_AND, TK_OR_OR, TK_BANG,

    /* assignment operators — statement-only, never expressions (D05) */
    TK_ASSIGN, TK_PLUSEQ, TK_MINUSEQ, TK_STAREQ, TK_SLASHEQ, TK_PERCENTEQ,
    TK_SHLEQ, TK_SHREQ, TK_AMPEQ, TK_PIPEEQ, TK_CARETEQ,

    /* delimiters and punctuation */
    TK_ARROW, TK_DOT, TK_COMMA, TK_SEMI, TK_COLON,
    TK_LPAREN, TK_RPAREN, TK_LBRACE, TK_RBRACE, TK_LBRACKET, TK_RBRACKET
} TokenKind;

/* Explicit integer-literal suffix (§2.4.1). Suffixless literals are
 * typed contextually at sema (§3.2 ladder: i32 -> i64 -> u64). */
typedef enum { ISUF_NONE, ISUF_I32, ISUF_I64, ISUF_U64 } IntSuffix;

typedef struct Token {
    TokenKind kind;
    SrcLoc loc;            /* 1-based line/col; col counts code points */
    const char *text;       /* slice into the (NUL-terminated) source */
    uint32_t text_len;
    IntSuffix suffix;       /* TK_INT only */
    uint64_t int_val;       /* TK_INT: magnitude; sign is unary minus */
    double float_val;       /* TK_FLOAT */
    const char *str_val;    /* TK_STR: decoded bytes, arena-owned */
    uint32_t str_len;       /* TK_STR byte length */
    uint32_t char_val;      /* TK_CHAR: byte value 0..255 */
} Token;

typedef struct {
    Token *items;  /* arena-owned array, always ending with the EOF token */
    uint32_t count;
} TokenStream;

/* "KW_FN", "INT", "SHLEQ", ... (TK_ stripped) — the --emit-tokens names. */
const char *token_kind_name(TokenKind k);

#endif
