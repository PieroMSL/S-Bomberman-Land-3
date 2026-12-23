// Straight C++ translations of VU1 code images with the pipeline timing resolved ahead of time.
// src/lib/vu/aot/vu1_fast_<hash>.inc is generated from the user's own disc by tools/gen_vu1_fast.py.
#include "ps2_vu1_fast.h"

#include <cmath>
#include <cstring>
#include <limits>

#include <immintrin.h>

#ifdef _MSC_VER
// The runtime is built with /fp:fast. Nothing here may be reordered or fused behind our back: madd()/msub() say
// where a fused operation is used.
#pragma float_control(precise, on)
#pragma fp_contract(off)
#endif

namespace
{
    // Runaway guard: past this many pairs a backward branch hands over to the interpreter and its cycle budget.
    [[maybe_unused]] constexpr uint64_t kPairLimit = 4u * 1024u * 1024u;
    constexpr float kMax = std::numeric_limits<float>::max();

    // The VU has no Inf/NaN: those bit patterns read as the largest number with the same sign. Denormals read as
    // zero through MXCSR.DAZ.
    inline __m128 cl(__m128 v)
    {
        __m128i bits = _mm_castps_si128(v);
        bits = _mm_min_epi32(bits, _mm_set1_epi32(0x7F7FFFFF));
        bits = _mm_min_epu32(bits, _mm_set1_epi32(static_cast<int>(0xFF7FFFFFu)));
        return _mm_castsi128_ps(bits);
    }

    // Denormal to signed zero, for the instructions that do not go through an arithmetic unit.
    inline __m128 flush(__m128 v) { return _mm_mul_ps(v, _mm_set1_ps(1.0f)); }

    // Fused, as /fp:fast makes the interpreter compute it, so both engines produce the same bits. (The hardware
    // rounds the product first; the difference is the last bit of the result.)
    inline __m128 madd(__m128 acc, __m128 a, __m128 b) { return _mm_fmadd_ps(a, b, acc); }
    inline __m128 msub(__m128 acc, __m128 a, __m128 b) { return _mm_fnmadd_ps(a, b, acc); }

    inline __m128 ftoi(__m128 v, float scale)
    {
        const __m128 scaled = _mm_mul_ps(v, _mm_set1_ps(scale));
        const __m128i over = _mm_castps_si128(_mm_cmpge_ps(scaled, _mm_set1_ps(2147483648.0f)));
        return _mm_castsi128_ps(_mm_xor_si128(_mm_cvttps_epi32(scaled), over));
    }

    inline uint32_t clipFlags(__m128 fs, __m128 ft)
    {
        const __m128i w = _mm_castps_si128(_mm_shuffle_ps(ft, ft, 0xFF));
        const __m128i magnitude = _mm_and_si128(w, _mm_set1_epi32(0x7FFFFFFF));
        // A zero or denormal w compares as the largest denormal, 0x007FFFFF.
        const __m128i limit = _mm_max_epi32(magnitude, _mm_set1_epi32(0x007FFFFF));
        const __m128i v = _mm_castps_si128(fs);
        const __m128 above = _mm_castsi128_ps(_mm_cmpgt_epi32(v, limit));
        const __m128 below = _mm_castsi128_ps(
            _mm_cmpgt_epi32(_mm_xor_si128(v, _mm_set1_epi32(static_cast<int>(0x80000000u))), limit));
        return static_cast<uint32_t>(_mm_movemask_ps(_mm_unpacklo_ps(above, below))) |
               ((static_cast<uint32_t>(_mm_movemask_ps(_mm_unpackhi_ps(above, below))) & 3u) << 4);
    }

    // Zero and sign flags of the MAC register. Overflow and underflow bits are not produced: the generator only
    // accepts images whose flag readers test the zero/sign bits.
    inline uint32_t macFlags(__m128 result, uint32_t lanes)
    {
        static constexpr uint8_t kReverse[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
        const uint32_t zero = static_cast<uint32_t>(_mm_movemask_ps(_mm_cmpeq_ps(result, _mm_setzero_ps()))) & lanes;
        const uint32_t sign = static_cast<uint32_t>(_mm_movemask_ps(result)) & lanes;
        return kReverse[zero] | (static_cast<uint32_t>(kReverse[sign]) << 4);
    }

    template <int Lane>
    inline int32_t lane16(__m128 v)
    {
        return static_cast<int16_t>(_mm_extract_epi16(_mm_castps_si128(v), Lane * 2));
    }

    inline float bitsToFloat(uint32_t bits)
    {
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }

    inline float vuDiv(__m128 a, __m128 b)
    {
        const float num = _mm_cvtss_f32(a), den = _mm_cvtss_f32(b);
        if (den == 0.0f)
            return std::signbit(num) != std::signbit(den) ? -kMax : kMax;
        return num / den;
    }

    inline float vuSqrt(__m128 a)
    {
        return _mm_cvtss_f32(_mm_sqrt_ss(_mm_and_ps(a, _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)))));
    }

    inline float vuRsqrt(__m128 a, __m128 b)
    {
        const float num = _mm_cvtss_f32(a), den = vuSqrt(b);
        if (den == 0.0f)
            return std::signbit(num) ? -kMax : kMax;
        return num / den;
    }

    inline float vuRcp(__m128 a)
    {
        const float value = _mm_cvtss_f32(a);
        return value != 0.0f ? 1.0f / value : value * 1.0f;
    }

    inline float vuLength(__m128 a, bool reciprocal)
    {
        const __m128 s = _mm_mul_ps(a, a);
        const float sum = _mm_cvtss_f32(s) + _mm_cvtss_f32(_mm_shuffle_ps(s, s, 0x55)) +
                          _mm_cvtss_f32(_mm_shuffle_ps(s, s, 0xAA));
        const float length = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(sum)));
        return reciprocal && length != 0.0f ? 1.0f / length : length;
    }
}

