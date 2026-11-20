/* enemy_neon_x86.h -- the NEON intrinsics job213_220_native.c uses, on x86-64 SSE4.1 + FMA, for the host test of the code the Switch runs
 * (COL_NEON_SHIM). Same idea and the same style as switch/natives/audio/test/neon_x86.h (SIMDe's arm/neon.h would be the usual way; the
 * copy in natives/spu/simde-0.8.2 only has its x86 half). Each is the Arm Architecture Reference definition:
 *   vld1q_u8 vld1q_u32 vrev32q_u8 vreinterpretq_*           loads, byte reverse inside each 32-bit element, bit casts
 *   vaddq_f32 vsubq_f32 vmulq_f32 vfmaq_f32                 lane-wise float, rounding as the current MXCSR (the test runs RZ + FTZ + DAZ);
 *                                                           vfmaq_f32(a, b, c) = a + b * c with ONE rounding (the FMA instruction)
 *   vmulq_laneq_f32 vfmaq_laneq_f32                         the second factor is lane `l` of v in every lane (l a constant)
 *   vcgtq_f32                                               all ones where a > b (a lane with a NaN is false), else 0
 *   vandq_u32 vorrq_u32 vbicq_u32(a, b) = a & ~b  vbslq_u32(m, a, b) = (m & a) | (~m & b)
 *   vdupq_n_u32 vceqzq_u32 vceqq_u32 vmaxq_u32 vmaxvq_u32 vminvq_u32  splat, == 0, unsigned max, unsigned max / min across the lanes
 *   vgetq_lane_u32 vsetq_lane_u32 vcopyq_laneq_u32(a, d, b, s)   lane access; a with lane d taken from lane s of b */
#ifndef ENEMY_NEON_X86_H
#define ENEMY_NEON_X86_H
#include <immintrin.h>
#include <stdint.h>

typedef __m128 float32x4_t;
typedef __m128i uint32x4_t;
typedef __m128i uint8x16_t;

static inline uint8x16_t vld1q_u8(const uint8_t* p) { return _mm_loadu_si128((const __m128i*)p); }
static inline uint32x4_t vld1q_u32(const uint32_t* p) { return _mm_loadu_si128((const __m128i*)p); }
static inline uint8x16_t vrev32q_u8(uint8x16_t v) { return _mm_shuffle_epi8(v, _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12)); }
static inline uint32x4_t vreinterpretq_u32_u8(uint8x16_t v) { return v; }
static inline float32x4_t vreinterpretq_f32_u32(uint32x4_t v) { return _mm_castsi128_ps(v); }
static inline uint32x4_t vreinterpretq_u32_f32(float32x4_t v) { return _mm_castps_si128(v); }
static inline float32x4_t vaddq_f32(float32x4_t a, float32x4_t b) { return _mm_add_ps(a, b); }
static inline float32x4_t vsubq_f32(float32x4_t a, float32x4_t b) { return _mm_sub_ps(a, b); }
static inline float32x4_t vmulq_f32(float32x4_t a, float32x4_t b) { return _mm_mul_ps(a, b); }
static inline float32x4_t vfmaq_f32(float32x4_t a, float32x4_t b, float32x4_t c) { return _mm_fmadd_ps(b, c, a); }
#define vmulq_laneq_f32(a, v, l) _mm_mul_ps((a), _mm_shuffle_ps((v), (v), _MM_SHUFFLE(l, l, l, l)))
#define vfmaq_laneq_f32(acc, a, v, l) _mm_fmadd_ps((a), _mm_shuffle_ps((v), (v), _MM_SHUFFLE(l, l, l, l)), (acc))
static inline uint32x4_t vcgtq_f32(float32x4_t a, float32x4_t b) { return _mm_castps_si128(_mm_cmpgt_ps(a, b)); }
static inline uint32x4_t vandq_u32(uint32x4_t a, uint32x4_t b) { return _mm_and_si128(a, b); }
static inline uint32x4_t vorrq_u32(uint32x4_t a, uint32x4_t b) { return _mm_or_si128(a, b); }
static inline uint32x4_t vbicq_u32(uint32x4_t a, uint32x4_t b) { return _mm_andnot_si128(b, a); }
static inline uint32x4_t vbslq_u32(uint32x4_t m, uint32x4_t a, uint32x4_t b) { return _mm_blendv_epi8(b, a, m); }
static inline uint32x4_t vdupq_n_u32(uint32_t v) { return _mm_set1_epi32((int)v); }
static inline uint32x4_t vceqzq_u32(uint32x4_t a) { return _mm_cmpeq_epi32(a, _mm_setzero_si128()); }
static inline uint32x4_t vceqq_u32(uint32x4_t a, uint32x4_t b) { return _mm_cmpeq_epi32(a, b); }
static inline uint32x4_t vmaxq_u32(uint32x4_t a, uint32x4_t b) { return _mm_max_epu32(a, b); }
static inline uint32_t vmaxvq_u32(uint32x4_t a)
{
    a = _mm_max_epu32(a, _mm_shuffle_epi32(a, 0x4E));
    a = _mm_max_epu32(a, _mm_shuffle_epi32(a, 0xB1));
    return (uint32_t)_mm_cvtsi128_si32(a);
}
static inline uint32_t vminvq_u32(uint32x4_t a)
{
    a = _mm_min_epu32(a, _mm_shuffle_epi32(a, 0x4E));
    a = _mm_min_epu32(a, _mm_shuffle_epi32(a, 0xB1));
    return (uint32_t)_mm_cvtsi128_si32(a);
}
#define vgetq_lane_u32(a, l) ((uint32_t)_mm_extract_epi32((a), (l)))
#define vsetq_lane_u32(x, a, l) _mm_insert_epi32((a), (int)(x), (l))
#define vcopyq_laneq_u32(a, d, b, s) _mm_insert_epi32((a), _mm_extract_epi32((b), (s)), (d))
#endif
