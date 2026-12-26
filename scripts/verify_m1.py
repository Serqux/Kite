#!/usr/bin/env python3
"""
verify_m1.py — single entry point for Kite v0.1 Milestone-1 verification.

Run from the repository root (the tree with kite-spec-v0.1.md, src/, tests/,
tools/, scripts/):

    python3 scripts/verify_m1.py

Sections:
 1. Spec/companion integrity (LOCKED state, Appendix A/B/D, Monarch probes,
    grammar file, five.kite 33 bytes, §2.4.4 \\u rule).
 2. Build: cmake Release + ASan/UBSan configurations of the repo's src/.
 3. Spec §7.8 acceptance: --emit-tokens / --emit-tast / --emit-llvm fixtures,
    native run (stdout '5', exit 0), --run parity, negative tests, --check,
    the 50 ms budget, and the malloc/free hygiene grep.
 4. Semantic battery: arithmetic, division checks (R0101/R0102), shifts,
    casts (incl. saturation), contextual literal typing, compound
    assignment, wrap (D13), and representative E-code diagnostics.

Environment knobs (all optional; defaults verify the tree this script
lives in, out-of-tree builds under <repo>/build*):
    KITE_ROOT         tree to verify (default: the script's parent's parent)
    KITE_BUILD        Release build dir    (default: $KITE_ROOT/build/kitec)
    KITE_BUILD_ASAN   sanitizer build dir  (default: $KITE_ROOT/build/kitec-asan)
    KITE_CLANG        clang for -o/--run    (default: PATH, or the dist
    KITE_CLANG_DIST   ...                    extraction below when it exists)
"""

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

# ------------------------------------------------------------------ layout
# The script lives in <repo>/scripts/, so the repo root is one level up
# unless KITE_ROOT overrides it (e.g. verifying an out-of-tree copy).
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.environ.get("KITE_ROOT") or os.path.dirname(HERE)

SPEC = f"{ROOT}/kite-spec-v0.1.md"
FIVE = f"{ROOT}/tests/five.kite"
MONARCH = f"{ROOT}/tools/kite.monarch.json"
GRAMMAR = f"{ROOT}/kite-grammar.ebnf"
PROJECT = ROOT  # the CMake project is the repo root itself
BUILD = os.environ.get("KITE_BUILD") or f"{ROOT}/build/kitec"
BUILD_ASAN = os.environ.get("KITE_BUILD_ASAN") or f"{ROOT}/build/kitec-asan"

# Sandbox helper: a clang extracted next to the workspace, used only when it
# exists (ignored everywhere else); KITE_CLANG always wins.
CLANG_DIST = os.environ.get("KITE_CLANG_DIST") or \
    "/home/z/my-project/build/clang-dist/usr/lib/llvm-19/bin/clang"

failures = []


def check(cond, label):
    print(f"[{'ok ' if cond else 'FAIL'}] {label}")
    if not cond:
        failures.append(label)
    return cond


# ------------------------------------------------------------- env plumbing

def find_cmake():
    p = shutil.which("cmake")
    if p:
        return p
    # pip-installed cmake (e.g. a bare sandbox) lives in the venv bin dir
    return shutil.which("cmake", path=f"{os.path.expanduser('~')}/.venv/bin")


def clang_env():
    """Env for native builds: KITE_CLANG / PATH clang / sandbox extraction."""
    env = dict(os.environ)
    if os.environ.get("KITE_CLANG"):
        env.setdefault("KITE_CLANG", os.environ["KITE_CLANG"])
        return env
    if os.path.exists(CLANG_DIST):
        d = os.path.dirname(CLANG_DIST)  # .../usr/lib/llvm-19/bin
        env["KITE_CLANG"] = CLANG_DIST
        env["LD_LIBRARY_PATH"] = (
            f"{d}/../lib:"                              # llvm-19/lib
            f"{d}/../../../lib/x86_64-linux-gnu:"       # usr/lib/x86_64-linux-gnu
            + env.get("LD_LIBRARY_PATH", ""))
        return env
    env.setdefault("KITE_CLANG", "clang")
    return env


