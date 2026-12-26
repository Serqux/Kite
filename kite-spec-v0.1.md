# The Kite Programming Language — v0.1

**Specification, Syntax Standards & Compiler Frontend Contract**

| | |
|---|---|
| Version | 0.1 (baseline for Milestone 1) |
| Date | 2026-12-25 (drafted 2025-12-25) |
| Status | **LOCKED — v0.1 Milestone-1 baseline.** All five §OQ defaults confirmed (D02, D03, D04, D13, M3 `read_*`) and recorded in Appendix D. |
| Target | AOT compiler (`kitec`) written in C17, emitting LLVM IR via the LLVM C API |
| Arena | Syntaxo competitive-programming arena, Serqux Studios |
| Files in this package | `kite-spec-v0.1.md` (this document), `kite-grammar.ebnf` (§4 grammar, consolidated), `src/` + `runtime/` + `CMakeLists.txt` (the M1 reference compiler `kitec` + the `libkrt` runtime), `tests/` (§7 fixtures incl. `five.kite`), `tools/kite.monarch.json` (Appendix B), `scripts/verify_m1.py` |

---

## Table of Contents

- **0. Status & Conventions**
- **1. Design Philosophy & Constraints**
- **2. Lexical Structure**
- **3. Type System (v0.1)**
- **4. Grammar & Syntax (EBNF)**
- **5. Semantics, Memory & ABI Rules**
- **6. Diagnostic & Tooling Contract**
- **7. Milestone 1 Acceptance — `out 5`**
- **8. Milestone Roadmap**
- **Appendix A — Token Table** · **B — Monarch Definition** · **C — Consolidated EBNF** · **D — Decision Log**
- **OQ. Open Questions Checklist**

---

# 0. Status & Conventions

## 0.1 Scope and change control

This document freezes the v0.1 language: lexical rules, type system, grammar, semantics, ABI, diagnostics, and tooling contracts. Once accepted, changes require a version bump (`v0.1.1` for editorial fixes, `v0.2` for language changes). The compiler is built in milestones M1–M5 (§8); the **spec describes the whole v0.1 language**, and each milestone implements a defined subset. A construct that parses but is not yet implemented by the current compiler build is rejected with `error[E8001]` naming the target milestone — never with a confusing parse error.

## 0.2 Normative language

The key words **MUST**, **MUST NOT**, **SHOULD**, **SHOULD NOT**, and **MAY** are to be interpreted as described in RFC 2119. Sections marked *Informative* are commentary and carry no conformance weight. Examples are non-normative.

**EBNF notation** (used throughout §3.11 and §4): `production ::= ...`; `` `x` `` is a terminal (exact token text); juxtaposition is sequencing; `x | y` is choice; `x*` is zero or more; `x+` is one or more; `x?` is optional; `( ... )` groups. `EOF` denotes end of file.

**Decision markers.** Where the design had a genuine fork, the choice is marked **[DECISION Dnn]** with the chosen default and rationale inline; all decisions are indexed in Appendix D. Anything *not* marked and not written here as MUST/SHOULD is an editorial gap — treat it as an Open Question, do not invent behavior.

## 0.3 Terminology

| Term | Meaning |
|---|---|
| *token* | Output of the lexer; the parser consumes only tokens (Appendix A) |
| *item* | Module-level declaration: function, struct, or top-level `const` |
| *lvalue* | An expression that denotes a storage location (§4.5) |
| *fat value* | A two-word value carried by value: slices (`ptr`, `len`) and `str` |
| *diagnostic* | One compiler message; *error* is the only severity in v0.1 |
| *TAST* | Typed AST: the AST after semantic analysis, with `TypeId` fields filled |
| *arena* | Bump allocator that owns all compiler memory for one compilation |

## 0.4 Conformance

A program is a *valid Kite v0.1 program* iff it conforms to §2 (lexical), §4 (grammar), and §3+§5 (typing and semantics). A compiler is *conformant* iff for every valid program it produces the observable behavior defined in §5 and §7, and for every invalid program it emits at least one diagnostic from the registry in §5.8 with the format of §6.1. Conformance targets **LLVM 15+** (opaque pointers).

---

# 1. Design Philosophy & Constraints

## 1.1 Principles

**P1 — Predictability over cleverness.** AOT, single pass, no hidden control flow, no implicit allocation except where the spec says so. A Kite program's LLVM IR (§7.5) should be readable and roughly predictable by a user who knows C. Compile-time and runtime behavior are deterministic: same input, same compiler version, same target ⇒ byte-identical output binary.

**P2 — Zero undefined behavior in pure Kite.** Every operation a v0.1 program can write has defined behavior: arithmetic wraps (D13), division is checked (D12), indexing is checked (D12), shifts are masked (D14), casts are total (§3.4), all locals are initialized, there is no deallocation, no nullable types, and no threads. Runtime failures abort through a single defined path (`kite_rt_fail`, exit code 101) — they are never UB. (The *compiler itself* is also held to this standard; see §1.3.)

**P3 — Explicit memory.** Allocations appear in source (slice literals, `read_str`) and in IR (`kite_alloc`). v0.1 has **no `free`**: every allocation lives for the whole process (D11). For arena submissions that is the right trade (process lifetime ≈ seconds); for long-running services it is not, and that is out of scope. Rationale: it deletes the entire use-after-free/double-free/leak-tracking class of bugs, and simplifies reference safety (§5.3) to a rule you can check on one page.

**P4 — No exceptions, fail fast.** v0.1 has no exceptions, no `try`, no result types. Errors split cleanly: compile-time diagnostics (the program is wrong) and runtime aborts (input or state is wrong). `exit(code)` and `E####`/`R####` codes (§5.8) are the whole story.

**P5 — Compile time is a feature.** Budgets: `out 5` compiles in **< 50 ms**; a 10,000-line program in **< 1 s** on 2020s developer hardware. The grammar is LL(1) with two one-bit context flags (§4.7); lexer and parser are single-pass with no backtracking; no whole-program optimization passes are mandatory in v0.1.

**P6 — Editor-first.** The token categories (Appendix A) are a *contract*: the Monarch tokenizer (Appendix B) is derived 1:1 from §2 and both are checked against the same fixtures. Token kinds and highlighting categories MUST NOT drift between compiler versions without a spec bump.

**P7 — Small surface, few defaults to remember.** One entry form (`fn main() -> void`), one terminator (`;`), one mutation story (`let` mutable, `const` not), one conversion operator (`as`). Every implicit conversion is value-preserving in the Java sense (§3.3); everything else is a cast.

## 1.2 Non-goals for v0.1 (and what replaces them)

No generics, traits, macros, reflection, closures/function values, nullable types, threading, exceptions, GC, raw pointers, method syntax, imports/modules, or ternary. Each has a sketch in §OQ/§8 for v0.2+, but v0.1 code must be expressible without them. Slices + explicit borrows replace pointers; `exit`/runtime checks replace exceptions; top-level `const` replaces imports for constants.

## 1.3 C implementation constraints (binding on the compiler, not the language)

1. **C17**, compiled clean under `-std=c17 -Wall -Wextra -Werror -Wpedantic`; CI additionally builds with UBSan and ASan and MUST be clean. Toolchains: clang ≥ 15 or gcc ≥ 12.
2. **Arena-only allocation.** All AST nodes, tokens, interned strings, types, and diagnostics come from one `Arena` (§6.2). The arena is created once per compilation and destroyed at exit. `malloc`/`free` MUST NOT appear outside the arena implementation and the runtime shim.
3. **Ownership rules.** The arena owns everything; nothing is ever individually freed; `SrcLoc` and IDs pass by value; the AST is immutable after parsing except that the checker writes each node's `TypeId` field (documented as the only mutation). No ownership-transfer APIs exist.
4. **Zero UB assumptions in the compiler itself.** Use `unsigned`/fixed-width types for line/col/offset math; `uint8_t` for all byte access (never plain `char`, whose signedness is platform-defined); the source buffer is loaded whole into the arena, NUL-terminated, and never read past its recorded length; every `switch` over an enum is exhaustive or has an explicit `default` (build with `-Wswitch-enum`).
5. **Recursion is bounded.** Parser and lexer recursion depth is capped (256, `E6001`). Iteration elsewhere.
6. **Deterministic output.** No hash-table iteration order may ever reach the user: diagnostics are emitted in source order; interned string IDs are first-seen order; generated IR contains no timestamps or absolute build paths (`source_filename` is the input file name).
7. **One state object.** All compiler state lives in one `Compiler` struct passed explicitly — no globals; `kitec` is reentrant and unit-testable.

*Informative:* these rules exist so that the compiler can be reasoned about like the language it implements: deterministic, bounded, leak-free by design.

---

# 2. Lexical Structure

## 2.1 Source files

A Kite source file is UTF-8 (BOM permitted and skipped). A file MUST NOT contain a NUL byte (`U+0000`) other than as an escape in a literal (`E0011`). Both `\n` and `\r\n` line endings are accepted and are logically equivalent to `\n`; a lone `\r` outside a `\r\n` pair is invalid (`E0001`). A trailing newline at EOF is not required. Maximum source size: 8 MiB (`E6003`).

## 2.2 Identifiers

```ebnf
IDENT    ::= IDENT_START IDENT_CHAR*
IDENT_START ::= "a"…"z" | "A"…"Z" | "_"
IDENT_CHAR  ::= IDENT_START | "0"…"9"
```

Case-sensitive, ASCII-only, maximum **255 bytes** (`E0002`). No Unicode identifiers in v0.1 (keeps the lexer, Monarch, and name mangling trivial).

## 2.3 Keywords (v0.1)

```text
let  const  fn  struct  if  else  while  for  break  continue  return
out  outln  true  false  as  mut
void  i32  i64  u64  f64  bool  char  str
```

25 keywords total. The 8 type names are keywords, not identifiers (they cannot be shadowed). `mut` is only meaningful immediately after `&` (§3.11, §4.4).

## 2.4 Literals

### 2.4.1 Integer literals

```ebnf
INT   ::= ( DEC | HEX | BIN | OCT ) INT_SUFFIX?
DEC   ::= DIGIT ( DIGIT | "_" )*
HEX   ::= "0x" HEX_DIGIT ( HEX_DIGIT | "_" )*
BIN   ::= "0b" ( "0" | "1" | "_" )+
OCT   ::= "0o" ( "0"…"7" | "_" )+
INT_SUFFIX ::= "i32" | "i64" | "u64"
DIGIT     ::= "0"…"9"
```

Rules: underscores separate digits and may appear **only between** digits (`1_000` ok; `_100`, `100_`, `1__0` are `E0005`). A `0x`/`0b`/`0o` prefix binds to the longest run of valid digits; `0b2` is `E0005`, not `0b2`-then-`2`. Maximal munch applies (§2.7). The stored magnitude must fit in `u64` (`E0004`). Typing rules (contextual, with the `INT_MIN` rule) are in §3.2.

### 2.4.2 Float literals

```ebnf
FLOAT ::= DIGIT ( DIGIT | "_" )*
         ( "." DIGIT ( DIGIT | "_" )*
         | ("." DIGIT ( DIGIT | "_" )*)? ( "e" | "E" ) ( "+" | "-" )? DIGIT ( DIGIT | "_" )*
         )? FLOAT_SUFFIX?
FLOAT_SUFFIX ::= "f64"
```

