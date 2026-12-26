# Contributing to Kite (v0.1)

Thanks for helping with Kite — the Syntaxo arena language from Serqux Studios.
The rules below keep the M1 baseline reproducible; they are enforced by
`scripts/verify_m1.py` and reviewed in PRs.

## Ground rules

1. **The spec is LOCKED.** `kite-spec-v0.1.md` freezes the v0.1 language. Editor
   packaging fixes are fine; language changes are not — those need a version bump
   (`v0.1.1` editorial, `v0.2` language). If you believe something is a spec *bug*,
   open an issue first with the § reference.
2. **Strict C17, zero warnings.** `-Wall -Wextra -Werror -Wpedantic`, no GNU
   extensions. This includes distro defaults we don't control: the code must build
   under `_FORTIFY_SOURCE` (Fedora enables it whenever `-O1+` is set), so never
   `snprintf` into an unchecked `(buf, cap)` parameter pair and never use the
   `vsnprintf(NULL, 0, …)` length-probe idiom — guard the contract, stage in a
   stack buffer, or join in the arena (see `src/sbuf.c`, `src/dump.c`).
3. **Memory ownership is absolute.** `malloc`/`free`/`calloc`/`realloc` may appear
   only in `src/arena.c` and `runtime/krt.c`. CI greps for this.
4. **Milestone gating.** The parser accepts the full grammar; constructs outside
   the current milestone are rejected with `E8001` naming the target milestone.
   Never turn an unimplemented construct into a parse error.
5. **Byte-exact contracts.** `--emit-tokens` / `--emit-ast` / `--emit-tast` /
   `--emit-llvm` output is fixture-checked byte-for-byte (spec §6.4, §7). If a
   change legitimately alters output, it needs a spec § reference in the PR.

## Before you open a PR

```sh
python3 scripts/verify_m1.py          # 108/108 or explain why not
ctest --test-dir build-release --output-on-failure    # 8/8
```

Keep commits **one file per commit** with a message that says *what* changed and
*why* — the standalone release commit plan (kept outside this repository tree)
shows the pattern and created the v0.1-m1 history.
Branch from `main`, tag milestone baselines `v0.1-m1`, `v0.1-m2`, ….

## Testing

New features come with fixtures under `tests/` (see the §7.7 negatives for the
style: one minimal file, one listed diagnostic). Negative tests assert both exit
code 1 and the diagnostic text via `tests/check_diag.cmake`.
