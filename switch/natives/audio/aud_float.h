/* aud_float.h -- the SPU single-precision operations on one word (the preferred slot), for the audio natives; header only.
 *
 * The lifted code runs every float operation on a whole quadword although the audio modules' scalar code only uses the
 * preferred slot (the other three words are rotated neighbours: samples, integers, addresses), and the lifted fast path gives up
 * and runs the exact integer lane functions on all four lanes as soon as one lane's result reaches FLT_MAX (an exponent-255
 * word). These are the same operations on one word:
 *   - the host float operation under FPCR round-toward-zero + flush-to-zero (arm64: FPCR bits RMode=3, FZ=1; x86 tests: MXCSR
 *     0xE040), which is the SPU's: truncating result, a denormal operand read as zero, a denormal result flushed;
 *   - a result whose magnitude is >= FLT_MAX (an operand of exponent 255, i.e. an SPU value of 2^128 and above that the host sees
 *     as Inf/NaN, or an overflow) goes to the engine's exact lane function (spu__fa_lane / spu__fm_lane / spu__fma_lane), the
 *     very function the lifted slow path applies per lane: so the result is the engine's, whatever the operands;
 *   - every result of exponent 0 becomes +0 (the SPU has no -0 and no denormals).
 * The caller must have checked bq_fp_ok() (the rounding mode) once per call. */
#ifndef AUD_FLOAT_H
#define AUD_FLOAT_H
#include <stdint.h>
#include <string.h>
#include "spu_context.h"
#include "spu_helpers.h"

#if defined(__aarch64__) && defined(__ARM_NEON)
static inline int aud_fp_ok(void) { return (spu__fpcr_get() & SPU_FPCR_RZFZ) == SPU_FPCR_RZFZ; }
#elif defined(__x86_64__)
#include <immintrin.h>
static inline int aud_fp_ok(void) { return (_mm_getcsr() & 0xE040u) == 0xE040u; }
#else
#error "aud_float.h: AArch64 or x86-64 (the replay test)"
#endif

static inline float aud_bits_f(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t aud_f_bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline uint32_t aud_flush0(uint32_t u) { return (u & 0x7F800000u) ? u : 0u; }
#define AUD_OOR(u) (((u) & 0x7FFFFFFFu) >= 0x7F7FFFFFu)
static __attribute__((noinline, cold)) uint32_t aud_fa_slow(uint32_t a, uint32_t b) { return spu__fa_lane(a, b); }
static __attribute__((noinline, cold)) uint32_t aud_fm_slow(uint32_t a, uint32_t b) { return spu__fm_lane(a, b); }
static __attribute__((noinline, cold)) uint32_t aud_fma_slow(uint32_t a, uint32_t b, uint32_t c) { return spu__fma_lane(a, b, c, 0, 0); }
static __attribute__((noinline, cold)) uint32_t aud_fms_slow(uint32_t a, uint32_t b, uint32_t c) { return spu__fma_lane(a, b, c, 0, 0x80000000u); }
static __attribute__((noinline, cold)) uint32_t aud_fnms_slow(uint32_t a, uint32_t b, uint32_t c) { return spu__fma_lane(a, b, c, 0x80000000u, 0); }
/* fa, fs (a - b), fm, fma (a * b + c), fms (a * b - c), fnms (c - a * b), as spu_fa .. spu_fnms on the preferred slot */
static inline __attribute__((always_inline)) uint32_t aud_fa(uint32_t a, uint32_t b)
{
    const uint32_t r = aud_f_bits(aud_bits_f(a) + aud_bits_f(b));
    return __builtin_expect(AUD_OOR(r), 0) ? aud_fa_slow(a, b) : aud_flush0(r);
}
static inline __attribute__((always_inline)) uint32_t aud_fs(uint32_t a, uint32_t b)
{
    const uint32_t r = aud_f_bits(aud_bits_f(a) - aud_bits_f(b));
    return __builtin_expect(AUD_OOR(r), 0) ? aud_fa_slow(a, b ^ 0x80000000u) : aud_flush0(r);
}
static inline __attribute__((always_inline)) uint32_t aud_fm(uint32_t a, uint32_t b)
{
    const uint32_t r = aud_f_bits(aud_bits_f(a) * aud_bits_f(b));
    return __builtin_expect(AUD_OOR(r), 0) ? aud_fm_slow(a, b) : aud_flush0(r);
}
static inline __attribute__((always_inline)) uint32_t aud_fma(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t r = aud_f_bits(__builtin_fmaf(aud_bits_f(a), aud_bits_f(b), aud_bits_f(c)));
    return __builtin_expect(AUD_OOR(r), 0) ? aud_fma_slow(a, b, c) : aud_flush0(r);
}
static inline __attribute__((always_inline)) uint32_t aud_fms(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t r = aud_f_bits(__builtin_fmaf(aud_bits_f(a), aud_bits_f(b), -aud_bits_f(c)));
    return __builtin_expect(AUD_OOR(r), 0) ? aud_fms_slow(a, b, c) : aud_flush0(r);
}
static inline __attribute__((always_inline)) uint32_t aud_fnms(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t r = aud_f_bits(__builtin_fmaf(-aud_bits_f(a), aud_bits_f(b), aud_bits_f(c)));
    return __builtin_expect(AUD_OOR(r), 0) ? aud_fnms_slow(a, b, c) : aud_flush0(r);
}

/* local store words (big endian) */
static inline uint32_t aud_ld32(const uint8_t* ls, uint32_t a) { uint32_t v; memcpy(&v, ls + a, 4); return __builtin_bswap32(v); }
static inline void aud_st32(uint8_t* ls, uint32_t a, uint32_t v) { v = __builtin_bswap32(v); memcpy(ls + a, &v, 4); }
#endif
