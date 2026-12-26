# Kite v0.1 — Milestone M1 (baseline release)

**Kite** is a small, deterministic, milestone-gated systems language built for the
**Syntaxo** programming arena under **Serqux Studios**. The v0.1 language is frozen
in [`kite-spec-v0.1.md`](kite-spec-v0.1.md) (**LOCKED**); the compiler (`kitec`) and
runtime (`libkrt.a`) are implemented in strict C17 and built milestone by milestone.

This is the **M1 baseline**: full lexer, full parser (the entire §4 grammar), and
semantics + lowering for exactly — `fn main() -> void`, local `let`, assignments
(including compound `+=` … `^=`), literals for `i32 i64 u64 f64 bool char str`,
unary/binary arithmetic and casts on literals and locals, `out`/`outln`, and `return`.
The acceptance anchor is `out 5` (spec §7). **Everything else parses but is gated
behind `error[E8001]`** naming its target milestone (M2–M5) — you get a clear
"this lands in Milestone M2" message, never a confusing parse error.

```
fn main() -> void {
    out 5;
}
```

Verified on **Fedora 45** with **GCC 16.2.1** and **Clang 23.1.8**:
`python3 scripts/verify_m1.py` passes all 108 checks (Release `-Werror`, ASan/UBSan,
§7.2/§7.3/§7.5 dump fixtures, §7.7 negatives, Monarch probes, malloc/free hygiene),
and `ctest` passes **8/8 on a clean non-sanitized build** (including the native
`arith_run` end-to-end test).

## 1. Repository layout

| Path | Contents |
|---|---|
| `kite-spec-v0.1.md` | the locked, normative language spec (§ references throughout this repo point at it) |
| `kite-grammar.ebnf` | the §4 grammar, consolidated (extracted from Appendix C) |
| `src/` | the compiler: `arena` `intern` `diag` `token` `sbuf` `lexer` `parser` `types` `sema` `dump` `lower` `main` |
| `runtime/` | `libkrt` — the entire runtime ABI (§5.5); `krt.h` is the contract, `krt.c` the implementation |
| `tests/` | §7 fixtures: `five.kite` (33-byte acceptance sample), `arith.kite`, the four §7.7 negatives, `check_diag.cmake` (CTest wrapper) |
| `tools/kite.monarch.json` | the Monarch tokenizer (Appendix B; VS Code/editor parity) |
| `scripts/verify_m1.py` | the full §7.8 verification suite (108 checks) |
| `docs/` | engineering & milestone report and the syntax & language guide (PDF) |
| `CMakeLists.txt`, `README.md`, `CONTRIBUTING.md`, `.gitignore` | build + project meta |

## 2. Prerequisites

Fedora / any modern Linux:

```sh
sudo dnf install cmake gcc clang libasan libubsan python3
```

| Dependency | Why |
|---|---|
| `cmake` ≥ 3.16 | build system (the verify script also works with a pip-installed cmake) |
| `gcc` (≥ 12; verified with 16.2.1) or `clang` | building `kitec` in strict C17 |
| `clang` (verified with 23.1.8) | **only for `-o` / `--run`**: `kitec` emits textual LLVM IR and pipes it through `clang -x ir`. LLVM dev headers are *not* needed in M1 |
| `libasan`, `libubsan` | the `-DKITE_SANITIZE=ON` build of the compiler itself |
| `python3` | `scripts/verify_m1.py` |

If `clang` is not on `PATH`, point `kitec` at it with the environment override:

```sh
KITE_CLANG=/usr/lib64/llvm23/bin/clang kitec --run prog.kite
```

(`KITE_CLANG` is checked at run time; `-DKITE_CLANG=...` at configure time pins it
for the ctest runs instead.)

## 3. Build & run

```sh
# 1) clean non-sanitized release build — use this for ctest (8/8 incl. arith_run)
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j
ctest --test-dir build-release --output-on-failure          # 8/8

# 2) sanitizer build of the COMPILER (kitec only; libkrt stays clean — see §5)
cmake -S . -B build-asan -DKITE_SANITIZE=ON
cmake --build build-asan -j

# 3) run a program
build-release/kitec --run tests/five.kite       # prints 5, exit 0
build-release/kitec tests/arith.kite -o arith && ./arith
```