def run_kitec(args, timeout=120):
    return subprocess.run([f"{BUILD}/kitec"] + args, capture_output=True,
                          timeout=timeout, env=clang_env())


def kite_run(src, timeout=120):
    """Compile & run a Kite source string natively; (stdout, stderr, code)."""
    with tempfile.NamedTemporaryFile("w", suffix=".kite", delete=False) as f:
        f.write(src)
        path = f.name
    try:
        r = run_kitec(["--run", path], timeout=timeout)
        return r.stdout, r.stderr, r.returncode
    finally:
        os.unlink(path)


# ============================================= 1. spec & companion integrity

spec_text = open(SPEC, encoding="utf-8").read()

src_bytes = open(FIVE, "rb").read()
check(src_bytes == b"fn main() -> void {\n    out 5;\n}\n" and len(src_bytes) == 33,
      f"five.kite byte-exact ({len(src_bytes)} bytes; spec says 33)")

check("LOCKED — v0.1 Milestone-1 baseline" in spec_text, "spec status is LOCKED")
check("Draft for team review" not in spec_text, "draft status removed")
check("E0014 float literal out of range" in spec_text, "E0014 in registry (float overflow)")
check(r"\|= ^=" in spec_text, "Appendix A compound row contains ^=")
oq = re.search(r"# OQ\. Open Questions Checklist.*$", spec_text, re.S).group(0)
check(len(re.findall(r"^\d+\. \*\*", oq, re.M)) == 5 and "RESOLVED" in oq,
      "§OQ resolved with all five items")

gtext = open(GRAMMAR, encoding="utf-8").read()
check('&" lvalue' not in gtext, "grammar: primary deduplicated (& lives in unary only)")
check(gtext.count("::=") >= 40 and "for_stmt" in gtext and "ref_type" in gtext,
      "grammar file complete")
check("E4001" in gtext, "grammar const_expr comment rejects calls/locals/borrows")

check("`\\u{...}` escapes are valid in string literals only" in spec_text
      and "rejected with `E0006`" in spec_text,
      "§2.4.4 \\u{...} restricted to string literals")

inline = set(re.findall(r"\[DECISION (D\d\d)\b", spec_text))
appendix = re.search(r"# Appendix D.*$", spec_text, re.S).group(0)
tabled = set(re.findall(r"\| (D\d\d) \|", appendix))
check(tabled == {f"D{i:02d}" for i in range(1, 29)} and inline == tabled,
      "all 28 decisions flagged inline and indexed in Appendix D")

for bad in ("wait —", "TODO", "XXX", "待补充", "【", "FIXME", "…see"):
    check(bad not in spec_text, f"no leftover marker {bad!r}")

# Monarch probes
mon = json.load(open(MONARCH, encoding="utf-8"))
root_rules = mon["tokenizer"]["root"]


def monarch_first(probe):
    for rule in root_rules:
        m = re.match(rule[0], probe)
        if m:
            return rule[1], m.group(0)
    return None, None


for probe, want in [
    ("fn", "keyword"), ("out", "keyword"), ("outln", "keyword"), ("mut", "keyword"),
    ("letx", "identifier"), ("i32", "keyword.type"), ("void", "keyword.type"),
    ("3.14", "number.float"), ("1e10", "number.float"), ("2f64", "number.float"),
    ("123", "number"), ("0xFFu64", "number"), ("1_000i64", "number"),
    ("->", "operator"), (">>=", "operator"), ("^=", "operator"),
    ("main", "identifier"), ("(", "delimiter"), ('"', "string"),
    ("//c", "comment.line"), ("/*c", "comment.block"),
]:
    got, matched = monarch_first(probe)
    check(got == want, f"Monarch probe {probe!r} -> {want}")

kw_rule = next(r for r in root_rules if r[1] == "keyword")
type_rule = next(r for r in root_rules if r[1] == "keyword.type")
check(len(set(re.findall(r"[a-z]+", kw_rule[0].replace("\\b", "")))) == 17
      and len(set(re.findall(r"[a-z0-9]+", type_rule[0].replace("\\b", "")))) == 8,
      "Monarch keyword sets: 17 keywords + 8 types = §2.3's 25")

