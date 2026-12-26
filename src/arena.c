/* arena.c — chunked bump allocator. Every AST node, token, interned string,
 * type and diagnostic comes from one arena destroyed at process exit. */
#include "arena.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t used; /* bytes used in the data area */
    size_t cap;  /* data area size */
    /* data area follows the header */
} ArenaBlock;

struct Arena {
    ArenaBlock *head;
    size_t total_bytes; /* sum of user-requested sizes */
    size_t nallocs;
    size_t nblocks;
};

#define ARENA_MIN_BLOCK (64u * 1024u)
#define ARENA_MAX_BLOCK (8u * 1024u * 1024u)

static char *block_data(ArenaBlock *b) { return (char *)(b + 1); }

static ArenaBlock *block_new(size_t need) {
    size_t cap = ARENA_MIN_BLOCK;
    while (cap < need) {
        if (cap > ARENA_MAX_BLOCK) { cap += need; break; }
        cap *= 2;
    }
    ArenaBlock *b = malloc(sizeof(ArenaBlock) + cap);
    if (!b) {
        /* M1 policy: allocation failure inside the compiler is fatal;
         * it is not a diagnostic case (the source is not at fault). */
        fputs("kitec: out of memory growing arena\n", stderr);
        exit(70);
    }
    b->next = NULL;
    b->used = 0;
    b->cap = cap;
    return b;
}

Arena *arena_create(void) {
    Arena *a = malloc(sizeof(Arena));
    if (!a) {
        fputs("kitec: out of memory creating arena\n", stderr);
        exit(70);
    }
    a->head = NULL;
    a->total_bytes = 0;
    a->nallocs = 0;
    a->nblocks = 0;
    return a;
}

void arena_destroy(Arena *a) {
    if (!a) return;
    ArenaBlock *b = a->head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    free(a);
}

void *arena_alloc(Arena *a, size_t size, size_t align) {
    if (align == 0) align = 1;
    if (!a->head || a->head->cap - a->head->used < size + align) {
        size_t need = size + align;
        size_t want = a->head ? a->head->cap * 2 : ARENA_MIN_BLOCK;
        if (want < need) want = need;
        if (want > ARENA_MAX_BLOCK && want < need) want = need;
        ArenaBlock *b = block_new(want);
        b->next = a->head;
        a->head = b;
        a->nblocks++;
    }
    ArenaBlock *b = a->head;
    uintptr_t base = (uintptr_t)block_data(b) + b->used;
    uintptr_t aligned = (base + (align - 1)) & ~(uintptr_t)(align - 1);
    size_t off = (size_t)(aligned - (uintptr_t)block_data(b));
    if (off + size > b->cap) {
        /* align larger than the block budget: dedicated block */
        b = block_new(size + align);
        b->next = a->head;
        a->head = b;
        a->nblocks++;
        base = (uintptr_t)block_data(b);
        aligned = (base + (align - 1)) & ~(uintptr_t)(align - 1);
        off = (size_t)(aligned - base);
    }
    b->used = off + size;
    a->total_bytes += size;
    a->nallocs++;
    return block_data(b) + off;
}

char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = arena_alloc(a, n + 1, 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

size_t arena_bytes(const Arena *a) { return a->total_bytes; }
size_t arena_chunks(const Arena *a) { return a->nblocks; }
size_t arena_allocs(const Arena *a) { return a->nallocs; }
