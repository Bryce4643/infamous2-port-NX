/* neon_x86.h -- the NEON intrinsics aud_fdn_native.c uses, on x86-64 SSE4.1 + FMA, for the replay test of the code the Switch runs
 * (AUD_NEON_SHIM, run_test.sh with NEON=1). SIMDe's arm/neon.h would be the usual way; the copy of SIMDe in natives/spu/simde-0.8.2 only has
 * its x86 half, so this is the 24 intrinsics of the NEON branch written out, each with the Arm Architecture Reference definition:
 *   vld1q_u8 / vst1q_u8 / vld1q_u32 / vst1q_u32     unaligned loads and stores of 16 bytes
 *   vrev32q_u8                                       reverse the four bytes inside each 32-bit element
 *   vreinterpretq_*                                  no-ops (a bit pattern, not a conversion)
 *   vaddq_f32 vsubq_f32 vmulq_f32                    lane-wise, rounding as the current MXCSR (the test runs RZ + FTZ + DAZ)
 *   vfmaq_f32(a, b, c)                               a + b * c, ONE rounding (the FMA instruction: it honours MXCSR too)
 *   vnegq_f32                                        flip the sign bit of every lane
 *   vandq_u32 vdupq_n_u32 vmaxq_u32 vtstq_u32        and; splat; unsigned max; (a & b) != 0 ? all ones : 0
 *   vmaxvq_u32                                       unsigned max across the lanes
 *   vtrnq_f32(a, b)                                  val[0] = { a0, b0, a2, b2 }, val[1] = { a1, b1, a3, b3 }
 *   vget_low_f32 / vget_high_f32 / vcombine_f32      lanes 0..1, lanes 2..3, { lo0, lo1, hi0, hi1 }
 * A two-lane float32x2_t is kept in the low half of an __m128 (the upper half is never read). */
#ifndef NEON_X86_H
#define NEON_X86_H
#include <immintrin.h>
#include <stdint.h>

typedef __m128 float32x4_t;
typedef __m128 float32x2_t;
typedef __m128i uint32x4_t;
typedef __m128i uint8x16_t;
typedef struct { float32x4_t val[2]; } float32x4x2_t;

static inline uint8x16_t vld1q_u8(const uint8_t* p) { return _mm_loadu_si128((const __m128i*)p); }
static inline void vst1q_u8(uint8_t* p, uint8x16_t v) { _mm_storeu_si128((__m128i*)p, v); }
static inline uint32x4_t vld1q_u32(const uint32_t* p) { return _mm_loadu_si128((const __m128i*)p); }
static inline void vst1q_u32(uint32_t* p, uint32x4_t v) { _mm_storeu_si128((__m128i*)p, v); }
static inline uint8x16_t vrev32q_u8(uint8x16_t v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)); }
static inline float32x4_t vreinterpretq_f32_u8(uint8x16_t v) { return _mm_castsi128_ps(v); }
static inline uint8x16_t vreinterpretq_u8_f32(float32x4_t v) { return _mm_castps_si128(v); }
static inline float32x4_t vreinterpretq_f32_u32(uint32x4_t v) { return _mm_castsi128_ps(v); }
static inline uint32x4_t vreinterpretq_u32_f32(float32x4_t v) { return _mm_castps_si128(v); }
static inline float32x4_t vaddq_f32(float32x4_t a, float32x4_t b) { return _mm_add_ps(a, b); }
static inline float32x4_t vsubq_f32(float32x4_t a, float32x4_t b) { return _mm_sub_ps(a, b); }
static inline float32x4_t vmulq_f32(float32x4_t a, float32x4_t b) { return _mm_mul_ps(a, b); }
static inline float32x4_t vfmaq_f32(float32x4_t a, float32x4_t b, float32x4_t c) { return _mm_fmadd_ps(b, c, a); }
static inline float32x4_t vnegq_f32(float32x4_t a) { return _mm_xor_ps(a, _mm_set1_ps(-0.0f)); }
static inline uint32x4_t vandq_u32(uint32x4_t a, uint32x4_t b) { return _mm_and_si128(a, b); }
static inline uint32x4_t vdupq_n_u32(uint32_t v) { return _mm_set1_epi32((int)v); }
static inline uint32x4_t vmaxq_u32(uint32x4_t a, uint32x4_t b) { return _mm_max_epu32(a, b); }
static inline uint32x4_t vtstq_u32(uint32x4_t a, uint32x4_t b)
{
    return _mm_andnot_si128(_mm_cmpeq_epi32(_mm_and_si128(a, b), _mm_setzero_si128()), _mm_set1_epi32(-1));
}
static inline uint32_t vmaxvq_u32(uint32x4_t a)
{
    a = _mm_max_epu32(a, _mm_shuffle_epi32(a, 0x4E));
    a = _mm_max_epu32(a, _mm_shuffle_epi32(a, 0xB1));
    return (uint32_t)_mm_cvtsi128_si32(a);
}
static inline float32x4x2_t vtrnq_f32(float32x4_t a, float32x4_t b)
{
    float x[4], y[4], r0[4], r1[4];
    _mm_storeu_ps(x, a); _mm_storeu_ps(y, b);
    r0[0] = x[0]; r0[1] = y[0]; r0[2] = x[2]; r0[3] = y[2];
    r1[0] = x[1]; r1[1] = y[1]; r1[2] = x[3]; r1[3] = y[3];
    float32x4x2_t o;
    o.val[0] = _mm_loadu_ps(r0); o.val[1] = _mm_loadu_ps(r1);
    return o;
}
static inline float32x2_t vget_low_f32(float32x4_t a) { return a; }
static inline float32x2_t vget_high_f32(float32x4_t a) { return _mm_movehl_ps(a, a); }
static inline float32x4_t vcombine_f32(float32x2_t lo, float32x2_t hi) { return _mm_movelh_ps(lo, hi); }
#endif
