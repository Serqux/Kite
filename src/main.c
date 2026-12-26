/* main.c — the kitec driver (spec §6.5).
 *
 * Pipeline: read → lex → parse → sema → lower → emit → link.
 *   --emit-tokens  after lex         --emit-ast     after parse
 *   --emit-tast     after sema       --emit-llvm    after lower
 *   --check         sema only        -o FILE        native build via clang -x ir
 *   --run           build to temp + execute, propagate exit code
 * Exit codes: 0 ok, 1 compilation errors, 2 usage/IO (§5.7).
 * Determinism: identical input + version + target => byte-identical output. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "arena.h"
#include "diag.h"
#include "dump.h"
#include "intern.h"
#include "lexer.h"
#include "lower.h"
#include "parser.h"
#include "sema.h"
#include "token.h"
#include "types.h"

#ifndef KITE_KRT_PATH
#define KITE_KRT_PATH "libkrt.a"
#endif

#ifndef KITE_VERSION
#define KITE_VERSION "0.1.0-m1"
#endif

typedef struct {
    const char *input;
    const char *output; /* -o */
    bool emit_tokens, emit_ast, emit_tast, emit_llvm, check, run, arena_stats;
} Opts;

static void usage(FILE *out) {
    fputs("usage: kitec [options] <input.kite>\n"
          "  -o <file>      output executable (default a.out)\n"
          "  --emit-tokens  print token stream, exit\n"
          "  --emit-ast     print post-parse AST, exit\n"
          "  --emit-tast    print post-sema typed AST, exit\n"
          "  --emit-llvm    emit .ll text (stdout, or -o file)\n"
          "  --check        semantics only, no output file\n"
          "  --run          build to a temp file and execute\n"
          "  --arena-stats  print arena statistics on stderr\n"
          "  --version / --help\n",
          out);
}

static int e_usage(const char *code, const char *msg) {
    fprintf(stderr, "kitec: error[%s]: %s\n", code, msg);
    return 2;
}

static char *read_file(Arena *a, const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = arena_alloc(a, (size_t)sz + 1, 1);
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) return NULL;
    buf[sz] = '\0';
    *out_len = (size_t)sz;
    return buf;
}