# ============================================================= 2. build

cmake = find_cmake()
if not check(cmake, "cmake available"):
    sys.exit(1)


def build(cfg, extra):
    """Configure + build `cfg`; returns (ok, log). Never runs --build on a
    failed configure, so a configure error is reported on its own (a stale
    half-configured directory is the most common cause — delete it)."""
    r = subprocess.run([cmake, "-S", PROJECT, "-B", cfg] + extra,
                       capture_output=True, timeout=600)
    if r.returncode != 0:
        return False, ("[configure FAILED]\n" + (r.stdout + r.stderr).decode() +
                       "\n(hint: rm -rf " + cfg + " and retry if a previous "
                       "run left a broken directory)")
    r2 = subprocess.run([cmake, "--build", cfg, "-j"],
                        capture_output=True, timeout=1200)
    return r2.returncode == 0, ("[build FAILED]\n" + (r2.stdout + r2.stderr).decode())


ok, log = build(BUILD, ["-DCMAKE_BUILD_TYPE=Release"])
if not ok:
    print(log[-4000:])
check(ok, f"Release build clean (-Werror): {BUILD}/kitec")

ok, log = build(BUILD_ASAN, ["-DCMAKE_BUILD_TYPE=Debug", "-DKITE_SANITIZE=ON"])
if not ok:
    print(log[-4000:])
check(ok, "ASan/UBSan build clean")

# ==================================================== 3. §7.8 acceptance


def fenced_after(heading):
    # the §7.5 block is tagged ```llvm; §7.2/§7.3 are plain fences
    m = re.search(rf"## {re.escape(heading)} .*?```[a-z]*\n(.*?)```", spec_text, re.S)
    return [l for l in m.group(1).rstrip("\n").splitlines() if l.strip()]


r = run_kitec(["--emit-tokens", FIVE])
check(r.returncode == 0 and
      [l for l in r.stdout.decode().splitlines() if l.strip()] == fenced_after("7.2"),
      "§7.2 token dump byte-exact vs kitec --emit-tokens")

r = run_kitec(["--emit-tast", FIVE])
check(r.returncode == 0 and
      [l for l in r.stdout.decode().splitlines() if l.strip()] == fenced_after("7.3"),
      "§7.3 TAST dump byte-exact vs kitec --emit-tast")

r = run_kitec(["--emit-ast", FIVE])
check(r.returncode == 0 and "(out #f (int 5)))" in r.stdout.decode()
      and ":i32" not in r.stdout.decode(),
      "--emit-ast is the TAST format minus :type atoms")

r = run_kitec(["--emit-llvm", FIVE])
strip = lambda ls: [l for l in ls if not l.startswith("target ")]
check(r.returncode == 0 and
      strip([l for l in r.stdout.decode().splitlines() if l.strip()]) ==
      strip(fenced_after("7.5")),
      "§7.5 LLVM IR byte-exact modulo target lines")

r = run_kitec(["--check", FIVE])
check(r.returncode == 0 and r.stderr == b"", "--check exits 0, silent")

with tempfile.TemporaryDirectory() as d:
    exe = f"{d}/five"
    r = run_kitec(["-o", exe, FIVE])
    check(r.returncode == 0, "kitec five.kite -o five (native)")
    if r.returncode == 0:
        pr = subprocess.run([exe], capture_output=True, timeout=30)
        check(pr.stdout == b"5" and pr.stderr == b"" and pr.returncode == 0,
              "./five prints '5' (no newline) and exits 0")

r = run_kitec(["--run", FIVE])
check(r.stdout == b"5" and r.stderr == b"" and r.returncode == 0,
      "kitec --run identical (stdout '5', exit 0)")