A float literal has at least one of: a fractional part, an exponent, or the `f64` suffix. Therefore `1.5`, `1e10`, `1.5e-3`, `2f64`, `1_000.5f64` are floats; `1.` and `.5` are **invalid** (`E0012` — digits are required on both sides of `.`; this keeps lexing unambiguous and the Monarch regex simple). A bare `f` suffix is not accepted (`E0012`); the suffix is always spelled `f64` — **[DECISION D26]**. All floats are `f64`. Out-of-range magnitude (overflow to infinity) is `E0014`; underflow to `0` is permitted.

### 2.4.3 Boolean literals

`true` and `false` are keywords of type `bool`.

### 2.4.4 Character literals

A `char` literal is one byte value in single quotes: `'a'`, `'\n'`, `'\x41'`. It denotes an **8-bit unsigned value** (0–255); **[DECISION D16]** `char` is a byte, not a Unicode code point. The content is `CHAR_ESC` or any single non-`'`, non-`\`, non-NUL, non-newline character; multi-byte UTF-8 sequences inside `char` literals are invalid (`E0006` — they are not one byte). **`\u{...}` escapes are valid in string literals only**: a `\u{...}` escape inside a `char` literal is rejected with `E0006`; to build UTF-8 text, use a string literal — `"\u{1F600}"`.

### 2.4.5 String literals

A string literal is a UTF-8 byte sequence in double quotes; type is `str` (immutable view, §3.7). `"\u{...}"` escapes encode a Unicode scalar value as UTF-8 bytes; `\xNN` inserts a **raw byte** (which may produce output that is not valid UTF-8 — permitted; the *source file itself* must still be valid UTF-8). Maximum literal length 1 MiB after unescaping (`E0003`).

```ebnf
STRING     ::= '"' CHAR_UNIT* '"'
CHAR_UNIT  ::= CHAR_ESC | CHAR_PLAIN
CHAR_ESC   ::= "\\" ( "n" | "t" | "r" | "0" | "\\" | "'" | '"' | "x" HEX_DIGIT HEX_DIGIT | "u" "{" HEX_DIGIT+ "}" )
CHAR_PLAIN ::= any character except '"', '\', NUL, and raw newline
```

Escape rules shared by `char` and `string`: `\n \t \r \0 \\ \' \"`, `\xNN` (exactly two hex digits, value 0–255), `\u{1F600}` (1–6 hex digits, ≤ `U+10FFFF`, not a surrogate; encodes as UTF-8 — **string literals only**, `E0006` in `char`). Unknown escapes are `E0006`; unterminated literals are `E0007`/`E0009`. Adjacent string concatenation (`"a" "b"`) is **not** implicit in v0.1 — **[DECISION D28]** — there is no concatenation operator yet (§3.7).

### 2.4.6 Literal examples

```kite
let a = 42;               // i32 by default (§3.2)
let b = 42i64;            // i64
let c = 0xFFu64;          // hex, u64
let d = 0b1010_1010;      // binary, i32
let e = 0o777;            // octal, i32
let f = 1_000_000i64;     // i64
let g = 3.14;             // f64
let h = 1e10;             // f64 (exponent form)
let i = 2f64;             // f64
let j = 'A';              // char (65)
let k = '\x41';           // char (65)
let s = "hi\u{1F600}\n";  // str
let t = true;             // bool
```

Note: `0xFF_u64` is invalid (underscore may not precede a suffix); write `0xFFu64`. Suffixes attach directly to the digit run.

## 2.5 Comments

```text
// line comment        — to end of line, does not include the newline
/* block comment */    — may span lines, does NOT nest (D09)
```

Block comments do not nest: `/* /* */` is one comment ending at the first `*/`; a later `*/` is then a stray token. An unterminated block comment is `E0008`. Comments are whitespace; they cannot occur inside tokens. `/*` inside a line comment, and `//` inside a block comment, have no special meaning.

**[DECISION D09 — non-nesting block comments.]** Nesting (Rust-style) is friendlier for temporarily commenting out code, but non-nesting is one less state to get wrong in the lexer and matches C/Java habits. Default: **non-nesting** in v0.1; revisit with doc-comments (`///`) in v0.2.

## 2.6 Operators and delimiters

Tokens are listed with their spellings in Appendix A. Multi-character operators are lexed by **maximal munch**: `a >> = b` is `>>=`; `a > > = b` is `>` `>` `=`. Full set (19 assignment/compound forms included):

```text
+  -  *  /  %          arithmetic
&  |  ^  ~  <<  >>     bitwise
==  !=  <  <=  >  >=   comparison
&&  ||  !              logical
=  +=  -=  *=  /=  %=  <<=  >>=  &=  |=  ^=   assignment (statement-only)
->  as                 function arrow, cast
.  ,  ;  :  (  )  [  ]  {  }   delimiters
```

`&&` and `||` are single tokens; because of this, `& &x` (reference to a reference) cannot even be written without a space — and it would be a type error anyway (§3.10).

## 2.7 Whitespace and maximal munch

Space, tab, CR, LF are whitespace. Newlines have **no syntactic significance** (§2.8). Lexing is: skip whitespace/comments; then match the longest token matching any rule; ties are impossible by construction (all ambiguities are resolved by length). On a character that cannot start any token: `E0001` with the code point printed.

## 2.8 Termination policy: semicolons required

**[DECISION D01 — mandatory semicolons; no newline significance.]** Every statement and every top-level `const` item ends with `;`. Blocks, `fn` definitions, and `struct` definitions end with `}` and take no semicolon. Newlines are plain whitespace.

Justification:
- Deterministic, context-free parsing with no line bookkeeping in the parser — the lexer never needs to inject or suppress virtual semicolons.
- Multi-line expressions work with zero continuation rules (no Go-style "trailing operator" heuristics, no Swift-style `+`-at-line-end conventions to document and highlight).
- The user base is Java-trained; required semicolons are the zero-surprise option.
- Cost is one character per statement — acceptable for arena programs where brevity comes from `out`, `let` inference, and no boilerplate.

Automatic semicolon insertion (JavaScript) and newline-as-terminator (Python) were both rejected: both require line information to affect parsing, which complicates the parser, the dump formats, and error recovery.

## 2.9 Reserved for the future

The following identifiers are **not** keywords but are rejected as identifiers (`E0013: '<name>' is reserved for future use`) so that v0.2 features cannot break v0.1 programs:

```text
i8 i16 u8 u16 u32 usize f32 f128
enum match impl trait pub use mod type operator interface
new null nil none static extern inline defer unsafe
loop do switch case default
try catch throw this self super
async await yield class where gen
```

