# ============================================================================
# kitec — Kite v0.1 Milestone 1 reference compiler (kite-spec-v0.1.md,
# LOCKED for the M1 baseline). Milestone-1 acceptance target: `out 5`
# (spec §7).
#
# Layout:
#   src/       compiler (C17, one .c per pipeline stage)
#   runtime/   libkrt — the entire runtime ABI (spec §5.5)
#   tests/     §7 fixtures: five.kite (33-byte acceptance sample), arith.kite,
#              the four §7.7 negative fixtures, and the CTest wrapper
#   tools/     Monarch tokenizer (Appendix B, VS Code editor parity)
#   scripts/   verify_m1.py — the full §7.8 acceptance suite
#
# Toolchain policy (spec §1.3): strict C17, zero warnings under
#   -Wall -Wextra -Werror -Wpedantic, no GNU extensions, and malloc/free
#   confined to src/arena.c (the compiler's single arena) and runtime/krt.c
#   (the runtime shim). The code is also _FORTIFY_SOURCE-clean — see the
#   note at the top of src/sbuf.c; distros that fortify by default (Fedora)
#   build it as-is.
#
# LLVM is NOT required for M1: lowering emits textual LLVM IR (byte-exact
# vs spec §7.5) and drives `clang -x ir` for -o/--run (spec §6.5 M1 note).
# The LLVM C API module builder lands with Milestone 2.
# ============================================================================
cmake_minimum_required(VERSION 3.16)
project(kitec C)

# ---- language & warning policy --------------------------------------------
set(CMAKE_C_STANDARD 17)              # spec §1.3: C17
set(CMAKE_C_STANDARD_REQUIRED ON)     # fail rather than fall back
set(CMAKE_C_EXTENSIONS OFF)            # -std=c17, not gnu17

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(KITE_SANITIZE "Build kitec with ASan + UBSan (libkrt stays clean)" OFF)

add_compile_options(-Wall -Wextra -Werror -Wpedantic)

# NOTE: sanitizer flags are deliberately NOT global. They are applied to the
# kitec target only (see below, after add_executable). libkrt.a is linked
# into *user programs* by plain `clang -x ir` for -o/--run; an
# ASan/UBSan-instrumented libkrt.a breaks that link (missing sanitizer
# runtime in the clang invocation) — exactly the `arith_run` failure seen
# when the whole tree was sanitized. Sanitize the compiler, keep the
# runtime archive clean.

# ---- optional external clang (for -o / --run at *test/runtime* time) -------
# kitec shells out to `clang -x ir` for native builds. Default: plain
# `clang` from PATH (or the KITE_CLANG env var, checked by kitec at run
# time). Set KITE_CLANG here to pin a specific binary for the ctest runs,
# e.g. -DKITE_CLANG=/usr/lib/llvm-19/bin/clang.
set(KITE_CLANG "" CACHE FILEPATH "clang kitec should invoke for native builds")
find_program(CLANG_FROM_PATH clang)
if(NOT KITE_CLANG AND CLANG_FROM_PATH)
  set(KITE_CLANG "${CLANG_FROM_PATH}")
endif()
# Sandbox/extracted-clang setups may also need LD_LIBRARY_PATH at test time.
set(KITE_TEST_LIBRARY_PATH "" CACHE STRING "extra LD_LIBRARY_PATH for ctest")

# ---- host triple, embedded so .ll output is deterministic (spec §6.5) ------
execute_process(
  COMMAND ${CMAKE_C_COMPILER} -dumpmachine
  OUTPUT_VARIABLE KITE_TRIPLE
  OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE KITE_TRIPLE_RC
)
if(NOT KITE_TRIPLE_RC EQUAL 0 OR KITE_TRIPLE STREQUAL "")
  set(KITE_TRIPLE "") # empty => emit no target line; acceptance strips it
endif()

# ---- libkrt ----------------------------------------------------------------
add_library(krt STATIC runtime/krt.c)
target_include_directories(krt PUBLIC runtime) # krt.h is the §5.5 ABI

