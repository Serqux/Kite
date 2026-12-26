/* common.h — shared definitions for kitec (spec §6.2). */
#ifndef KITE_COMMON_H
#define KITE_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Source location: 1-based line/col; col counts Unicode code points (§6.1). */
typedef struct {
    uint32_t line, col;
} SrcLoc;

#define KITE_MAX_IDENT 255u   /* §2.2  — identifier byte limit (E0002)   */
#define KITE_MAX_DEPTH 256    /* §4.7  — parser recursion cap (E6001)    */
#define KITE_MAX_DIAGS 100u   /* §4.7  — diagnostic cap (E6002)          */
#define KITE_MAX_SRC (8u * 1024u * 1024u) /* §2.1 — 8 MiB source cap     */
#define KITE_MAX_STRLEN (1u * 1024u * 1024u) /* §2.4.5 — 1 MiB literals  */

#endif