The characters `?`, `..`, `=>`, `#`, `$`, `@`, and `\` are likewise reserved (currently `E0001`/`E0012`). `?` is the leading candidate for option types in v0.2.

---

# 3. Type System (v0.1)

## 3.1 Primitive types and layouts

| Type | Bits | LLVM repr | Range / values | Alignment |
|---|---|---|---|---|
| `i32` | 32, signed | `i32` | −2 147 483 648 … 2 147 483 647 | 4 |
| `i64` | 64, signed | `i64` | −2⁶³ … 2⁶³−1 | 8 |
| `u64` | 64, unsigned | `i64` (unsigned interpretation) | 0 … 2⁶⁴−1 | 8 |
| `f64` | 64, IEEE 754 binary64 | `double` | finite, ±inf, NaN (canonical) | 8 |
| `bool` | 8 | `i8` storage / `i1` ops | `false`, `true` (byte values exactly 0/1) | 1 |
| `char` | 8, unsigned | `i8` | 0 … 255 (a byte; D16) | 1 |
| `void` | — | `void` | no values; return types only | — |
| `str` | 128 (fat) | `{ ptr, i64 }` | immutable byte view (§3.7) | 8 |
| `[]T` (slice) | 128 (fat) | `{ ptr, i64 }` | mutable view of `T` elements (§3.7) | 8 |
| `&T`, `&mut T` | 64 | `ptr` | borrow of a `T` location (§3.10) | 8 |
| `struct S` | — | named literal `%struct.S` | value type (§3.8) | max of fields |

Generated code only ever stores `0`/`1` in a `bool`. `f64` follows IEEE 754 with round-to-nearest-even; NaN payloads are not observable in v0.1 (all NaNs print and compare as `nan`; `NaN != NaN` is `true`). There is no `f32`, `u8`/`u32`, `usize`, or integer type other than `i32`/`i64`/`u64` in v0.1 (§2.9).

## 3.2 Literal typing (contextual, with defaults)

An integer literal has a type determined in three steps; this mirrors Java's int/long literal behavior and Go's untyped constants.

1. **Suffix wins.** `42u64` is `u64`; the value must fit (`E3006`).
2. **Context types.** If the literal appears where a type is known — after `let x: T =`, in a call argument, in a `return`, or as the operand of a `as`-cast-free unification (§3.3) — and `T` is an integer type: the literal takes type `T` if the magnitude fits (`E3006` otherwise). Special contexts:
   - `T = char`: decimal/hex value 0–255 accepted, typed `char` (Java's constant narrowing: `let c: char = 65;`). Float literals in integer or `char` context: `E3006`.
   - `T = f64`: integer literals convert exactly if representable, else round-to-nearest (deterministic; values above 2⁵³ may lose exactness — same rule as Java).
   - `T = bool`: integer literals rejected, `E3006` (no int→bool).
   - **`INT_MIN` rule:** under a *direct* unary minus, the checked range is the negated value: `let x: i32 = -2147483648;` is valid (the literal `2147483648` is accepted because `-2147483648` fits `i32`); `let x: i32 = 2147483648;` is `E3006`.
3. **Default ladder.** No context (e.g., the argument of `out`): smallest of `i32`, then `i64`, then `u64` that fits; none fits ⇒ `E0004`.

Float literals are `f64` always. `true`/`false` are `bool`; character literals are `char`; string literals are `str`.

## 3.3 Implicit conversions (promotion, widening)

**[DECISION D23 — Java-style implicit widening; unsigned stays explicit.]** The following conversions are implicit, in every *value position*: binary operands, assignment/initialization RHS, call arguments, and `return` expressions:

| From → To | Implicit? | Notes |
|---|---|---|
| `i32` → `i64` | ✔ | always value-preserving |
| `i32` → `f64` | ✔ | rounds-to-nearest; may lose exactness above 2⁵³ (documented, deterministic) |
| `i64` → `f64` | ✔ | same note |
| `char` → `i32` | ✔ (promotion) | zero-extend; applies **only in binary operations**, not in assignments (see below) |
| `u64` → any / any → `u64` | ✘ | `E3005` mixed signed/unsigned — cast required |
| `f64` → any integer | ✘ | cast required (§3.4) |
| `i64` → `i32` | ✘ | narrowing — cast required |
| `bool`/`str`/slices/structs/refs → anything | ✘ | never implicit |
| anything → `bool` | ✘ | no truthiness; write `!= 0` (D24 area; conditions are §5.2) |

**Binary operand unification algorithm** (numbered so the checker implements it verbatim):

1. Same type ⇒ done.
2. One `char` and the other integer ⇒ promote `char` to the integer type if it is `i32`/`i64`/`u64` (zero-extend); `char`+`char` ⇒ both promote to `i32` and the *result* is `i32` (Java behavior).
3. Both integer, one `i32` and one `i64` ⇒ `i64`.
4. One `i32`/`i64` and one `f64` ⇒ `f64` (the integer converts).
5. `u64` with any signed integer or `f64` ⇒ `E3005` (cast one side).
6. Anything involving `bool`, `str`, slices, structs, or references in arithmetic/bitwise/shift position ⇒ `E3002`.

Result types: arithmetic ⇒ unified type; comparisons ⇒ `bool`; `==`/`!=` ⇒ `bool` (permitted operand pairs: integer with integer after unification, `f64` with `f64`, `bool` with `bool`, `char` with `char`, `str` with `str` byte-wise; slices/structs/references ⇒ `E3003`); `&&`/`||`/`!` ⇒ `bool` on `bool` only; bitwise/shift ⇒ integers only (`i32`/`i64`/`u64`; `char` participates via promotion).

**Compound assignment does not implicitly narrow.** `x += y` type-checks as `x = x + y`, and the sum must be *implicitly* convertible back to `x`'s type. `i32_var += i64_val` is `E3001` (Java would compile this with a silent narrowing cast; Kite does not — D07 note).

## 3.4 Explicit casts (`as`)

```ebnf
cast ::= unary ( "as" type )*
```

`as` is a postfix-ish operator between unary and multiplicative precedence (§4.5), left-associative: `x as i64 as u64` is `(x as i64) as u64`; `-x as i64` is `(-x) as i64`; `x as i64 * 2` is `(x as i64) * 2`.

| Cast | Semantics |
|---|---|
| `i32` → `i64` | sign-extend |
| `i64` → `i32`, `u64` → `i32`/`i64` | truncate to low bits, reinterpret |
| `i32`/`i64` ↔ `u64` | same bits, reinterpret |
| `i32`/`i64`/`u64` → `f64` | exact if representable, else round-to-nearest |
| `f64` → `i32`/`i64` | round toward zero; NaN ⇒ 0; out of range ⇒ clamp to MIN/MAX (**saturating**, Java semantics — **[DECISION D15]**) |
| `f64` → `u64` | round toward zero; NaN ⇒ 0; clamp to [0, 2⁶⁴−1] |
| `u64` → `f64` | round-to-nearest |
| `i32`/`i64`/`u64` → `char` | low 8 bits (mod 256) |
| `char` → `i32`/`i64`/`u64`/`f64` | zero-extend, exact |

Rejected casts (`E3008`): anything involving `bool` (use `!= 0` / `x != 0 as`-free forms; `bool`→int and int→bool are errors), `void`, `str`, slices, structs, references; and `f64` → `char` (write `x as i32 as char`). **`as` never traps at runtime** — it is total and deterministic by design; that is its entire purpose.

## 3.5 Overflow, division, and shift semantics

| Operation | Semantics |
|---|---|
| `+ - *` on integers | **wrap** (two's complement) — D13, Java semantics |
| unary `-` | wrap (`-i32::MIN` is itself) |
| `/` `%` by zero | runtime error `R0101` (checked — D12) |
| `i32::MIN / -1`, `i64::MIN / -1` | runtime error `R0102` (signed division overflow — would be LLVM UB for both widths, so it is checked) |
| `/` `%` on integers | C/Java truncation: quotient truncated toward zero; remainder has the sign of the dividend, `\|r\| < \|d\|` |
| `/` `%` on `f64` | IEEE division; `%` is C `fmod` (sign of dividend) — never traps |
| `<< >>` amounts | **masked** to the width of the left operand (Java: `b & 63` for `i64`) — **[DECISION D14]**. The amount's type does not unify with the left operand; result type = left operand type |
| `f64` comparisons | IEEE partial order: all comparisons with NaN are `false`; `NaN != NaN` is `true` |

Rationale for wrap — **[DECISION D13]**: wrapping is what Java does (no surprise for our user base), it is free in codegen, and it is deterministic. Trapping (`R0xxx`) was rejected for v0.1 because in arena code, wraps are occasionally *used* deliberately and checks would tax every arithmetic op; a `--overflow-checks` flag is a v0.2 candidate.

## 3.6 `bool`, `char`, `str`

`bool` supports only `== != ! && ||` and condition positions; bitwise operators on `bool` are `E3002` (use `&&`/`||`). `char` is an unsigned byte (D16): `'A' == 65` is `true`; `s[i]` on a `str`/slice yields a `char`; `char` promotes to integers in arithmetic (§3.3); `'\u{...}'` belongs to strings only (§2.4.4). `str` is an immutable view of bytes: literals are static data; `len(s)` returns the byte count; `s[i]` yields a `char` (byte-wise indexing — Unicode-aware operations are explicitly deferred to v0.2, documented here so nobody expects them in v0.1); there is no concatenation, slicing, or comparison beyond `==`/`!=` in v0.1.

## 3.7 Slices

`[]T` is a fat value `(ptr, len)` referring to `len` contiguous, *shared* elements. This is the only array type in v0.1 — **[DECISION D20]**: there are no fixed-size stack arrays `[T; N]`.

- **Creation:** array literals `[e1, e2, e3]` (typed `[]T` from element unification; empty `[]` is `E3006` — no inferable element type) and the input builtins `read_str`/`read_line` (§5.5).
- **Semantics:** assignment of a slice copies the 16-byte fat value — **contents are shared**, mutations through one name are visible through another (this is exactly Java array reference semantics, called out for the Java-trained reader). Slices returned from functions are valid to read for the rest of the program (D11).
- **Indexing:** `a[i]`, `i` any integer type, load or store. **Bounds are always checked** (`R0201`, includes `i < 0`) — **[DECISION D12]**; a `--no-bounds-check` escape hatch is a v0.2 candidate, not v0.1.
- **`len(a)`** returns `i64` — **[DECISION D17]** (signed lengths and indices; negative index is a runtime error, never UB).
- **Literals in IR:** an array literal whose elements are all constant expressions MAY lower to static data with no runtime allocation; otherwise it lowers to `kite_alloc(n * sizeof(T), align)` plus element stores. Both paths are visible in `--emit-llvm` (P3).

## 3.8 Structs

```kite
struct Point { x: f64, y: f64 }
```

Declared at module level; nominal types; fields have a declared order and are laid out in that order with natural alignment (never reordered — deterministic ABI, P1). Structs are **value types**: assignment, argument passing, and return copy the struct bytes — *shallowly*: a slice field copies the fat value, so its contents remain shared (documented consequence, not a bug). No methods, no generics, no `impl`, no destructuring, no field visibility in v0.1. A struct must not contain `void`, references (E3020), or itself (directly or transitively — `E3019`, infinite size); it may contain slices and other structs. Struct literal: `Point { x: 1.0, y: 2.0 }` — fields named, in any order, each exactly once (`E3017` for missing/duplicate). Struct literals are restricted in condition heads (§4.6 R1).

## 3.9 Functions

```kite
fn add(a: i32, b: i32) -> i32 { return a + b; }
```

Parameters and return type annotations are mandatory; `main` takes no parameters and returns `void` (D03). Functions are declared at module level in any order (no forward declarations; mutual recursion is fine — resolution runs on signatures first). **No overloading — [DECISION D24]:** one function per name; builtins (`len`, `read_*`, `exit`, `eof`) and `main` are reserved (`E2005`). Function values do not exist; calls call named functions only (§4.4). A non-void function must end with a `return` on every path, checked by the conservative recursive rule: the last statement of the body is `return`, or an `if`/`else` where **both** branches satisfy the rule and the `else` is present (`E3012` otherwise). Calls of a non-function, wrong arg count (`E3009`), or non-convertible arg types (`E3010`) are compile errors.

## 3.10 References (borrows) — and no pointers

**[DECISION D10 — no raw pointers in v0.1; references are parameter-only borrows.]** The *only* pointer-like types are:

```ebnf
ref_type ::= "&" type | "&" "mut" type
```

Exact safety rules:

1. `&T` / `&mut T` may appear **only** as function parameter types. Reference-typed locals, fields, array elements, returns, and casts are `E3020`. A reference therefore cannot be *stored anywhere* — it exists only for the duration of one call.
2. At the call site, `&e` / `&mut e` creates a borrow; `e` must be an **lvalue** (§4.5). For `&mut`, the location must be reachable from a mutable binding without passing through an `&` (E3021 otherwise).
3. **Safety argument (why no borrow checker is needed in v0.1):** since references cannot be stored, cannot be returned, and there is no deallocation, no reference can outlive the callee's frame or dangle. Aliasing `&mut` (e.g., `swap(&mut a[0], &mut a[1])` or `f(&mut x, &mut x)`) is *not excluded* in v0.1 — it is memory-safe (no UB, all accesses checked) but may be confusing; it is permitted and documented, to be revisited with v0.2 exclusivity rules.
4. Use inside the callee: `*x` reads/writes through a reference (assignment targets may be `*lv`, §4.4); indexing and field access auto-deref one level (`a[i]`, `p.x` where `a: &mut []i32`, `p: &mut Point`).
5. `&&`, `&[]i32` (slice of refs), `&void`, `&mut str` (`str` is immutable) are `E3020`/`E3008`.

`str` and `[]T` are *not* references but fat values (§3.7); the distinction matters for assignment: assigning a slice rebinds the view, assigning a struct field through a reference mutates the referent.

## 3.11 Type grammar

```ebnf
type      ::= "void" | "i32" | "i64" | "u64" | "f64" | "bool" | "char" | "str"
            | slice_type | ref_type | IDENT
slice_type ::= "[" "]" type
ref_type  ::= "&" type | "&" "mut" type
```

`IDENT` in type position refers to a declared struct (`E2002` if unknown). The type grammar is context-free and parsed by the same recursive-descent machinery as expressions; `&` and `mut` are disambiguated by position (type position vs. expression position — §4.7).

---

# 4. Grammar & Syntax (EBNF)

## 4.1 Notation

See §0.2. The full consolidated grammar is repeated in Appendix C and shipped as `kite-grammar.ebnf`. The grammar is **LL(1)** with two one-bit context flags (§4.7); there is no backtracking anywhere.

## 4.2 Program and items

```ebnf
module      ::= item+ EOF
item        ::= fn_def | struct_def | const_decl

fn_def      ::= "fn" IDENT "(" param_list? ")" "->" type block
param_list  ::= param ( "," param )* ","?
param       ::= IDENT ":" type

struct_def  ::= "struct" IDENT "{" field_list? "}"
field_list  ::= field ( "," field )* ","?
field       ::= IDENT ":" type

const_decl  ::= "const" IDENT ( ":" type )? "=" const_expr ";"
```

**[DECISION D03 — `fn main() -> void` is the only entry point.]** No top-level statements in v0.1. Rationale: the module grammar stays a plain item list (trivial parser and dump format); Java-trained users expect a `main` anyway; and two extra lines is a poor reason to complicate the language's most load-bearing grammar rule. Main's signature must be exactly `fn main() -> void` (`E2004` missing, `E2005` wrong shape / name reused). `const` items must have constant initializers (§4.4, §5.1).

## 4.3 Statements

```ebnf
block        ::= "{" statement* "}"

statement    ::= let_stmt | const_stmt | assign_stmt | out_stmt
              | if_stmt | while_stmt | for_stmt
              | return_stmt | break_stmt | continue_stmt
              | block | call_stmt

let_stmt     ::= let_init ";"
let_init     ::= "let" IDENT ( ":" type )? "=" expression
const_stmt   ::= "const" IDENT ( ":" type )? "=" const_expr ";"