#ifdef _MSC_VER
#pragma warning(disable : 4102 4189) // labels and flag history the translated blocks may not use
#endif

// 600f...: SLPM_626.43 (all of the story and the minigames). The others: BATTLES.ELF.
#if __has_include("aot/vu1_fast_600f9fbcce5093ea.inc")
#include "aot/vu1_fast_600f9fbcce5093ea.inc"
#define BL3_VU_FAST_HAVE_600f9fbcce5093ea 1
#endif
#if __has_include("aot/vu1_fast_1e89823cf184d2dd.inc")
#include "aot/vu1_fast_1e89823cf184d2dd.inc"
#define BL3_VU_FAST_HAVE_1e89823cf184d2dd 1
#endif
#if __has_include("aot/vu1_fast_15ee51e294c2d937.inc")
#include "aot/vu1_fast_15ee51e294c2d937.inc"
#define BL3_VU_FAST_HAVE_15ee51e294c2d937 1
#endif
#if __has_include("aot/vu1_fast_609f40a0582bede5.inc")
#include "aot/vu1_fast_609f40a0582bede5.inc"
#define BL3_VU_FAST_HAVE_609f40a0582bede5 1
#endif
#if __has_include("aot/vu1_fast_85deef17dc64adcb.inc")
#include "aot/vu1_fast_85deef17dc64adcb.inc"
#define BL3_VU_FAST_HAVE_85deef17dc64adcb 1
#endif
#if __has_include("aot/vu1_fast_d7b3161097d4798d.inc")
#include "aot/vu1_fast_d7b3161097d4798d.inc"
#define BL3_VU_FAST_HAVE_d7b3161097d4798d 1
#endif
#if __has_include("aot/vu1_fast_c198457df15b957f.inc")
#include "aot/vu1_fast_c198457df15b957f.inc"
#define BL3_VU_FAST_HAVE_c198457df15b957f 1
#endif
#if __has_include("aot/vu1_fast_e22003591724108f.inc")
#include "aot/vu1_fast_e22003591724108f.inc"
#define BL3_VU_FAST_HAVE_e22003591724108f 1
#endif
#if __has_include("aot/vu1_fast_5ac3b5836cbbae71.inc")
#include "aot/vu1_fast_5ac3b5836cbbae71.inc"
#define BL3_VU_FAST_HAVE_5ac3b5836cbbae71 1
#endif
#if __has_include("aot/vu1_fast_dc22c9f0e6579729.inc")
#include "aot/vu1_fast_dc22c9f0e6579729.inc"
#define BL3_VU_FAST_HAVE_dc22c9f0e6579729 1
#endif
#if __has_include("aot/vu1_fast_bdb69a6472a57987.inc")
#include "aot/vu1_fast_bdb69a6472a57987.inc"
#define BL3_VU_FAST_HAVE_bdb69a6472a57987 1
#endif

Vu1FastProgram vu1FastLookup(uint64_t imageHash)
{
#if defined(BL3_VU_FAST_HAVE_600f9fbcce5093ea)
    if (imageHash == 0x600f9fbcce5093eaull)
        return &vu1Fast_600f9fbcce5093ea;
#endif
#if defined(BL3_VU_FAST_HAVE_1e89823cf184d2dd)
    if (imageHash == 0x1e89823cf184d2ddull)
        return &vu1Fast_1e89823cf184d2dd;
#endif
#if defined(BL3_VU_FAST_HAVE_15ee51e294c2d937)
    if (imageHash == 0x15ee51e294c2d937ull)
        return &vu1Fast_15ee51e294c2d937;
#endif
#if defined(BL3_VU_FAST_HAVE_609f40a0582bede5)
    if (imageHash == 0x609f40a0582bede5ull)
        return &vu1Fast_609f40a0582bede5;
#endif
#if defined(BL3_VU_FAST_HAVE_85deef17dc64adcb)
    if (imageHash == 0x85deef17dc64adcbull)
        return &vu1Fast_85deef17dc64adcb;
#endif
#if defined(BL3_VU_FAST_HAVE_d7b3161097d4798d)
    if (imageHash == 0xd7b3161097d4798dull)
        return &vu1Fast_d7b3161097d4798d;
#endif
#if defined(BL3_VU_FAST_HAVE_c198457df15b957f)
    if (imageHash == 0xc198457df15b957full)
        return &vu1Fast_c198457df15b957f;
#endif
#if defined(BL3_VU_FAST_HAVE_e22003591724108f)
    if (imageHash == 0xe22003591724108full)
        return &vu1Fast_e22003591724108f;
#endif
#if defined(BL3_VU_FAST_HAVE_5ac3b5836cbbae71)
    if (imageHash == 0x5ac3b5836cbbae71ull)
        return &vu1Fast_5ac3b5836cbbae71;
#endif
#if defined(BL3_VU_FAST_HAVE_dc22c9f0e6579729)
    if (imageHash == 0xdc22c9f0e6579729ull)
        return &vu1Fast_dc22c9f0e6579729;
#endif
#if defined(BL3_VU_FAST_HAVE_bdb69a6472a57987)
    if (imageHash == 0xbdb69a6472a57987ull)
        return &vu1Fast_bdb69a6472a57987;
#endif
    (void)imageHash;
    return nullptr;
}