`kitec` CLI: `-o <file>` native executable · `--emit-tokens` / `--emit-ast` /
`--emit-tast` / `--emit-llvm` machine-checked dumps · `--check` semantics only ·
`--run` build-to-temp + execute (propagates the program's exit code) ·
`--version` / `--help`. Exit codes: `0` ok, `1` compilation errors, `2` usage/IO.

### Full verification

```sh
python3 scripts/verify_m1.py
```

builds Release + ASan/UBSan configurations and runs all 108 checks: spec/companion
integrity, §7.2/§7.3/§7.5 byte-exact fixtures, native `out 5`, the four §7.7
negatives, the 50 ms compile budget, the ~45-program semantic battery, and the
ownership grep. Out-of-tree knobs: `KITE_ROOT`, `KITE_BUILD`, `KITE_BUILD_ASAN`,
`KITE_CLANG` (see the script header).

### Memory ownership check (spec §1.3)

`malloc`/`free`/`calloc`/`realloc` are confined to `src/arena.c` (the single
compiler arena) and `runtime/krt.c` (the runtime shim):

```sh
grep -rn -E "malloc\(|free\(|calloc\(|realloc\(" src/ | grep -v arena.c   # → empty
```

## 4. Verification results (M1 baseline)

| Check | Result |
|---|---|
| `scripts/verify_m1.py` | **108/108** (Fedora 45, GCC 16.2.1, Clang 23.1.8) |
| `ctest` clean release build | **8/8** incl. native `arith_run` |
| `ctest` ASan/UBSan build | **8/8** incl. `arith_run` (libkrt is never sanitized — see §5) |
| Explicit `_FORTIFY_SOURCE` build (`-O2 -D_FORTIFY_SOURCE=2`) | clean under `-Werror` |
| Per-file fortify sweep (`-Wformat-truncation=2 -Wformat-overflow=2 -D_FORTIFY_SOURCE=3 -O2`) | every TU clean |
| `five.kite` compile wall time | max 0.5 ms (budget: 50 ms) |

## 5. Known caveats & troubleshooting

* **`libkrt` + ASan linking (fixed in this release).** `libkrt.a` is linked into
  *user programs* by plain `clang -x ir`; an ASan-instrumented archive breaks that
  link (missing sanitizer runtime) — historically this made `arith_run` fail from a
  `-DKITE_SANITIZE=ON` build. Sanitizer flags now target the `kitec` executable
  only, so ctest passes 8/8 from **any** build tree. If you check out an older
  revision, keep using a non-sanitized build for native runs.
* **Use separate build directories.** The verify script's default build dir is
  `build/kitec`; don't point your own `cmake -B` at the same path — a stale or
  half-configured directory can fail configure with cryptic errors. Convention:
  `build-release` / `build-asan` (or the defaults `build/kitec` / `build/kitec-asan`,
  which the script cleans itself). If a configure ever fails oddly, `rm -rf` the
  build dir and retry.
* **GCC 16 `_FORTIFY_SOURCE` / `-Werror`.** Fedora's GCC defines `_FORTIFY_SOURCE`
  by default when optimizing, and fortified `snprintf` rejects destinations it
  cannot prove non-null (`error: null destination pointer
  [-Werror=format-truncation=]`); Debian-class toolchains don't fortify by default,
  so the same source passed CI and failed locally. This release is fortify-clean
  end to end: `src/sbuf.c` (guarded contracts + stack staging, no
  `vsnprintf(NULL, 0, …)` probe), `src/dump.c` (arena-backed `join_close` replaces
  the fixed `snprintf(")%s")` stack trails), and guards in `src/lower.c`,
  `src/main.c`, `src/parser.c`. To reproduce the check on any distro:
  `cmake -S . -B build-fortify -DCMAKE_C_FLAGS="-O2 -D_FORTIFY_SOURCE=2"`.
* **`-o`/`--run` need `clang`** (or `KITE_CLANG`). `--emit-llvm` dumps the textual
  IR without invoking clang, so all compile-time checks run clang-free.
* **`KITE_KRT_PATH` is baked at configure time** — moving or renaming a build tree
  requires reconfiguring.
* **M1 rejects, by design:** everything gated behind `E8001` (`if`, `while`, `for`,
  `break`/`continue`, calls, slices, structs, borrows, top-level `const`), multiple
  diagnostics per run (fail-fast, one error), and error recovery beyond a single
  diagnostic (statement-boundary recovery lands in M2).

## 6. Roadmap to M2

M2 adds `if`/`else`, `while`, `for`, `break`/`continue`, comparisons and logical
operators, full `bool`/`char` use, `const` locals, and statement-level error
recovery — anchored by a loop-computed, `outln`-formatted Fibonacci program. The
full milestone table (M2–M5: user functions & borrows, slices & input; structs;
const-eval & hardening) is spec §8. See also the engineering report in
[`docs/`](docs/) for the M1 architecture deep-dive, and
[`CONTRIBUTING.md`](CONTRIBUTING.md) before opening a PR.