assign_stmt  ::= assignment ";"
assignment   ::= lvalue assign_op expression
assign_op    ::= "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "<<=" | ">>=" | "&=" | "|=" | "^="

out_stmt     ::= "out" expression ";" | "outln" expression? ";"

if_stmt      ::= "if" expression block ( "else" ( if_stmt | block ) )?
while_stmt   ::= "while" expression block
for_stmt     ::= "for" "(" for_init? ";" expression? ";" for_step? ")" block
for_init     ::= let_init | expression
for_step     ::= assignment | expression

return_stmt  ::= "return" expression? ";"
break_stmt   ::= "break" ";"
continue_stmt::= "continue" ";"
call_stmt    ::= call_expression ";"
```

Notes:

- **Bodies require braces — [DECISION D06]:** `if`/`else`/`while`/`for` bodies are `block`s, always `{ ... }`. No dangling-else, no Apple-goto-fail class of bugs, unambiguous formatting. `else if` is the allowed chain form.
- **`out` / `outln` are keyword statements, not functions — [DECISION D02]:** `out e;` prints `e` with **no** trailing newline; `outln e;` prints `e` then `\n`; bare `outln;` prints only a newline. Byte-exact output control (no magic newline ever), which is what arena judges demand. Printable types: `i32 i64 u64 f64 bool char str` (`E3022` for slices/structs/references). `out` requires an expression; `outln`'s is optional.
- **`for` is C-style with all three clauses optional — [DECISION D27]:** init is a `let_init` (scoped to the loop) or an expression (assignments are not expressions, §4.5, so pre-existing counters are set before the loop); cond defaults to `true`; step is an assignment or expression evaluated after each iteration. Parentheses are required.
- **`assignment` / `let_init` factoring:** the semicolon-less cores are shared between statement position and `for` clauses — one parse function each, reused.
- **Expression statements must be calls — [DECISION D22]** (`E1005`): only `f(x);`-shaped statements (including builtins like `exit(0);`) are legal. `x + 1;` is `E1005`. Rationale: a bare expression statement has no effect unless it calls; rejecting it removes the classic `sum + x;` typo-silently-does-nothing bug. (Java would compile it.)
- **`break`/`continue`** must be lexically inside a loop (`E2006`).

```kite
fn main() -> void {
    let n = 10;                        // inferred i32
    let total: i64 = 0;                // explicit i64
    for (let i = 0; i < n; i += 1) {   // i: i32, scoped to the loop
        if i % 2 == 0 { continue; }
        if i > 7 { break; }
        total += i;                    // i32 widens into i64 accumulator
    }
    outln total;                       // prints "25\n"
    outln;                             // prints "\n"
}
```

## 4.4 Expressions

```ebnf
expression     ::= logical_or

logical_or     ::= logical_and ( "||" logical_and )*
logical_and    ::= equality ( "&&" equality )*
equality       ::= comparison ( ( "==" | "!=" ) comparison )*
comparison     ::= bit_or ( ( "<" | "<=" | ">" | ">=" ) bit_or )*
bit_or         ::= bit_xor ( "|" bit_xor )*
bit_xor        ::= bit_and ( "^" bit_and )*
bit_and        ::= shift ( "&" shift )*
shift          ::= additive ( ( "<<" | ">>" ) additive )*
additive       ::= multiplicative ( ( "+" | "-" ) multiplicative )*
multiplicative ::= cast ( ( "*" | "/" | "%" ) cast )*
cast           ::= unary ( "as" type )*

unary          ::= ( "-" | "!" | "~" | "*" | "&" | "&" "mut" ) unary | postfix
postfix        ::= primary postfix_op*
postfix_op     ::= "(" arg_list? ")" | "[" expression "]" | "." IDENT

primary        ::= INT | FLOAT | STRING | CHAR_LITERAL | "true" | "false"
                | "(" expression ")" | array_literal | struct_literal | IDENT
arg_list       ::= expression ( "," expression )* ","?

array_literal  ::= "[" ( expression ( "," expression )* ","? )? "]"
struct_literal::= IDENT "{" ( field_init ( "," field_init )* ","? )? "}"
field_init     ::= IDENT ":" expression

