/* krt.h — libkrt: the entire Kite v0.1 runtime surface (spec §5.5).
 * All symbols are extern "C" (C calling convention). out_* write to stdout
 * with NO trailing newline; the runtime buffers and flushes on every exit
 * path. kite_alloc never frees (D11): allocations live for the process. */
#ifndef KITE_KRT_H
#define KITE_KRT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void *kite_alloc(int64_t size, int64_t align); /* zero-initialized bump arena */

void kite_out_i64(int64_t v);
void kite_out_u64(uint64_t v);
void kite_out_f64(double v);
void kite_out_char(uint8_t c);
void kite_out_str(const uint8_t *p, int64_t n);
void kite_out_bool(uint8_t b);
void kite_nl(void);

_Noreturn void kite_exit(int32_t code);

int64_t kite_in_i64(void);
uint64_t kite_in_u64(void);
double kite_in_f64(void);
int32_t kite_in_char(void); /* next byte or -1 at EOF (never an error) */
const uint8_t *kite_in_token(int64_t *n); /* valid until next in_token/in_line */
const uint8_t *kite_in_line(int64_t *n);   /* excludes '\n'; R0301 only at immediate EOF */
uint8_t kite_in_eof(void);

_Noreturn void kite_rt_fail(int32_t rcode, const uint8_t *file, int32_t line,
                            int32_t col, const uint8_t *msg);

#ifdef __cplusplus
}
#endif
#endif
