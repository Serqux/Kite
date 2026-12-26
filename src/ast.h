/* ast.h — AST node shapes (spec §6.2: single tagged struct per class, kind
 * enum + union, arena-owned; the checker fills Expr.type in place — the only
 * mutation after parsing). */
#ifndef KITE_AST_H
#define KITE_AST_H

#include <stdbool.h>
#include <stdint.h>

#include "common.h"
#include "intern.h"
#include "token.h"
#include "types.h"

typedef struct Expr Expr;
typedef struct Stmt Stmt;

/* ---- expressions ------------------------------------------------------ */

typedef enum {
    EX_INT, EX_FLOAT, EX_STR, EX_CHAR, EX_BOOL, EX_IDENT,
    EX_UNARY, EX_BINARY, EX_CAST, EX_CALL, EX_INDEX, EX_FIELD,
    EX_ARRAY, EX_STRUCT, EX_REF
} ExprKind;

typedef enum { U_NEG, U_NOT, U_BITNOT, U_DEREF } UnOp;

typedef enum {
    B_ADD, B_SUB, B_MUL, B_DIV, B_MOD, B_SHL, B_SHR,
    B_AND, B_OR, B_XOR, B_EQ, B_NE, B_LT, B_LE, B_GT, B_GE,
    B_LOGAND, B_LOGOR
} BinOp;

/* Unresolved type syntax (parser output); sema resolves to TypeId. */
typedef enum { TR_PRIM, TR_IDENT, TR_SLICE, TR_REF } TypeRefKind;
typedef struct TypeRef {
    TypeRefKind kind;
    TokenKind prim;      /* TR_PRIM */
    InternId name;       /* TR_IDENT (struct name) */
    struct TypeRef *inner; /* TR_SLICE / TR_REF */
    bool is_mut;         /* TR_REF */
    SrcLoc loc;
} TypeRef;

typedef struct { InternId name; Expr *value; } StructFieldInit;

struct Expr {
    ExprKind kind;
    SrcLoc loc;
    TypeId type; /* filled by sema; TY_NONE until then */
    union {
        struct { uint64_t v; IntSuffix suffix; } int_lit;
        struct { double v; } float_lit;
        struct { const char *p; uint32_t len; } str_lit;
        struct { uint32_t v; } char_lit;
        struct { bool v; } bool_lit;
        struct { InternId name; } ident;
        struct { UnOp op; Expr *e; } unary;
        struct { BinOp op; Expr *l, *r; } binary;
        struct { Expr *e; TypeRef *to; } cast;
        struct { InternId name; Expr **args; uint32_t argc; } call;
        struct { Expr *base, *index; } index;
        struct { Expr *base; InternId field; } field;
        struct { Expr **items; uint32_t n; } array_lit;
        struct { InternId name; StructFieldInit *f; uint32_t n; } struct_lit;
        struct { Expr *target; bool is_mut; } ref;
    } as;
};

/* ---- statements -------------------------------------------------------- */

typedef enum {
    ST_LET, ST_CONST, ST_ASSIGN, ST_OUT, ST_IF, ST_WHILE, ST_FOR,
    ST_RETURN, ST_BREAK, ST_CONTINUE, ST_BLOCK, ST_CALL
} StmtKind;

typedef struct { InternId name; TypeRef *ann; bool has_ann; Expr *init; } LetCore;
typedef struct { Expr *target; TokenKind op; Expr *value; } AssignCore;

typedef struct { Stmt **items; uint32_t n; } Block;

typedef struct {
    bool has_init;
    bool init_is_let;
    LetCore let;   /* init_is_let */
    Expr *expr;    /* !init_is_let */
    bool has_cond;
    Expr *cond;
    bool has_step;
    bool step_is_assign;
    AssignCore step_assign;
    Expr *step_expr;
    Stmt *body;
} ForStmt;

struct Stmt {
    StmtKind kind;
    SrcLoc loc;
    union {
        LetCore let;                 /* ST_LET / ST_CONST */
        AssignCore assign;
        struct { bool newline; bool has_value; Expr *value; } out;
        struct { Expr *cond; Stmt *then_blk; bool has_else; Stmt *else_stmt; } ifs;
        struct { Expr *cond; Stmt *body; } whiles;
        ForStmt fors;
        struct { bool has_value; Expr *value; } ret;
        Block block;
        Expr *call;                  /* ST_CALL */
    } as;
};

/* ---- items / module ---------------------------------------------------- */

typedef enum { IT_FN, IT_STRUCT, IT_CONST } ItemKind;

typedef struct { InternId name; TypeRef *type; } Param;
typedef struct { InternId name; TypeRef *type; } FieldDecl;

typedef struct {
    ItemKind kind;
    SrcLoc loc;
    union {
        struct { InternId name; Param *params; uint32_t nparams; TypeRef *ret; Stmt *body; } fn;
        struct { InternId name; FieldDecl *fields; uint32_t nfields; } strct;
        struct { InternId name; TypeRef *ann; bool has_ann; Expr *init; } constant;
    } as;
} Item;

typedef struct {
    Item **items;
    uint32_t n;
} Module;

const char *unop_name(UnOp op);
const char *binop_name(BinOp op);          /* Kite spelling: "+", "<<" ... */
const char *tokop_name(TokenKind tk);      /* same for assignment ops */

#endif
