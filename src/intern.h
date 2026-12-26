/* intern.h — string interning; ids are first-seen order (spec §6.3), so
 * compiler output never depends on hash-table iteration order. */
#ifndef KITE_INTERN_H
#define KITE_INTERN_H

#include <stdint.h>

#include "arena.h"

typedef uint32_t InternId;
#define INTERN_NONE 0u /* id 0 is never returned */

typedef struct {
    Arena *a;
    const char **ptrs;
    uint32_t *lens;
    uint32_t count, cap; /* id == index into ptrs/lens (first-seen order) */
    uint32_t *slots;     /* open-addressing table; value = id + 1, 0 = empty */
    uint32_t slot_cap;
} InternTable;

void intern_init(InternTable *t, Arena *a);
InternId intern_get(InternTable *t, const char *p, uint32_t n);
const char *intern_ptr(const InternTable *t, InternId id);
uint32_t intern_len(const InternTable *t, InternId id);
uint32_t intern_count(const InternTable *t);

#endif