call_expression::= IDENT "(" arg_list? ")"
lvalue         ::= "*" lvalue | lvalue_base
lvalue_base    ::= IDENT | lvalue_base ( "[" expression "]" | "." IDENT )
```

Notes:

- **`&` and `*` are parsed at the unary level and disambiguated by position** (`&x` borrow vs. `a & b` bitand; `*p` deref vs. `a * b` multiply). No grammar ambiguity arises because prefix and infix positions never overlap. The `unary` production is the *only* home for `&`/`&mut`/`*` prefixes (an earlier draft also listed `"&" lvalue` under `primary` — removed in the locked v0.1 text as a duplicate); the lvalue requirement on `&`/`&mut` operands is enforced by the checker (`E3021`), not the grammar.
- **Calls parse permissively, the checker restricts:** `postfix_op "(" ... ")"` allows any callee *syntactically*; the type checker then requires the callee to be a plain function or builtin name (`E3024` otherwise, e.g. calling a variable). This keeps the parser tiny and puts policy in one place. `call_expression` is the same shape, used in statement position.
- **`lvalue`** (assignment targets and `&`/`&mut` operands): identifiers, indexing, field access, and explicit `*` deref — including mixed chains like `a[i].x` and `*p`. Any other expression on the left of an assignment is `E3014`.
- **Trailing commas are allowed in every comma-separated list — [DECISION D19]** (parameters, arguments, array/struct literals, struct fields), Rust-style and diff-friendly; the grammar's `","?` shows exactly where.
- **No ternary in v0.1 — [DECISION D18]** and **no increment/decrement operators — [DECISION D07]:** `i += 1` is the idiom; `++` was rejected because pre/post value semantics are a famous confusion source, and compound assignment covers every use.
- **`const_expr`** (used by `const`): the `expression` grammar restricted to literals, unary `- ~ !`, binary operators, identifier references to earlier consts, and array/struct literals of const exprs. **Everything else is rejected with `E4001` (non-constant initializer): function and builtin calls (including I/O — `read_*`, `exit`), references to `let` locals, borrows (`&`/`&mut`), indexing, field access, and `out`/`outln`.** Const arithmetic is evaluated **exactly** in i128 with signed wraparound forbidden — overflow is `E4003`, division by zero is `E4002`. Const slice literals lower to static data.

## 4.5 Operator precedence and associativity

Highest binds tightest. Levels 1–13 are expression grammar; level 14 is statement-only.

| # | Class | Operators | Assoc | Notes |
|---|---|---|---|---|
| 1 | postfix | `a[i]` `a.f` `f(x)` | left | call, index, field |
| 2 | unary | `-` `!` `~` `*` `&` `&mut` | right | prefix |
| 3 | cast | `as` | left | `(x as i64) as u64` chains |
| 4 | multiplicative | `*` `/` `%` | left | |
| 5 | additive | `+` `-` | left | |
| 6 | shift | `<<` `>>` | left | C/Java position (below `+`) |
| 7 | bitand | `&` | left | |
| 8 | bitxor | `^` | left | |
| 9 | bitor | `|` | left | |
| 10 | relational | `<` `<=` `>` `>=` | left | |
| 11 | equality | `==` `!=` | left | |
| 12 | logical and | `&&` | left | short-circuit |
| 13 | logical or | `||` | left | short-circuit |
| 14 | assignment | `= += -= *= /= %= <<= >>= &= \|= ^=` | — (stmt) | not an expression (D05) |

**[DECISION D05 — assignment is a statement, not an expression.]** Kills the `if (a = b)` bug class and the `a = b = c` chain entirely; simplifies the expression grammar. **[DECISION D08 — bitwise bind tighter than comparisons (Rust-style, deviating from Java/C).]** Levels 7–9 sit above 10–11, so `a & mask == 0` means `(a & mask) == 0` — in C/Java it silently means `a & (mask == 0)`, a classic silent bug. Everything else keeps the C/Java order the user's fingers know.

Worked examples (normative for the test suite):

```text
1 + 2 * 3          ⇒  1 + (2 * 3)
- x as i64         ⇒  (- x) as i64
x as i64 * 2       ⇒  (x as i64) * 2
1 << 2 + 3         ⇒  1 << (2 + 3)              // matches C/Java; surprises people, documented
a & mask == 0      ⇒  (a & mask) == 0            // D08: differs from Java/C on purpose
!x && y            ⇒  (!x) && y
a < b == c < d     ⇒  (a < b) == (c < d)         // equality of two bools — fine
a < b < c          ⇒  (a < b) < c               // parse: OK; type: E3003 (bool is not ordered)
*f(&mut x)         ⇒  *(f(&mut x))              // postfix binds tightest
```

## 4.6 Named restrictions

- **R1 — struct literals in condition heads — [DECISION D21]:** in `if`/`while`/`for` condition position, a struct literal must be parenthesized (`E1004`). Unparenthesized, `if p { … }` cannot be split into condition-then-block: the parser would read `p { … }` as a struct literal and then find no block. So write `if (p) { … }`, or parenthesize the literal and continue the expression: `if (Point { x: 1.0, y: 2.0 }).x > 0.0 { … }`. Rust uses the same rule; it removes the only LL(1) conflict in the grammar.
- **R2 — conditions must be `bool`:** `if 1 { }` is `E3007` (no truthiness).
- **R3 — for-init is not an assignment:** `for (i = 0; …)` is `E1001` (assignments are statements; initialize the counter before the loop or use `let`).
- **R4 — expression statements must be calls:** `E1005` (§4.3).
- **R5 — `main` must be exactly `fn main() -> void`:** `E2005`.

## 4.7 Implementation note: parser modes (informative)

Two one-bit flags make the grammar LL(1): (a) **condition mode** — while parsing an `if`/`while`/`for` condition, the parser refuses `IDENT "{"` (struct literal, R1) so that `{` always begins the block; (b) **type mode** — inside annotations, `&`, `mut`, and identifier-vs-keyword reading follow §3.11. No backtracking, no precedence climbing beyond the 13 levels above, one token of lookahead everywhere. Error recovery: on a statement-level error, the parser skips to the next `;` or `}` boundary and continues (cap 100 diagnostics, `E6002`); M1 MAY stop at the first error, M2 MUST recover at statement boundaries.
# 5. Semantics, Memory & ABI Rules

## 5.1 Scoping, shadowing, mutability

**Mutability — [DECISION D04 — `let` is mutable by default; `const` is the immutable form.]**

| Declaration | Rebindable | Contents writable | Initializer |
|---|---|---|---|
| `let x = e;` | ✔ | ✔ (elements, fields reachable through `x`) | required |
| `const C = e;` | ✘ | ✘ | required, must be a `const_expr` (§4.4) |

Rationale: in arena code most locals accumulate (`count`, `best`, `total`), so Rust's immutable-by-default would put `mut` on most declarations. `const` covers the genuinely-fixed values, and Java's mental model (`final`) maps directly. Rule for writers: if a binding never changes, prefer `const`.

**Scoping.** Blocks introduce scopes: `if`/`else`/`while`/`for` bodies, and the `for` init (`let i` is scoped to the loop). The `for` step re-evaluates in that scope. A binding is visible from its declaration to the end of its scope; name resolution is lexical, innermost-first. Module-level names (`fn`, `struct`, top-level `const`) form the outermost scope and are visible everywhere (§3.9).

**Shadowing — [DECISION D25 — inner-scope shadowing allowed; same-scope redeclaration is an error.]** An inner block may shadow any outer name, with a different type allowed (`let` over `const` over function name over struct name is fine — e.g., a local `let len = 3;` shadows the builtin `len`). Redeclaring in the *same* scope is `E2001`. Java forbids local shadowing entirely; we allow it because arena code reuses names like `x` and `i` between loop phases, and a same-scope ban plus inner-shadowing permission gives the useful middle ground.

## 5.2 Evaluation order

All effects run strictly **left to right in source order**; there is no unspecified or undefined order anywhere (P1/P2):

1. Assignment `lv = e` / `lv op= e`: evaluate the target path (`a`, then index/field subexpressions, e.g. `f()` in `a[f()]`) **once** — for `op=`, once total, reused for the load and store — then evaluate `e`, then store.
2. Binary `l op r`: `l` then `r`. Compound conditions `&&`/`||`: left first; if it decides the result, the right operand is **not evaluated at all** (guaranteed, and its side effects — e.g. a `read_i64()` — do not happen).
3. Call `f(a1, …, an)`: arguments left to right.
4. Index `a[i]`: base, then index; then the bounds check.
5. `out e;`: evaluate `e`, then print.
6. `for`: init once; then (cond, body, step) per iteration, in that order.

Conditions (`if`, `while`, `for`) must be exactly `bool` (`E3007`).

## 5.3 Pass-by-value vs pass-by-reference

| What is passed | Mechanism |
|---|---|
| `i32 i64 u64 f64 bool char` | by value (copy) |
| `struct S` | by value: the struct bytes are **copied** (shallowly — slice fields still share contents, §3.8) |
| `[]T`, `str` | the 16-byte fat value is copied; **contents are shared** — callee writes to `a[0]` are visible to the caller (Java array semantics) |
| `&T`, `&mut T` | by reference (§3.10) — the only way to give a callee write access to one caller variable |

The reference story is deliberately tiny: references exist only in parameter position, never stored, never returned, cannot dangle because nothing is ever deallocated and a reference cannot outlive the call (§3.10, the safety argument in full).

## 5.4 Memory model

Three storage classes only:

1. **Static data:** string literals, `const` slice literals, `const` scalars — private globals, immutable.
2. **Stack:** parameters, locals, struct values, fat values. Frames are ordinary LLVM `alloca`s; the compiler MAY move/eliminate them under optimization, which is unobservable (no address-of besides §3.10 borrows, which are lowered to pointers but never stored — §5.6).
3. **Heap (`kite_alloc`):** non-constant array literals. **[DECISION D11 — no `free` in v0.1.]** `kite_alloc` is a bump allocator returning **zero-initialized** memory; allocations are never freed; out-of-memory aborts with `R0202`. For arena programs (seconds of runtime), process-exit-is-the-free is the fastest correct strategy and removes the entire use-after-free/double-free/leak-audit category. Long-running Kite services are out of scope for v0.1. The allocation count is fully visible in source (slice literals, `read_str`, `read_line`) and in IR (calls to `kite_alloc`) — P3.

## 5.5 Runtime library and C ABI (libkrt)

All runtime symbols are `extern "C"` (C calling convention), unprefixed `kite_`/`kite$` (below), and constitute the entire runtime surface — there is no hidden runtime. The compiler links `libkrt.a` (implementation language: C17). `kite_out_*` write to **stdout without a trailing newline**; buffering is runtime-internal (full buffering) with mandatory flush before every exit path. `kite_in_*` read from **stdin**.

| Symbol | C prototype | Behavior |
|---|---|---|
| `kite_out_i64` | `void kite_out_i64(int64_t v)` | decimal, `-` for negatives |
| `kite_out_u64` | `void kite_out_u64(uint64_t v)` | decimal |
| `kite_out_f64` | `void kite_out_f64(double v)` | **shortest decimal that round-trips**; integral values end in `.0` (`5.0`); `-0` prints `-0`; `inf`, `-inf`, `nan` |
| `kite_out_char` | `void kite_out_char(uint8_t c)` | one raw byte |
| `kite_out_str` | `void kite_out_str(const uint8_t *p, int64_t n)` | exactly `n` bytes |
| `kite_out_bool` | `void kite_out_bool(uint8_t b)` | `true` / `false` |
| `kite_nl` | `void kite_nl(void)` | one `\n` byte |
| `kite_alloc` | `void *kite_alloc(int64_t size, int64_t align)` | bump; zero-initialized; aborts `R0202` on failure |
| `kite_exit` | `void kite_exit(int32_t code)` | flush both streams; `exit(code)` (OS takes low 8 bits) |
| `kite_in_i64` | `int64_t kite_in_i64(void)` | skip whitespace, read signed token; `R0301` at EOF, `R0302` malformed |
| `kite_in_u64` | `uint64_t kite_in_u64(void)` | skip whitespace, read unsigned token; `R0301`/`R0302` |
| `kite_in_f64` | `double kite_in_f64(void)` | skip whitespace, read token; `R0301`/`R0303` |
| `kite_in_char` | `int32_t kite_in_char(void)` | next byte (no skip), `-1` at EOF — never an error |
| `kite_in_token` | `const uint8_t *kite_in_token(int64_t *n)` | skip whitespace, read non-whitespace run into a runtime-owned growable buffer; slice valid **until the next `kite_in_token`/`kite_in_line`** |
| `kite_in_line` | `const uint8_t *kite_in_line(int64_t *n)` | read through `\n` (or EOF), **excluding** the terminator; `R0301` only at immediate EOF with zero bytes |
| `kite_in_eof` | `uint8_t kite_in_eof(void)` | peek: `1` if at EOF (no read consumed), else `0` |
| `kite_rt_fail` | `_Noreturn void kite_rt_fail(int32_t rcode, const uint8_t *file, int32_t line, int32_t col, const uint8_t *msg)` | print the runtime diagnostic (§6.1 format), flush, `exit(101)` |

**Builtin surface (mapped onto the table above; reserved names, `E2005` if a user defines them):**

| Builtin | Lowering |
|---|---|
| `out e;` / `outln e;` | type-dispatched `kite_out_<t>` call; `outln` adds `kite_nl()` |
| `len(a)` | no call — loads the `len` field of the fat value at compile time; argument must be a slice or `str` (`E3002`) |
| `read_i64() read_u64() read_f64()` | `kite_in_*` |
| `read_char()` | `kite_in_char`, returning `i32` (`-1` EOF sentinel) |
| `read_str() read_line()` | `kite_in_token` / `kite_in_line`, returning `str` |
| `eof()` | `kite_in_eof` |
| `exit(code)` | `kite_exit(code)`; `code` is `i32` |

`read_char`'s `-1` sentinel is the one place v0.1 encodes "absence" — noted deliberately; the v0.2 `?`-type proposal (§2.9) would replace it. The ABI's char asymmetry is intentional and consistent with §3.1: `kite_out_char` *takes* a `uint8_t` (the language `char`, an 8-bit unsigned value), while `kite_in_char` *returns* an `int32_t` because EOF must be encoded *outside* the `char` range as `-1`; correspondingly, the Kite-level `read_char()` returns `i32` (never `char`), and callers compare against `-1`.

## 5.6 Symbol mangling and entry point

User function `f` ⇒ LLVM symbol **`kite$f`**. User top-level `const N` ⇒ private symbol `kite$const$N`. Struct `S` ⇒ LLVM type `%struct.S`. Since `$` is not a valid Kite identifier character (§2.2), user names **cannot** collide with each other's mangling or with the `kite_*` runtime symbols (a user function named `kite_out_i64` still compiles to `kite$kite_out_i64`). The emitted entry point is a generated `main`:

```llvm
define i32 @main() {
entry:
  call void @kite$main()
  ret i32 0
}
```

Runtime errors never unwind to this `main`: the failing instruction's check branch calls `kite_rt_fail` (which `exit(101)`s) with the static `file`/`line`/`col` of the failing operation and a message. E.g., `a[i]` emits `icmp` bounds checks on `i` and `len(a)` and a failure block with the index location. `--emit-llvm` shows every check (P2/P3: no hidden control flow).

**ABI details:** all Kite functions use LLVM's default C calling convention; slices/`str` are passed as `{ ptr, i64 }` aggregates by value; structs as LLVM literal aggregates (the target lowers small aggregates into registers per its own ABI — sufficient, deterministic per target, and invisible to the language). Booleans are `i1` values from comparisons, `zext`ed to `i8` at storage/passing boundaries.

**M1 lowering note:** in the M1 build, `main` is the only function and its body is emitted **directly** as `define i32 @main()` (with `return`/fall-off lowering to `ret i32 0`) — exactly the module shape of §7.5. The `kite$main` symbol and the wrapper above apply to user functions from M3 onward; emitting them in M1 would contradict the §7.5 acceptance fixture.

## 5.7 Exit codes

| Situation | Code |
|---|---|
| Normal completion of `main` | 0 |
| `exit(n)` | `n` (host OS observes `n & 0xFF`) |
| Runtime error (`R####`) | 101, after flushing stdout |
| Compiler: success | 0 |
| Compiler: compilation errors | 1 |
| Compiler: usage / I/O error | 2 |

## 5.8 Error taxonomy

**Compile-time** (process exit 1, no output file; diagnostics format §6.1). Ranges are reserved per phase; codes are stable once shipped.

| Range | Phase | Registry (v0.1) |
|---|---|---|
| E0001–E0999 | **Lexical** | E0001 invalid character · E0002 identifier > 255 bytes · E0003 string literal > 1 MiB · E0004 integer magnitude > u64 max · E0005 malformed numeric literal (underscore/radix) · E0006 invalid escape or char-literal content · E0007 unterminated string · E0008 unterminated block comment · E0009 unterminated char literal · E0010 empty char literal · E0011 NUL byte in source · E0012 malformed float literal · E0013 reserved identifier · E0014 float literal out of range |
| E1001–E1999 | **Syntax** | E1001 unexpected token (expected …) · E1002 expected `;` · E1003 expected block `{` · E1004 struct literal in condition head (R1, §4.6) · E1005 expression statement not a call (R4) |
| E2001–E2999 | **Names** | E2001 duplicate definition in same scope · E2002 undefined name · E2003 (reserved) · E2004 missing `main` · E2005 reserved/invalid `main` signature or builtin name · E2006 `break`/`continue` outside loop |
| E3001–E3999 | **Type checking** | E3001 type mismatch (assignment/initializer) · E3002 invalid operand types · E3003 invalid comparison/equality operand pair · E3004 invalid unary operand (e.g. `-x:u64`, `!x:i32`, bitwise on `bool`) · E3005 mixed signed/unsigned (cast required) · E3006 literal out of range for context · E3007 condition not `bool` · E3008 invalid cast pair · E3009 argument count mismatch · E3010 argument type mismatch · E3011 return type mismatch · E3012 missing `return` on a control path · E3013 target not mutable · E3014 not an lvalue · E3015 index of non-slice · E3016 unknown field / not a struct · E3017 struct literal missing/duplicate field · E3018 duplicate field in struct definition · E3019 recursive struct · E3020 reference in invalid position (stored/returned/`&&`/`&void`/`&mut str`) · E3021 `&mut` of non-mutable location · E3022 `out` of unprintable type · E3023 void value in expression · E3024 call of non-function · E3025 deref of non-reference · E3026 invalid auto-deref |
| E4001–E4999 | **Const evaluation** | E4001 non-constant initializer · E4002 constant division by zero · E4003 constant arithmetic overflow (const arithmetic is exact — no wrap, unlike runtime) |
| E5001–E5999 | **Lowering** | E5001 internal compiler error (bug in `kitec`, exit code 70) |
| E6001–E6999 | **Limits** | E6001 nesting depth > 256 · E6002 diagnostic cap (100) reached · E6003 source > 8 MiB · E6004 more than 64 parameters |
| E7001–E7999 | **Driver** | E7001 cannot open input · E7002 cannot write output · E7003 unknown flag · E7004 linker failure · E7005 no input file |
| E8001–E8999 | **Not implemented in this build** | E8001 `<construct>` lands in Milestone M# — full grammar is parsed; unimplemented constructs fail here, not in the parser |