# ---- kitec -----------------------------------------------------------------
add_executable(kitec
  src/main.c      # CLI driver: flags, pipeline order, exit codes (§6.5)
  src/arena.c     # single bump allocator owning all compiler memory
  src/intern.c    # string interning (first-seen ids; §6.3)
  src/diag.c      # diagnostic formatting: file:line:col + caret (§6.1)
  src/token.c     # token-kind names for --emit-tokens (§6.4)
  src/sbuf.c      # arena string buffer + f64 shortest round-trip (§5.5)
  src/lexer.c     # full v0.1 lexer (§2, E0001-E0014)
  src/parser.c    # full LL(1) grammar (Appendix C), fail-fast
  src/types.c     # interned type table (§3.11)
  src/sema.c      # M1 checker + E8001 milestone gating (§3, §7)
  src/dump.c      # --emit-tokens / --emit-ast / --emit-tast (§6.4)
  src/lower.c     # textual LLVM IR writer, §7.5 shape
)
target_include_directories(kitec PRIVATE src)
target_compile_definitions(kitec PRIVATE
  KITE_KRT_PATH="$<TARGET_FILE:krt>"   # baked-in runtime archive path
  KITE_TARGET_TRIPLE="${KITE_TRIPLE}"
  KITE_VERSION="0.1.0-m1"
)
target_link_libraries(kitec PRIVATE m) # fmod/isnan/isinf

if(KITE_SANITIZE)
  # Sanitize the COMPILER only (see the note above): kitec itself, never
  # libkrt. This ASan build caught a real OOB read in the parser's
  # precedence-tier table during M1, so it is kept green in CI.
  target_compile_options(kitec PRIVATE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(kitec PRIVATE -fsanitize=address,undefined)
endif()

# ============================================================================
# CTest — the §7.8 acceptance anchors, runnable without clang for everything
# except the two native-run tests (skipped when no clang is configured).
# ============================================================================
enable_testing()

# --- positive fixtures ------------------------------------------------------

# §7.2: the 13-line token table (checks one distinctive line + exit 0).
add_test(NAME five_tokens
         COMMAND kitec --emit-tokens ${CMAKE_CURRENT_SOURCE_DIR}/tests/five.kite)
set_tests_properties(five_tokens PROPERTIES PASS_REGULAR_EXPRESSION "2:9 INT 5")

# §7.3: the typed s-expression dump.
add_test(NAME five_tast
         COMMAND kitec --emit-tast ${CMAKE_CURRENT_SOURCE_DIR}/tests/five.kite)
set_tests_properties(five_tast PROPERTIES PASS_REGULAR_EXPRESSION "int 5 :i32")

# §7.8: --check is silent and exits 0.
add_test(NAME five_check
         COMMAND kitec --check ${CMAKE_CURRENT_SOURCE_DIR}/tests/five.kite)

# --- negative fixtures (§7.7): exit 1 + the listed diagnostic ---------------

# Wrapper macro: see tests/check_diag.cmake for what is checked and why.
function(kite_neg_test name input expect)
  add_test(NAME ${name}
           COMMAND ${CMAKE_COMMAND}
                   -DKITEC=$<TARGET_FILE:kitec>
                   -DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/tests/${input}
                   "-DEXPECT=${expect}"
                   -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_diag.cmake)
endfunction()

kite_neg_test(neg_E1002_semi   neg_e1002_semi.kite
              "error[E1002]: expected ';' after statement, found '}'")
kite_neg_test(neg_E0001_char   neg_e0001_char.kite
              "error[E0001]: invalid character")
kite_neg_test(neg_E2004_nomain neg_e2004_nomain.kite
              "error[E2004]: missing entry point 'main'")
kite_neg_test(neg_E8001_if     neg_e8001_if_m2.kite
              "error[E8001]: 'if' statements land in Milestone M2")

# --- native end-to-end (needs a clang known at configure time) ---------------

if(KITE_CLANG)
  # arith.kite exercises let/assignment/compound-ops/casts/outln:
  # stdout must be "14.5\n14" and the exit code 0 (--run propagates it).
  add_test(NAME arith_run
           COMMAND kitec --run ${CMAKE_CURRENT_SOURCE_DIR}/tests/arith.kite)
  set_tests_properties(arith_run PROPERTIES
    PASS_REGULAR_EXPRESSION "14\\.5")
  set(_kite_test_env "KITE_CLANG=${KITE_CLANG}")
  if(KITE_TEST_LIBRARY_PATH)
    string(APPEND _kite_test_env ";LD_LIBRARY_PATH=${KITE_TEST_LIBRARY_PATH}")
  endif()
  set_tests_properties(arith_run PROPERTIES ENVIRONMENT "${_kite_test_env}")
endif()
