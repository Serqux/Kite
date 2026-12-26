/* token.c — token kind names for --emit-tokens (§6.4: TK_ prefix stripped).
 * The switch is exhaustive; -Wswitch-enum catches drift at build time. */
#include "token.h"

const char *token_kind_name(TokenKind k) {
    switch (k) {
    case TK_EOF: return "EOF";
    case TK_IDENT: return "IDENT";
    case TK_INT: return "INT";
    case TK_FLOAT: return "FLOAT";
    case TK_STR: return "STR";
    case TK_CHAR: return "CHAR";
    case TK_KW_LET: return "KW_LET";
    case TK_KW_CONST: return "KW_CONST";
    case TK_KW_FN: return "KW_FN";
    case TK_KW_STRUCT: return "KW_STRUCT";
    case TK_KW_IF: return "KW_IF";
    case TK_KW_ELSE: return "KW_ELSE";
    case TK_KW_WHILE: return "KW_WHILE";
    case TK_KW_FOR: return "KW_FOR";
    case TK_KW_BREAK: return "KW_BREAK";
    case TK_KW_CONTINUE: return "KW_CONTINUE";
    case TK_KW_RETURN: return "KW_RETURN";
    case TK_KW_OUT: return "KW_OUT";
    case TK_KW_OUTLN: return "KW_OUTLN";
    case TK_KW_TRUE: return "KW_TRUE";
    case TK_KW_FALSE: return "KW_FALSE";
    case TK_KW_AS: return "KW_AS";
    case TK_KW_MUT: return "KW_MUT";
    case TK_KW_VOID: return "KW_VOID";
    case TK_KW_I32: return "KW_I32";
    case TK_KW_I64: return "KW_I64";
    case TK_KW_U64: return "KW_U64";
    case TK_KW_F64: return "KW_F64";
    case TK_KW_BOOL: return "KW_BOOL";
    case TK_KW_CHAR: return "KW_CHAR";
    case TK_KW_STR: return "KW_STR";
    case TK_PLUS: return "PLUS";
    case TK_MINUS: return "MINUS";
    case TK_STAR: return "STAR";
    case TK_SLASH: return "SLASH";
    case TK_PERCENT: return "PERCENT";
    case TK_AMP: return "AMP";
    case TK_PIPE: return "PIPE";
    case TK_CARET: return "CARET";
    case TK_TILDE: return "TILDE";
    case TK_SHL: return "SHL";
    case TK_SHR: return "SHR";
    case TK_EQEQ: return "EQEQ";
    case TK_BANGEQ: return "BANGEQ";
    case TK_LT: return "LT";
    case TK_LE: return "LE";
    case TK_GT: return "GT";
    case TK_GE: return "GE";
    case TK_AND_AND: return "AND_AND";
    case TK_OR_OR: return "OR_OR";
    case TK_BANG: return "BANG";
    case TK_ASSIGN: return "ASSIGN";
    case TK_PLUSEQ: return "PLUSEQ";
    case TK_MINUSEQ: return "MINUSEQ";
    case TK_STAREQ: return "STAREQ";
    case TK_SLASHEQ: return "SLASHEQ";
    case TK_PERCENTEQ: return "PERCENTEQ";
    case TK_SHLEQ: return "SHLEQ";
    case TK_SHREQ: return "SHREQ";
    case TK_AMPEQ: return "AMPEQ";
    case TK_PIPEEQ: return "PIPEEQ";
    case TK_CARETEQ: return "CARETEQ";
    case TK_ARROW: return "ARROW";
    case TK_DOT: return "DOT";
    case TK_COMMA: return "COMMA";
    case TK_SEMI: return "SEMI";
    case TK_COLON: return "COLON";
    case TK_LPAREN: return "LPAREN";
    case TK_RPAREN: return "RPAREN";
    case TK_LBRACE: return "LBRACE";
    case TK_RBRACE: return "RBRACE";
    case TK_LBRACKET: return "LBRACKET";
    case TK_RBRACKET: return "RBRACKET";
    }
    return "?";
}