for i, (src, expect_tail) in enumerate([
    ("fn main() -> void {\n    out 5\n}\n",
     "2:10: error[E1002]: expected ';' after statement, found '}'"),
    ("fn main() -> void {\n    out 5€;\n}\n",
     "2:10: error[E0001]: invalid character '€' (U+20AC)"),
    ("fn foo() -> void {\n}\n",
     "1:1: error[E2004]: missing entry point 'main'"),
    ("fn main() -> void {\n    if 1 { out 2; }\n}\n",
     "2:5: error[E8001]: 'if' statements land in Milestone M2"),
], 1):
    with tempfile.NamedTemporaryFile("w", suffix=".kite", delete=False) as f:
        f.write(src)
        path = f.name
    try:
        r = run_kitec(["--check", path])
        out = r.stderr.decode().splitlines()
        expect = f"{os.path.basename(path)}:{expect_tail}"
        check(r.returncode == 1 and out and out[0] == expect,
              f"negative {i}: ...{expect_tail[:60]}")
        if i == 1:
            check(any(l == "note: '}' at 3:1 closes block of 'main'" for l in out),
                  "negative 1 carries the §6.1 note")
    finally:
        os.unlink(path)

times = []
for _ in range(10):
    t0 = time.perf_counter()
    run_kitec(["--check", FIVE])
    times.append((time.perf_counter() - t0) * 1000)
check(max(times) < 50, f"compile wall time < 50 ms (max {max(times):.1f} ms)")

allowed = {"arena.c", "krt.c"}
bad = []
for dirpath, _, files in os.walk(f"{PROJECT}/src"):
    for fn in files:
        if not fn.endswith(".c") or fn in allowed:
            continue
        t = open(os.path.join(dirpath, fn)).read()
        for call in ("malloc(", "free(", "calloc(", "realloc("):
            if call in t:
                bad.append(f"{fn}: {call}")
check(not bad, f"no malloc/free outside arena.c and krt.c ({bad})")

for args in (["--emit-tast", FIVE], ["--check", FIVE]):
    r = subprocess.run([f"{BUILD_ASAN}/kitec"] + args, capture_output=True,
                       timeout=120, env=clang_env())
    check(r.returncode == 0 and r.stderr == b"", f"ASan/UBSan build: {' '.join(args)}")

# =================================================== 4. semantic battery

def expect_out(src, out, label):
    so, se, code = kite_run(src)
    extra = f" stderr={se[:200]!r}" if se else ""
    check(so == out and code == 0, f"{label} (got {so!r}, exit {code}{extra})")


def expect_err(src, code_msg, label):
    with tempfile.NamedTemporaryFile("w", suffix=".kite", delete=False) as f:
        f.write(src)
        path = f.name
    try:
        r = run_kitec(["--check", path])
        first = (r.stderr.decode().splitlines() or [""])[0]
        check(r.returncode == 1 and code_msg in first,
              f"{label} (got: {first[:90]})")
    finally:
        os.unlink(path)


M = "fn main() -> void {\n    %s\n}\n"

expect_out(M % "out 2 + 3 * 4;", b"14", "precedence: 2+3*4")
expect_out(M % "out (2 + 3) * 4;", b"20", "parens: (2+3)*4")
expect_out(M % "out 10 / 3;", b"3", "int division truncates toward zero")
expect_out(M % "out -10 / 3;", b"-3", "negative division truncates toward zero")
expect_out(M % "out -10 % 3;", b"-1", "remainder has dividend sign (C/Java)")
expect_out(M % "out 1.5 + 1.5;", b"3.0", "f64 add + '.0' rule")
expect_out(M % "out 0.5 * 8.0;", b"4.0", "f64 mul")
expect_out(M % "out 7.0 / 2.0;", b"3.5", "f64 div")
expect_out(M % "out 5f64;", b"5.0", "f64 suffix on int-shaped literal")
expect_out(M % "out 3.14;", b"3.14", "shortest round-trip")
expect_out(M % "out true; out false; outln;", b"truefalse\n", "bool printing + bare outln")
expect_out(M % "out 'A';", b"A", "char prints raw byte")
expect_out(M % "out \"hi\\n\";", b"hi\n", "string escape \\n")
expect_out(M % "out 1 << 4;", b"16", "shl")
expect_out(M % "out -8 >> 1;", b"-4", "ashr arithmetic")
expect_out(M % "out 255 & 15; out 0xF0 | 0x0F; out 0xFF ^ 0x0F;",
           b"15255240", "bitwise and/or/xor + hex literals")