**Runtime** (process exit 101; one line on stderr; stdout flushed first):

| Code | Condition | Message template |
|---|---|---|
| R0101 | integer division or remainder by zero | `integer division by zero` |
| R0102 | `i32::MIN` or `i64::MIN` divided by `-1` (signed overflow) | `signed division overflow` |
| R0201 | slice index out of bounds (incl. negative) | `index {i} out of bounds for slice of length {n}` |
| R0202 | `kite_alloc` failure | `allocation of {n} bytes failed` |
| R0301 | unexpected end of input | `unexpected end of input` |
| R0302 | malformed integer token | `invalid integer in input` |
| R0303 | malformed float token | `invalid floating-point number in input` |

---

# 6. Diagnostic & Tooling Contract

## 6.1 Diagnostic format

```
<file>:<line>:<col>: error[E####]: <message>
[    <source line>]
[    <caret line>]
[note: <note>]
```

- `line`/`col` are 1-based; `col` counts **Unicode code points**. The snippet shows the offending line (4-space indent) and a caret line: `^` for a 1-column-wide token, `^^^` spanning the token's length (max: the token's span). At most one `note:` line in v0.1.
- Warnings (`warning[W####]`) are **reserved** — v0.1 emits errors only, so the arena UI never has to reason about partial compiles.

Examples (normative for the test suite):

```text
five.kite:2:10: error[E1002]: expected ';' after statement, found '}'
    out 5
         ^
note: '}' at 3:1 closes block of 'main'

sign.kite:6:17: error[E3005]: mixed signed/unsigned arithmetic: 'u64' and 'i64'; use an 'as' cast
    out total_u + total_i;
                ^

cond.kite:4:12: error[E3007]: condition must be 'bool', found 'i32'
    if n % 2 { outln "even"; }
       ^^^^^

five.kite:4:9: runtime error[R0201]: index 5 out of bounds for slice of length 3
```

## 6.2 Minimal AST in C (tagged union + arena)

One struct per syntactic class, kind-tagged, arena-allocated (§1.3). The layout below is the contract — field names are normative for `--emit-tast` and unit tests, but exact C is the team's to own; keep it this shape:

```c
/* kite_ast.h — sketch (M1 subset shown; M2–M4 add Stmt kinds listed below) */
#include <stdint.h>

typedef uint32_t TypeId;            /* index into the type table; 0 = invalid */
typedef uint32_t InternId;          /* index into the string table          */

typedef struct { uint32_t line, col; } SrcLoc;

typedef enum {                       /* every token kind: 1 per keyword, op  */
    TK_EOF, TK_IDENT, TK_INT, TK_FLOAT, TK_STR, TK_CHAR,
    TK_KW_LET, TK_KW_CONST, TK_KW_FN, TK_KW_STRUCT, TK_KW_IF, TK_KW_ELSE,
    TK_KW_WHILE, TK_KW_FOR, TK_KW_BREAK, TK_KW_CONTINUE, TK_KW_RETURN,
    TK_KW_OUT, TK_KW_OUTLN, TK_KW_TRUE, TK_KW_FALSE, TK_KW_AS, TK_KW_MUT,
    TK_KW_VOID, TK_KW_I32, TK_KW_I64, TK_KW_U64, TK_KW_F64, TK_KW_BOOL,
    TK_KW_CHAR, TK_KW_STR,
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,
    TK_AMP, TK_PIPE, TK_CARET, TK_TILDE, TK_SHL, TK_SHR,
    TK_EQEQ, TK_BANGEQ, TK_LT, TK_LE, TK_GT, TK_GE,
    TK_AND_AND, TK_OR_OR, TK_BANG,
    TK_ASSIGN, TK_PLUSEQ, TK_MINUSEQ, TK_STAREQ, TK_SLASHEQ, TK_PERCENTEQ,
    TK_SHLEQ, TK_SHREQ, TK_AMPEQ, TK_PIPEEQ, TK_CARETEQ,
    TK_ARROW, TK_DOT, TK_COMMA, TK_SEMI, TK_COLON,
    TK_LPAREN, TK_RPAREN, TK_LBRACE, TK_RBRACE, TK_LBRACKET, TK_RBRACKET
} TokenKind;

typedef struct Token {
    TokenKind kind;
    SrcLoc     loc;
    const char *text;                /* arena slice, exact source bytes      */
    uint32_t   text_len;
    union { uint64_t i; double f; uint32_t c; } as;  /* decoded value        */
} Token;

typedef enum {
    EX_INT, EX_FLOAT, EX_STR, EX_CHAR, EX_BOOL, EX_IDENT,
    EX_UNARY, EX_BINARY, EX_CAST, EX_CALL, EX_INDEX, EX_FIELD,
    EX_ARRAY, EX_STRUCT, EX_REF
} ExprKind;

typedef enum { U_NEG, U_NOT, U_BITNOT, U_DEREF } UnOp;
typedef enum { B_ADD, B_SUB, B_MUL, B_DIV, B_MOD, B_SHL, B_SHR,
               B_AND, B_OR, B_XOR, B_EQ, B_NE, B_LT, B_LE, B_GT, B_GE,
               B_LOGAND, B_LOGOR } BinOp;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

struct Expr {
    ExprKind kind;
    SrcLoc   loc;
    TypeId   type;                   /* filled by the checker; 0 until then  */
    union {
        struct { uint64_t v; int      suffix; } int_lit;   /* TK suffix enum */
        struct { double   v; }                      float_lit;
        struct { const char *p; uint32_t len; }    str_lit;  /* decoded     */
        struct { uint32_t v; }                     char_lit;
        struct { uint8_t  v; }                     bool_lit;
        struct { InternId name; }                  ident;
        struct { UnOp op; Expr *e; }               unary;
        struct { BinOp op; Expr *l, *r; }          binary;
        struct { Expr *e; TypeId to; }            cast;
        struct { InternId name; Expr **args; uint32_t argc; } call;
        struct { Expr *base, *index; }            index;
        struct { Expr *base; InternId field; }    field;
        struct { Expr **items; uint32_t n; }      array_lit;
        struct { InternId name; struct FieldInit *f; uint32_t n; } struct_lit;
        struct { Expr *target; uint8_t is_mut; }  ref;
    } as;
};

/* Stmt kinds (M1–M4): ST_LET, ST_CONST, ST_ASSIGN, ST_OUT, ST_IF, ST_WHILE,
   ST_FOR, ST_RETURN, ST_BREAK, ST_CONTINUE, ST_BLOCK, ST_CALL.
   Items:    IT_FN, IT_STRUCT, IT_CONST.                       */
```

**Arena contract:** `arena_alloc(a, size, align)` bumps and never frees; all AST nodes, token arrays, strings, types, and the diagnostics array come from one arena; `arena_stats` (bytes, count) feeds `--arena-stats`. The single-`Expr`-struct shape keeps allocation uniform (one bucket size) — per-kind structs are a possible v0.2 refactor only if profiling demands it.

## 6.3 Interning and types

Identifiers and keywords' spellings are interned on first sight (insertion order = `InternId`); `InternId` equality is string equality. Types are interned structurally in a `TypeId` table: primitives, `[]T`, `&T`/`&mut T`, struct (nominal, by `InternId`), function signatures. Type printing (diagnostics, dumps) uses §3.11 spellings exactly: `[]i32`, `&mut Point`, `fn(i32, i32) -> i32` (signature type appears only in diagnostics in v0.1).

## 6.4 Dump formats (machine-checked contracts)

**Tokens** — `--emit-tokens`, one per line: `line:col KIND text`; the `text` field for `TK_STR` is the *unescaped* content quoted with Kite escapes; EOF prints `line:col EOF`.

**AST** — `--emit-tast` (post-sema; `--emit-ast` is the same format minus the `:type` atoms, emitted post-parse). S-expression, one node per line, 2-space indent per depth, children in grammar order; flags `#t`/`#f`; the `:type` atom is always the **last** atom of a node.

| Node | Form |
|---|---|
| module | `(module item*)` |
| fn item | `(fn NAME (p :TYPE)* :RETTYPE body)` — zero params ⇒ no param nodes |
| struct item | `(struct NAME (field :TYPE)*)` |
| const item | `(const NAME [:TYPE] EXPR)` |
| let / assign | `(let NAME [:TYPE] EXPR)` / `(assign OP LVALUE EXPR)` — OP is the operator spelling (`+=`, `=` …) |
| out | `(out #f EXPR)` / `(out #t EXPR)` / `(out #t)` — flag is "newline" |
| control flow | `(if COND BLOCK [ELSE])` (ELSE is `(else …)`), `(while COND BLOCK)`, `(for [INIT] [COND] [STEP] BLOCK)`, `(return [EXPR])`, `(break)`, `(continue)`, `(block STMT*)` |
| literals | `(int VALUE :TYPE)`, `(float VALUE :f64)` (shortest round-trip, §5.5), `(str "ESCAPED" :str)`, `(char N :char)` (numeric), `(bool #t :bool)` |
| ident / unary / binary | `(ident NAME :TYPE)`, `(unary OP EXPR :TYPE)`, `(binary OP L R :TYPE)` |
| cast / call | `(cast EXPR :TOTYPE)`, `(call NAME ARG* :TYPE)` |
| index / field | `(index BASE IDX :TYPE)`, `(field BASE NAME :TYPE)` |
| aggregates / ref | `(array E* :TYPE)`, `(struct NAME (FIELD EXPR)* :TYPE)`, `(ref #f EXPR :&T)` / `(ref #t EXPR :&mut T)` |

## 6.5 Compiler CLI contract (`kitec`)

```
kitec [options] <input.kite>
  -o <file>       output executable        (default: a.out)
  --emit-tokens   print token stream (§6.4), exit
  --emit-ast      print post-parse AST (§6.4), exit
  --emit-tast     print post-sema typed AST, exit
  --emit-llvm     emit .ll text, no native build
  --emit-obj      emit .o, no link
  --check         semantics only; no output file
  --run           build to a temp file and execute it (stdin/stdout wired through)
  --arena-stats   stderr: arena bytes and node counts
  --version / --help
```

Exit codes per §5.7 (0/1/2). Pipeline: read → lex → parse → sema → lower (LLVM C API) → emit → link (host `cc` drives the linker in M1; direct `ld` is a permitted v0.2 optimization). **M1 implementation note:** the M1 reference build's `lower` writes textual LLVM IR through an internal deterministic writer (output byte-identical to the §7.5 fixture, with the host target triple embedded at build time) and drives `clang -x ir` for `-o`/`--run` native builds; the LLVM C API module builder replaces the textual writer in M2 per the architecture contract. **Determinism (normative):** given identical input file, compiler version, and target, every emitted artifact (`--emit-tokens`/`--emit-ast`/`--emit-tast`/`--emit-llvm`/binary) is byte-identical; `source_filename` is the input's basename; no timestamps, no absolute paths, no build-user data.