static const char *basename_of(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/* clang driver: write .ll text to clang's stdin, produce an executable.
 * `err` is a caller-supplied (buf, cap) pair — fortify-enabled toolchains
 * (Fedora) run null analysis on snprintf destinations, so guarantee a
 * non-NULL, non-zero-capacity destination up front (see sbuf.c). */
static bool build_native(const char *ll, const char *out_path, char *err, size_t errcap) {
    static char scratch[2]; /* sink when the caller passes nothing useful */
    if (!err || errcap < 2) {
        err = scratch;
        errcap = sizeof scratch;
    }
    const char *clang = getenv("KITE_CLANG");
    if (!clang || !clang[0]) clang = "clang";
    char cmd[1024];
    if (snprintf(cmd, sizeof cmd, "%s -x ir -Wno-override-module -o \"%s\" - -x none \"%s\"",
                 clang, out_path, KITE_KRT_PATH) >= (int)sizeof cmd) {
        snprintf(err, errcap, "command line too long");
        return false;
    }
    FILE *p = popen(cmd, "w");
    if (!p) {
        snprintf(err, errcap, "cannot run '%s'", clang);
        return false;
    }
    fputs(ll, p);
    int st = pclose(p);
    if (st != 0) {
        snprintf(err, errcap, "native build failed (clang exit status %d)", st / 256);
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    Opts o;
    memset(&o, 0, sizeof o);
    bool have_input = false;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-o") == 0) {
            if (i + 1 >= argc) return e_usage("E7003", "'-o' requires a file argument");
            o.output = argv[++i];
        } else if (strcmp(a, "--emit-tokens") == 0) {
            o.emit_tokens = true;
        } else if (strcmp(a, "--emit-ast") == 0) {
            o.emit_ast = true;
        } else if (strcmp(a, "--emit-tast") == 0) {
            o.emit_tast = true;
        } else if (strcmp(a, "--emit-llvm") == 0) {
            o.emit_llvm = true;
        } else if (strcmp(a, "--check") == 0) {
            o.check = true;
        } else if (strcmp(a, "--run") == 0) {
            o.run = true;
        } else if (strcmp(a, "--arena-stats") == 0) {
            o.arena_stats = true;
        } else if (strcmp(a, "--version") == 0) {
            printf("kitec %s (Kite v0.1, Milestone 1)\n", KITE_VERSION);
            return 0;
        } else if (strcmp(a, "--help") == 0) {
            usage(stdout);
            return 0;
        } else if (a[0] == '-' && a[1] != '\0') {
            return e_usage("E7003", "unknown flag");
        } else {
            if (have_input) return e_usage("E7005", "exactly one input file expected");
            o.input = a;
            have_input = true;
        }
    }
    if (!have_input) return e_usage("E7005", "no input file");

    Arena *arena = arena_create();
    size_t src_len = 0;
    char *src = read_file(arena, o.input, &src_len);
    if (!src) {
        arena_destroy(arena);
        return e_usage("E7001", "cannot open input file");
    }
    if (src_len > KITE_MAX_SRC) {
        arena_destroy(arena);
        return e_usage("E6003", "source file exceeds 8 MiB");
    }

    const char *file = basename_of(o.input);
    Diags diags;
    diags_init(&diags, arena, file, src, src_len);

    InternTable interns;
    intern_init(&interns, arena);
    TypeTable types;
    ty_init(&types, arena, &interns);

    int exit_code = 0;

    /* ---- lex */
    TokenStream ts;
    lex_source(arena, &diags, src, src_len, &ts);
    if (o.emit_tokens) {
        if (!diags_ok(&diags)) {
            diags_print(&diags, stderr);
            exit_code = 1;
            goto done;
        }
        dump_tokens(&ts, stdout);
        goto done;
    }
    if (!diags_ok(&diags)) {
        diags_print(&diags, stderr);
        exit_code = 1;
        goto done;
    }

    /* ---- parse */
    Module module;
    if (!parse_module(arena, &diags, &interns, &ts, &module)) {
        diags_print(&diags, stderr);
        exit_code = 1;
        goto done;
    }
    if (o.emit_ast) {
        dump_module(&module, &types, &interns, false, stdout);
        goto done;
    }

    /* ---- sema */
    if (!sema_module(arena, &diags, &interns, &types, &module)) {
        diags_print(&diags, stderr);
        exit_code = 1;
        goto done;
    }
    if (o.emit_tast) {
        dump_module(&module, &types, &interns, true, stdout);
        goto done;
    }
    if (o.check) goto done;

    /* ---- lower */
    {
        char *ll = lower_module(arena, &types, &interns, &module, file);
        if (o.emit_llvm) {
            if (o.output) {
                FILE *f = fopen(o.output, "wb");
                if (!f) {
                    arena_destroy(arena);
                    return e_usage("E7002", "cannot write output file");
                }
                fputs(ll, f);
                fclose(f);
            } else {
                fputs(ll, stdout);
            }
            goto done;
        }

        /* ---- native build (+ run). Reached only without emit/check flags;
         * default output is ./a.out (spec §6.5). */
        {
            char exe[256];
            if (o.run) {
                snprintf(exe, sizeof exe, "/tmp/kitec-run-%d", (int)getpid());
            } else {
                snprintf(exe, sizeof exe, "%s", o.output ? o.output : "a.out");
            }
            char err[256];
            if (!build_native(ll, exe, err, sizeof err)) {
                fprintf(stderr, "kitec: error[E7004]: %s\n", err);
                exit_code = 2;
                goto done;
            }
            if (o.run) {
                fflush(stdout);
                int st = system(exe);
                remove(exe);
                exit_code = st == -1 ? 1 : (st & 0x7F) ? 128 + (st & 0x7F) : (st >> 8) & 0xFF;
            }
        }
    }

done:
    if (o.arena_stats) {
        fprintf(stderr, "arena: %zu bytes in %zu chunks (%zu allocations)\n",
                arena_bytes(arena), arena_chunks(arena), arena_allocs(arena));
    }
    arena_destroy(arena);
    return exit_code;
}