expect_out(M % "let x = 10;\n    x += 5;\n    out x;", b"15", "assignment + compound +=")
expect_out(M % "let y = 0.5;\n    y *= 4.0;\n    outln y;", b"2.0\n", "f64 compound *=")
expect_out(M % "let a = 1u64;\n    out a + 1;", b"2", "contextual literal: u64 + unsuffixed")
expect_out(M % "let big = 2147483648;\n    out big;", b"2147483648",
           "ladder: 2^31 defaults to i64")
expect_out(M % "let m: i32 = -2147483648;\n    out m;", b"-2147483648", "INT_MIN rule (i32)")
expect_out(M % "out 3.7 as i32;", b"3", "f->i truncates toward zero")
expect_out(M % "out -3.7 as i32;", b"-3", "negative f->i toward zero")
expect_out(M % "out 1e300 as i32;", b"2147483647", "f->i saturates high (D15)")
expect_out(M % "out -1e300 as i32;", b"-2147483648", "f->i saturates low (D15)")
expect_out(M % "out (0.0 / 0.0) as i64;", b"0", "NaN -> 0 (D15)")
expect_out(M % "out 65 as char;", b"A", "int -> char")
expect_out(M % "out 'z' as i32;", b"122", "char -> i32 zero-extends")
expect_out(M % "let z = 5;\n    out z << 2;", b"20", "shift with local operand")
expect_out(M % "let s = 1;\n    out s + 1.5;", b"2.5", "implicit i32 -> f64 (D23)")

so, se, code = kite_run(M % "out 2147483647 + 1;")
check(so == b"-2147483648" and code == 0, "i32 overflow wraps (D13)")

so, se, code = kite_run(M % "out 1 / 0;")
check(code == 101 and b"runtime error[R0101]" in se
      and b"integer division by zero" in se, "R0101 division by zero (exit 101)")
so, se, code = kite_run(M % "let m: i32 = -2147483648;\n    out m / -1;")
check(code == 101 and b"runtime error[R0102]" in se
      and b"signed division overflow" in se, "R0102 i32::MIN / -1 (exit 101)")
so, se, code = kite_run(M % "let a = 18446744073709551615u64;\n    out a + 1u64;")
check(so == b"0" and code == 0, "u64 wraps (D13)")

expect_err(M % "let x: i32 = 2147483648;", "E3006", "literal out of i32 range")
expect_err(M % "let a = 1u64;\n    let b = 1;\n    out a + b;", "E3005",
           "mixed u64/signed requires cast")
expect_err(M % "let x: bool = 1;", "E3006", "no implicit int -> bool")
expect_err(M % "1 + 1;", "E1005", "expression statement must be a call")
expect_err(M % "out nope;", "E2002", "undefined name")
expect_err(M % "let match = 5;", "E0013", "reserved identifier")
expect_err(M % "out 18446744073709551616;", "E0004", "integer > u64 max")
expect_err(M % "out 5.0 as char;", "E3008", "f64 -> char rejected")
expect_err(M % "out 1.5 as bool;", "E3008", "as bool rejected")
expect_err(M % "let c: []i32 = 5;", "E8001", "slice types gate to M3")
expect_err(M % "while 1 { }", "E8001", "while gates to M2")
expect_err("fn main() -> void {\n    let x = 1;\n    let x = 2;\n}\n",
          "E2001", "same-scope duplicate rejected")
expect_err(M % "if Point { x: 1.0 } { }", "E1004", "struct literal in condition head")

so, se, code = kite_run(M % "let x = 1;\n    { let x = 2; }\n    out x;")
check(so == b"1" and code == 0, "inner-scope shadowing allowed (D25)")

print("\n" + ("ALL CHECKS PASSED" if not failures else f"{len(failures)} FAILURES:"))
for f in failures:
    print("  -", f)
sys.exit(1 if failures else 0)
