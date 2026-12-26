/* intern.c — open-addressing (linear probe) interning table over the arena. */
#include "intern.h"

#include <string.h>

static uint32_t fnv1a(const char *p, uint32_t n) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) {
        h ^= (uint8_t)p[i];
        h *= 16777619u;
    }
    return h;
}

static void slots_grow(InternTable *t) {
    uint32_t ncap = t->slot_cap ? t->slot_cap * 2 : 256;
    uint32_t *ns = arena_alloc(t->a, ncap * sizeof *ns, 16);
    memset(ns, 0, ncap * sizeof *ns);
    for (uint32_t i = 0; i < t->slot_cap; i++) {
        if (t->slots[i]) {
            uint32_t id = t->slots[i] - 1;
            uint32_t h = fnv1a(t->ptrs[id], t->lens[id]) & (ncap - 1);
            while (ns[h]) h = (h + 1) & (ncap - 1);
            ns[h] = id + 1;
        }
    }
    t->slots = ns;
    t->slot_cap = ncap;
}

void intern_init(InternTable *t, Arena *a) {
    t->a = a;
    t->ptrs = NULL;
    t->lens = NULL;
    t->count = 0;
    t->cap = 0;
    t->slots = NULL;
    t->slot_cap = 0;
}

InternId intern_get(InternTable *t, const char *p, uint32_t n) {
    if (t->slot_cap == 0 || (t->count + 1) * 4 >= t->slot_cap * 3) slots_grow(t);
    uint32_t h = fnv1a(p, n) & (t->slot_cap - 1);
    while (t->slots[h]) {
        uint32_t id = t->slots[h] - 1;
        if (t->lens[id] == n && memcmp(t->ptrs[id], p, n) == 0) return id + 1;
        h = (h + 1) & (t->slot_cap - 1);
    }
    /* new string */
    if (t->count == t->cap) {
        uint32_t ncap = t->cap ? t->cap * 2 : 64;
        const char **np = arena_alloc(t->a, ncap * sizeof *np, 16);
        uint32_t *nl = arena_alloc(t->a, ncap * sizeof *nl, 16);
        if (t->count) {
            memcpy(np, t->ptrs, t->count * sizeof *np);
            memcpy(nl, t->lens, t->count * sizeof *nl);
        }
        t->ptrs = np;
        t->lens = nl;
        t->cap = ncap;
    }
    uint32_t id = t->count;
    t->ptrs[id] = arena_strndup(t->a, p, n);
    t->lens[id] = n;
    t->count++;
    t->slots[h] = id + 1;
    return id + 1;
}

const char *intern_ptr(const InternTable *t, InternId id) { return t->ptrs[id - 1]; }
uint32_t intern_len(const InternTable *t, InternId id) { return t->lens[id - 1]; }
uint32_t intern_count(const InternTable *t) { return t->count; }