## 6.6 Editor integration (Monaco/Monarch)

The Monarch tokenizer in Appendix B is generated from Appendix A and MUST stay in sync: the token fixtures used for `--emit-tokens` tests double as the highlighting fixtures (same file, same spans). Categories (Monarch token types): `keyword`, `keyword.type` (the 8 type keywords), `number`, `number.float` (any float literal), `string` (string literals), `string.char` (char literals), `comment.line`, `comment.block`, `operator` (longest-match ordered: `>>= <<= += -= *= /= %= &= |= ^= == != <= >= && || << >> ->` then single-char `+ - * / % ! ~ & | ^ < > =`), `delimiter` (`. , ; : ( ) { } [ ]`), `identifier`. Ordering (Monarch is first-rule-wins, unlike the compiler lexer's maximal munch): keywords use `\b` boundaries so `letx` stays an identifier; the `number.float` rule precedes `number` so `3.14` is not split into `3` `.` `14`; keywords and numbers precede `identifier`. v0.1 ships no folding, indentation, or hovers — tokens only (P6).

---

# 7. Milestone 1 Acceptance — `out 5`

M1 compiler scope: **full lexer** (every token in Appendix A), **full parser** (the entire §4 grammar; constructs not yet type-checked/lowered fail with `E8001` naming the milestone), sema + lowering for exactly: `fn main() -> void`, local `let`, assignment statements (including compound assignment), literals `i32 i64 u64 f64 bool char str`, unary/binary arithmetic and casts on numeric literals and locals, `out`/`outln`, `return`. Everything else (`if`, `while`, `for`, calls, slices, structs, references, `const`, `break`, `continue`, user functions) is `E8001` in M1 and lands per §8.

## 7.1 Sample program — `tests/five.kite`

Exact file content (UTF-8, no BOM, 33 bytes including the single trailing newline — verified byte-for-byte by `scripts/verify_m1.py` against `tests/five.kite`):

```kite
fn main() -> void {
    out 5;
}
```

## 7.2 Expected tokens — `kitec --emit-tokens five.kite`

```
1:1 KW_FN fn
1:4 IDENT main
1:8 LPAREN (
1:9 RPAREN )
1:11 ARROW ->
1:14 KW_VOID void
1:19 LBRACE {
2:5 KW_OUT out
2:9 INT 5
2:10 SEMI ;
3:1 RBRACE }
4:1 EOF
```

## 7.3 Expected typed AST — `kitec --emit-tast five.kite`

```
(module
  (fn main :void
    (block
      (out #f (int 5 :i32)))))
```

## 7.4 Semantic checks performed (M1)

1. Exactly one `fn main` item; signature `() -> void` (E2004/E2005 otherwise).
2. `out`'s operand types to a printable primitive: `5` defaults to `i32` via §3.2 ladder (no context) — printable, no conversions applied.
3. Literal range check (`5` fits `i32`).
4. `main`'s body needs no `return` check (`void`).
5. No reserved identifiers, no diagnostics ⇒ exit code 0 for `--check`.

## 7.5 Expected LLVM IR — `kitec --emit-llvm five.kite`

`out 5;` lowers `i32 5` widened to `i64` (constant `sext` folded per M1 requirement — no instruction emitted for it) and calls `kite_out_i64`:

```llvm
; ModuleID = 'five.kite'
source_filename = "five.kite"
target datalayout = "<target>"
target triple = "<host-triple>"

declare void @kite_out_i64(i64)

define i32 @main() {
entry:
  call void @kite_out_i64(i64 5)
  ret i32 0
}
```

Acceptance compares the module **modulo the two `target` lines**; instruction sequence is byte-exact. M1 constant folding is mandatory: integer constant operands of `+ - *` unary `-` and widening `sext`/`zext` are folded (§6.5 determinism still holds — folding is a fixed algorithm).

## 7.6 Expected stdout and exit code

`kitec five.kite -o five && ./five`:

- **stdout:** exactly one byte: `5` (hex `35`) — **no trailing newline** (D02). stderr: empty. **Exit code:** 0.
- `kitec five.kite --run` behaves identically (stdout `5`, exit 0).
- The file `five.kite` is exactly **33 bytes** (`fn main() -> void {\n    out 5;\n}\n`: 20 + 11 + 2). The fixture test byte-compares `tests/five.kite`; the number is asserted in `scripts/verify_m1.py`, not hand-trusted.

## 7.7 Negative tests (M1)

| Input (delta from §7.1) | Expected |
|---|---|
| `out 5` (no `;`) | `five.kite:2:10: error[E1002]: expected ';' after statement, found '}'` + snippet + note |
| `€` in source | `E0001 invalid character '€' (U+20AC)` |
| file with only `fn foo() -> void { }` | `E2004: missing entry point 'main'` (at 1:1) |
| `if 1 { out 2; }` in body | `error[E8001]: 'if' statements land in Milestone M2` |

## 7.8 Acceptance checklist

- [ ] `--emit-tokens` output equals §7.2 byte-for-byte
- [ ] `--emit-tast` output equals §7.3 byte-for-byte
- [ ] `--emit-llvm` equals §7.5 modulo `target` lines
- [ ] `./five` writes `0x35` and exits 0; `--run` identical
- [ ] all four §7.7 cases produce exactly the listed diagnostic (format per §6.1)
- [ ] compile wall time of `five.kite` < 50 ms (§1.1 P5 budget)
- [ ] `--check` exits 0 with empty stderr
- [ ] no `malloc`/`free` outside the arena (`grep` in CI)
- [ ] Monarch fixtures (§6.6) highlight `five.kite` with: keyword, identifier, delimiter, number categories only

---

# 8. Milestone Roadmap

| | Scope (cumulative) | Acceptance anchor |
|---|---|---|
| **M1** | Full lexer + full parser (§2, §4); sema/lowering for main, `let`, literals, unary/binary arithmetic, casts, `out`/`outln`, `return` | §7: `out 5` |
| **M2** | `if`/`else`, `while`, `for`, `break`, `continue`; full `bool`/`char`; comparisons, logical ops; `const` locals; statement-level error recovery | a program computing Fibonacci with a loop, `outln`-formatted |
| **M3** | User functions, parameters, returns, recursion; references (`&`/`&mut`); slices + array literals, indexing, bounds checks; `len`; division/overflow checks; `read_*`/`eof` builtins | arena submission: read n, solve, print |
| **M4** | Structs: definitions, literals, field access, value-copy semantics; `&mut` through fields | point/segment geometry program |
| **M5** | Top-level `const` (const-eval, statics); `exit`; determinism & perf hardening (budgets §1.1); fuzz corpus; Monarch sync CI; `--arena-stats` polish | full spec conformance suite |

Each milestone ships its own fixture set under `tests/mN/`; the M1 fixtures are §7.2, §7.3, §7.5 and the §7.7 table.

---

# Appendix A — Token Table

| Kind(s) | Spelling | Category (Monarch) |
|---|---|---|
| `KW_LET`…`KW_MUT` | `let const fn struct if else while for break continue return out outln true false as mut` | `keyword` |
| `KW_VOID`…`KW_STR` | `void i32 i64 u64 f64 bool char str` | `keyword.type` |
| `INT` | `123`, `0xFFu64`, `0b1010`, `0o777`, `1_000i64` | `number` |
| `FLOAT` | `3.14`, `1e10`, `2f64`, `1_000.5e-3` | `number.float` |
| `STR` | `"hi\n"` | `string` |
| `CHAR` | `'A'`, `'\n'`, `'\x41'` | `string.char` |
| `IDENT` | §2.2 | `identifier` |
| `SHLEQ SHREQ PLUSEQ MINUSEQ STAREQ SLASHEQ PERCENTEQ AMPEQ PIPEEQ CARETEQ` | `<<= >>= += -= *= /= %= &= \|= ^=` | `operator` |
| `EQEQ BANGEQ LE GE AND_AND OR_OR SHL SHR ARROW` | `== != <= >= && \|\| << >> ->` | `operator` |
| `PLUS MINUS STAR SLASH PERCENT AMP PIPE CARET TILDE BANG ASSIGN LT GT` | `+ - * / % & \| ^ ~ ! = < >` | `operator` |
| `DOT COMMA SEMI COLON` | `. , ; :` | `delimiter` |
| `LPAREN RPAREN LBRACE RBRACE LBRACKET RBRACKET` | `( ) { } [ ]` | `delimiter` |
| `EOF` | — | — |

Lexing order note: comments and whitespace skip first; then the 3-char operators, then 2-char, then single-char; then literals; keywords before identifiers (same spelling, longest/class win). No two rules produce the same spelling for the same input position.

# Appendix B — Monarch definition (`tools/kite.monarch.json`)

```json
{
  "displayName": "Kite",
  "name": "kite",
  "ignoreCase": false,
  "brackets": [
    { "open": "(", "close": ")", "token": "delimiter.parenthesis" },
    { "open": "{", "close": "}", "token": "delimiter.curly" },
    { "open": "[", "close": "]", "token": "delimiter.square" }
  ],
  "autoClosingPairs": [
    { "open": "(", "close": ")" },
    { "open": "{", "close": "}" },
    { "open": "[", "close": "]" },
    { "open": "\"", "close": "\"", "notIn": ["string"] },
    { "open": "'", "close": "'", "notIn": ["string", "comment"] }
  ],
  "surroundingPairs": [
    { "open": "(", "close": ")" },
    { "open": "{", "close": "}" },
    { "open": "[", "close": "]" },
    { "open": "\"", "close": "\"" },
    { "open": "'", "close": "'" }
  ],
  "tokenizer": {
    "root": [
      ["//.*$", "comment.line"],
      ["/\\*", "comment.block", "@blockComment"],
      ["\"", "string", "@dstring"],
      ["'", "string.char", "@cchar"],
      ["(?:\\d[\\d_]*\\.[\\d_][\\d_]*(?:[eE][+-]?\\d[\\d_]*)?|\\d[\\d_]*[eE][+-]?\\d[\\d_]*)(?:f64)?|\\d[\\d_]*f64", "number.float"],
      ["(?:0[xX][0-9a-fA-F_]+|0[bB][01_]+|0[oO][0-7_]+|\\d[\\d_]*)(?:i32|i64|u64)?", "number"],
      ["\\b(?:void|i32|i64|u64|f64|bool|char|str)\\b", "keyword.type"],
      ["\\b(?:let|const|fn|struct|if|else|while|for|break|continue|return|out|outln|true|false|as|mut)\\b", "keyword"],
      [">>=|<<=|\\+=|-=|\\*=|/=|%=|&=|\\|=|\\^=|==|!=|<=|>=|&&|\\|\\||<<|>>|->", "operator"],
      ["[+\\-*/%!~&|^<>=]", "operator"],
      ["[.,;:(){}\\[\\]]", "delimiter"],
      ["[a-zA-Z_][a-zA-Z0-9_]*", "identifier"]
    ],
    "blockComment": [
      ["\\*/", "comment.block", "@pop"],
      ["[^*/]+", "comment.block"],
      [".", "comment.block"]
    ],
    "dstring": [
      ["(?:\\\\u\\{[0-9a-fA-F]{1,6}\\}|\\\\x[0-9a-fA-F]{2}|\\\\[ntr0\\\\'\"])", "string.escape"],
      ["[^\"\\\\]+", "string"],
      ["\"", "string", "@pop"]
    ],
    "cchar": [
      ["(?:\\\\u\\{[0-9a-fA-F]{1,6}\\}|\\\\x[0-9a-fA-F]{2}|\\\\[ntr0\\\\'\"])", "string.escape"],
      ["[^'\\\\]", "string.char"],
      ["'", "string.char", "@pop"]
    ]
  }
}
```

# Appendix C — Consolidated EBNF (`kite-grammar.ebnf`)

The grammar of §3.11 and §4, verbatim, in one file — shipped as `kite-grammar.ebnf` (identical content, no § references):

```ebnf
(* Kite v0.1 — consolidated grammar. Terminals in quotes. x* x+ x? ( ) | as per spec §0.2. *)

module       ::= item+ EOF
item         ::= fn_def | struct_def | const_decl

fn_def       ::= "fn" IDENT "(" param_list? ")" "->" type block
param_list   ::= param ( "," param )* ","?
param        ::= IDENT ":" type
struct_def   ::= "struct" IDENT "{" field_list? "}"
field_list   ::= field ( "," field )* ","?
field        ::= IDENT ":" type
const_decl   ::= "const" IDENT ( ":" type )? "=" const_expr ";"

type         ::= "void" | "i32" | "i64" | "u64" | "f64" | "bool" | "char" | "str"
               | slice_type | ref_type | IDENT
slice_type   ::= "[" "]" type
ref_type     ::= "&" type | "&" "mut" type

block        ::= "{" statement* "}"
statement    ::= let_stmt | const_stmt | assign_stmt | out_stmt
               | if_stmt | while_stmt | for_stmt
               | return_stmt | break_stmt | continue_stmt
               | block | call_stmt
let_stmt     ::= let_init ";"
let_init     ::= "let" IDENT ( ":" type )? "=" expression
const_stmt   ::= "const" IDENT ( ":" type )? "=" const_expr ";"
assign_stmt  ::= assignment ";"
assignment   ::= lvalue assign_op expression
assign_op    ::= "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "<<=" | ">>=" | "&=" | "|=" | "^="
out_stmt     ::= "out" expression ";" | "outln" expression? ";"
if_stmt      ::= "if" expression block ( "else" ( if_stmt | block ) )?
while_stmt   ::= "while" expression block
for_stmt     ::= "for" "(" for_init? ";" expression? ";" for_step? ")" block
for_init     ::= let_init | expression
for_step     ::= assignment | expression
return_stmt  ::= "return" expression? ";"
break_stmt   ::= "break" ";"
continue_stmt::= "continue" ";"
call_stmt    ::= call_expression ";"

expression   ::= logical_or
logical_or   ::= logical_and ( "||" logical_and )*
logical_and  ::= equality ( "&&" equality )*
equality     ::= comparison ( ( "==" | "!=" ) comparison )*
comparison   ::= bit_or ( ( "<" | "<=" | ">" | ">=" ) bit_or )*
bit_or       ::= bit_xor ( "|" bit_xor )*
bit_xor      ::= bit_and ( "^" bit_and )*
bit_and      ::= shift ( "&" shift )*
shift        ::= additive ( ( "<<" | ">>" ) additive )*
additive     ::= multiplicative ( ( "+" | "-" ) multiplicative )*
multiplicative ::= cast ( ( "*" | "/" | "%" ) cast )*
cast         ::= unary ( "as" type )*
unary        ::= ( "-" | "!" | "~" | "*" | "&" | "&" "mut" ) unary | postfix
postfix      ::= primary postfix_op*
postfix_op   ::= "(" arg_list? ")" | "[" expression "]" | "." IDENT
primary      ::= INT | FLOAT | STRING | CHAR_LITERAL | "true" | "false"
               | "(" expression ")" | array_literal | struct_literal | IDENT
arg_list     ::= expression ( "," expression )* ","?
array_literal::= "[" ( expression ( "," expression )* ","? )? "]"
struct_literal ::= IDENT "{" ( field_init ( "," field_init )* ","? )? "}"
field_init   ::= IDENT ":" expression
call_expression ::= IDENT "(" arg_list? ")"
lvalue       ::= "*" lvalue | lvalue_base
lvalue_base  ::= IDENT | lvalue_base ( "[" expression "]" | "." IDENT )

(* const_expr: the expression grammar restricted per spec §4.4 note: literals,
   unary - ~ !, binary operators, references to earlier consts, and
   array/struct literals of const_exprs. Calls (incl. I/O builtins), 'let'
   locals, borrows, indexing, and field access are rejected with E4001. *)
const_expr   ::= expression
```

# Appendix D — Decision Log

| ID | Decision | Default chosen | Why / alternative rejected | § |
|---|---|---|---|---|
| D01 | Termination | semicolons required; newlines insignificant | deterministic LL(1) parse; ASI rejected (line-sensitivity, corner cases) | 2.8 |
| D02 | Print | `out e;` no newline; `outln e;` newline; bare `outln;` | byte-exact output for judges; auto-newline rejected as magic | 4.3 |
| D03 | Entry point | `fn main() -> void`, required | trivial item grammar; Java-familiar; top-level statements deferred | 4.2 |
| D04 | Mutability | `let` mutable by default; `const` immutable + const-eval'd | arena code mutates accumulators; Java `final` model; Rust `mut` default-immutable rejected for v0.1 friction | 5.1 |
| D05 | Assignment | statement, not expression | kills `=`/`==` and `a=b=c` classes; simplifies grammar | 4.5 |
| D06 | Bodies | braces required for `if`/`while`/`for` bodies | dangling-else and Apple-goto-fail bug classes eliminated | 4.3 |
| D07 | Inc/compound | no `++`/`--`; `+=` family yes (incl. bitwise) | pre/post value semantics confuse; compound covers all uses; compound does not implicitly narrow (unlike Java) | 4.4, 3.3 |
| D08 | Bitwise vs comparison | bitwise tighter than relational/equality (Rust-style; deviates from Java/C) | `a & mask == 0` bug class eliminated | 4.5 |
| D09 | Block comments | do not nest | simpler lexer; C/Java habit; revisit with doc comments | 2.5 |
| D10 | Pointers/references | no raw pointers; `&T`/`&mut T` param-only borrows; aliasing `&mut` permitted (safe, non-exclusive) | safe by construction without a borrow checker; raw pointers rejected (UB class) | 3.10 |
| D11 | Deallocation | none — allocations live for the process | competitive lifetime; deletes UAF/double-free; visible allocations (P3) | 5.4 |
| D12 | Checks | bounds + div-by-zero + signed-div-overflow always checked (`R####`) | zero UB (P2); `--no-bounds-check` deferred to v0.2 | 3.7, 3.5 |
| D13 | Integer overflow | wrap (two's complement) | Java parity; free codegen; deliberate wraps are a real arena idiom; trap mode deferred | 3.5 |
| D14 | Shifts | amount masked to operand width (Java) | defined + native on x86; C UB avoided | 3.5 |
| D15 | Float→int cast | round toward zero, saturating, NaN→0 (Java) | total and deterministic; LLVM `fptosi` poison avoided | 3.4 |
| D16 | `char`/`str` | `char` = unsigned byte; `str` = UTF-8 byte view; indexing yields bytes; no Unicode ops | comp-programming reality: bytes in/out; Unicode ops deferred | 3.6 |
| D17 | Lengths/indices | `len(): i64`; indices any integer, negative = `R0201` | signed-default language (Java parity); no mixed-sign comparisons in loops | 3.7 |
| D18 | Ternary | none in v0.1 | if/else suffices; if-expressions are the v0.2 candidate | 4.4 |
| D19 | Trailing commas | allowed in every comma list | diff-friendly; Rust parity | 4.4 |
| D20 | Arrays | slices `[]T` only; no `[T; N]` | one array story (heap slice or static const literal); fixed arrays deferred | 3.7 |
| D21 | Struct literal | restricted in condition heads (must parenthesize) | removes the only LL(1) conflict | 4.6 |
| D22 | Expr statements | must be calls | removes silent no-op statements (`sum + x;`) | 4.3 |
| D23 | Conversions | implicit: `i32→i64`, `i32/i64→f64` (Java-style, in all value positions); `u64` mixes never implicit | value-preserving-in-the-Java-sense; unsigned always explicit | 3.3 |
| D24 | Overloading | none; unique names; builtins + `main` reserved | deterministic resolution; trivial interop | 3.9 |
| D25 | Shadowing | inner scopes may (with type change); same scope is `E2001` | arena idiom; Java's total ban rejected | 5.1 |
| D26 | Float suffix | `f64` only, spelled out; no bare `f` | unambiguous, greppable | 2.4 |
| D27 | `for` | C-style, parens, all clauses optional; init is `let` or expression (not assignment) | Java fingers; matches D05 (assignments aren't expressions) | 4.3 |
| D28 | Strings | no concatenation, no implicit adjacent-literal concat | `+` needs allocation semantics decisions; deferred to v0.2 | 2.4 |

**§OQ resolution record (2026-12-25).** The five open questions of §OQ were resolved with their defaults: D02 (`out`/`outln` newline split), D04 (`let` mutable by default), D13 (wrap on overflow), D03 (`fn main() -> void` mandatory), and the full M3 `read_*` builtin set. Editorial reconciliations folded into the locked text at the same time: `E0013` re-scoped to "reserved identifier" with float-overflow moved to `E0014`; `E0006` wording extended to char-literal content; `\u{...}` explicitly restricted to string literals (§2.4.4); `^=` added to the Appendix A compound-assignment spellings; `const_expr` rejection rules made explicit (`E4001`, §4.4 + Appendix C); the `primary` production deduplicated (`&`/`&mut` live only in `unary`, lvalue enforced by the checker); §5.5 char ABI asymmetry documented; §5.6 and §6.5 M1 notes added (main emitted directly per §7.5; textual IR writer + `clang -x ir` in the M1 build); assignment statements added to the M1 scope (§7). Status: **LOCKED for v0.1 M1.**

# OQ. Open Questions Checklist — RESOLVED

All five items below were resolved on **2026-12-25**, each taking the default. The spec is locked for the M1 baseline; further changes require a version bump (§0.1).

1. **`out`/`outln` newline policy (D02).** ✔ **Resolved — default confirmed:** `out` never appends a newline; `outln` appends one; bare `outln;` prints a newline only.
2. **Mutability default (D04).** ✔ **Resolved — default confirmed:** `let` is mutable by default; `const` is the immutable, const-evaluated form.
3. **Integer overflow (D13).** ✔ **Resolved — default confirmed:** `+ - *` wrap silently (two's complement, Java semantics); a `--overflow-checks` flag stays a v0.2 candidate.
4. **Entry point (D03).** ✔ **Resolved — default confirmed:** `fn main() -> void` is the mandatory entry point; top-level statements remain out of scope for v0.1.
5. **Input builtins scope (§5.5).** ✔ **Resolved — default confirmed:** the full set `read_i64 read_u64 read_f64 read_char read_str read_line eof` ships in Milestone M3.

With the five defaults locked, the M1 compiler work (§7, §8) proceeds without further sign-off; deviations from this document during implementation are bugs, not decisions.
