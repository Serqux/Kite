/* arena.h — bump allocator owning all compiler memory for one compilation
 * (spec §1.3 rule 2: malloc/free appear only here and in the runtime shim). */
#ifndef KITE_ARENA_H
#define KITE_ARENA_H

#include <stddef.h>

typedef struct Arena Arena;

Arena *arena_create(void);
void arena_destroy(Arena *a);

/* Allocate `size` bytes with the given power-of-two alignment (1..64).
 * Memory is NOT zeroed; callers initialize what they use. */
void *arena_alloc(Arena *a, size_t size, size_t align);

/* Copy n bytes and NUL-terminate; the NUL is not part of the length. */
char *arena_strndup(Arena *a, const char *s, size_t n);

/* --arena-stats */
size_t arena_bytes(const Arena *a);
size_t arena_chunks(const Arena *a);
size_t arena_allocs(const Arena *a);

#endif
