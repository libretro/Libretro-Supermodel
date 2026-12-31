/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 ** FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 ** details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * SCSPKernels.c
 *
 * The plain ones and what the vector ones in SCSPVector.h are made of. Each set is compiled
 * for its instructions only, whatever the build is for, and is chosen when the program runs.
 */

#include <string.h>

#include <libretro.h>
#include <retro_inline.h>

#include "SCSPKernels.h"
#include "CPU/VectorTargets.h"

#define SIGN(bits, value)  ((INT32)((UINT32)(value) << (32 - (bits))) >> (32 - (bits)))
#define MIN(a, b)       ((a) < (b) ? (a) : (b))
#define MAX(a, b)       ((a) > (b) ? (a) : (b))

/*
 * C
 */

static void sum_c(UINT32 *to, const INT32 *base, const scsp_term_t *terms, int num_terms, int count)
{
   int i, k;

   if (base)
      memcpy(to, base, (size_t)count * sizeof(*to));
   else
      memset(to, 0, (size_t)count * sizeof(*to));
   for (k = 0; k < num_terms; k++)
   {
      const INT32 *x = terms[k].x;
      const INT32 y  = terms[k].y;
      for (i = 0; i < count; i++)
         to[i] += (UINT32)(y * (x[i] >> 12)) + (UINT32)((y * (x[i] & 0xFFF)) >> 12);
   }
}

static void hold_c(INT32 *to, const UINT32 *sum, int mode, int count)
{
   int i;

   switch (mode)
   {
      case SCSP_HOLD:
      case SCSP_HOLD_DOUBLE:
         for (i = 0; i < count; i++)
         {
            const INT32 v = SIGN(26, sum[i]) * (1 + mode);
            to[i] = MAX(-0x800000, MIN(0x7FFFFF, v));
         }
         break;
      case SCSP_WRAP_DOUBLE:
         for (i = 0; i < count; i++)
            to[i] = SIGN(24, sum[i] << 1);
         break;
      default:
         for (i = 0; i < count; i++)
            to[i] = SIGN(24, sum[i]);
         break;
   }
}

static void unpack_c(INT32 *to, const UINT16 *from, int count)
{
   int i;

   for (i = 0; i < count; i++)
   {
      const int exponent = (from[i] >> 11) & 15;
      UINT32 number      = from[i] & 0x7FF;

      if (exponent < 12)
         number |= 0x800;
      number <<= 19;
      if (from[i] & 0x8000)
         number ^= 0xC0000000u;
      to[i] = (INT32)number >> (8 + MIN(exponent, 11));
   }
}

static void pack_c(UINT16 *to, const INT32 *from, int count)
{
   int i;

   for (i = 0; i < count; i++)
   {
      const INT32 x = from[i];
      UINT32 bits   = (UINT32)(x ^ (x >> 31)) | 0x400;
      int exponent  = 0;

      for (; !(bits & 0x400000); bits <<= 1)
         exponent++;
      to[i] = (UINT16)(((x >> (11 - MIN(exponent, 11))) & 0x87FF) | exponent << 11);
   }
}

static void effect_c(INT32 *left, INT32 *right, const INT32 *from, const INT32 *volume, int count)
{
   int i;

   for (i = 0; i < count; i++)
   {
      left[i]  += ((from[i] >> 8) * volume[0]) >> 14;
      right[i] += ((from[i] >> 8) * volume[1]) >> 14;
   }
}

static void mix_c(INT32 *to, const INT16 *from, INT32 volume, int count)
{
   int i;

   for (i = 0; i < count; i++)
      to[i] += (from[i] * volume) >> 14;
}

static void send_c(INT32 *to, const INT16 *from, int shift, int count)
{
   int i;

   for (i = 0; i < count; i++)
      to[i] += (from[i] * 16) >> shift;
}

static void finish_c(INT16 *out, const INT32 *left, const INT32 *right, const INT32 *added, int count)
{
   int i;

   for (i = 0; i < count; i++)
   {
      const INT32 l  = left[i] + added[0];
      const INT32 r  = right[i] + added[1];
      out[2 * i]     = (INT16)MAX(-32768, MIN(32767, l));
      out[2 * i + 1] = (INT16)MAX(-32768, MIN(32767, r));
   }
}

static void wave_c(INT16 *to, const scsp_wave_t *wave, int count)
{
   const UINT32 invert = wave->invert;
   const UINT32 step   = wave->step;
   const INT32 factor  = wave->factor;
   const int shift     = wave->shift;
   UINT32 phase        = wave->phase;
   int i;

   if (wave->is_8bit)
      for (i = 0; i < count; i++, phase += step)
      {
         const UINT32 at   = wave->start + (phase >> 14);
         const INT32 part  = (INT32)((phase >> 8) & 0x3F);
         const UINT32 word = (UINT32)wave->ram[at >> 1] << 16 | wave->ram[(at >> 1) + 1];
         const UINT32 two  = word << ((at & 1) * 8);
         const INT32 a     = (INT16)((two >> 16 & 0xFF00) ^ invert);
         const INT32 b     = (INT16)((two >> 8 & 0xFF00) ^ invert);
         to[i] = (INT16)((((a * (0x40 - part) + b * part) >> 6) * factor) >> shift);
      }
   else
      for (i = 0; i < count; i++, phase += step)
      {
         const UINT16 *from = &wave->ram[wave->start + (phase >> 14)];
         const INT32 part   = (INT32)((phase >> 8) & 0x3F);
         const INT32 a      = (INT16)(from[0] ^ invert);
         const INT32 b      = (INT16)(from[1] ^ invert);
         to[i] = (INT16)((((a * (0x40 - part) + b * part) >> 6) * factor) >> shift);
      }
}

static const scsp_kernels_t kernels_c =
{
   "C", sum_c, hold_c, unpack_c, pack_c, effect_c, mix_c, send_c, finish_c, wave_c
};

/*
 * SSE2, and SSE4.1 which has a minimum and maximum for it
 */

#define SSE_SET16(n)       _mm_set1_epi32((INT32)((UINT32)(n) & 0xFFFF))
#define SSE_LOG2(v)        _mm_sub_epi32(_mm_srli_epi32(_mm_castps_si128(_mm_cvtepi32_ps(v)), 23), _mm_set1_epi32(127))
/* With at most 24 bits that count this is exact */
#define SSE_SHL_EACH(v, n) \
   _mm_cvttps_epi32(_mm_mul_ps(_mm_cvtepi32_ps(v), _mm_castsi128_ps(_mm_slli_epi32(_mm_add_epi32(n, _mm_set1_epi32(127)), 23))))
#define SSE_LOWER(v)       _mm_packs_epi32(_mm_srai_epi32(_mm_slli_epi32(v, 16), 16), _mm_setzero_si128())
#define SSE_LOAD16(p)      _mm_loadl_epi64((const __m128i *)(const void *)(p))

#if defined(HAVE_KERNELS_SSE2)
#define KERNEL(name)       name##_sse2
#define KERNEL_NAME        "SSE2"
#define TARGET             FOR_TARGET("sse2")
#define V                  __m128i
#define WIDTH              4
#define LOAD(p)            _mm_loadu_si128((const __m128i *)(const void *)(p))
#define STORE(p, v)        _mm_storeu_si128((__m128i *)(void *)(p), v)
#define LOAD16(p)          _mm_srai_epi32(_mm_unpacklo_epi16(SSE_LOAD16(p), SSE_LOAD16(p)), 16)
#define LOAD16U(p)         _mm_unpacklo_epi16(SSE_LOAD16(p), _mm_setzero_si128())
#define STORE16(p, v)      _mm_storel_epi64((__m128i *)(void *)(p), SSE_LOWER(v))
#define SET(n)             _mm_set1_epi32(n)
#define SET16(n)           SSE_SET16(n)
#define MUL16(a, b)        _mm_madd_epi16(a, b)
#define ADD(a, b)          _mm_add_epi32(a, b)
#define SUB(a, b)          _mm_sub_epi32(a, b)
#define AND(a, b)          _mm_and_si128(a, b)
#define OR(a, b)           _mm_or_si128(a, b)
#define XOR(a, b)          _mm_xor_si128(a, b)
#define SHL(v, n)          _mm_slli_epi32(v, n)
#define SHR(v, n)          _mm_srli_epi32(v, n)
#define SAR(v, n)          _mm_srai_epi32(v, n)
#define SAR_BY(v, n)       _mm_sra_epi32(v, _mm_cvtsi32_si128(n))
#define SHL_EACH(v, n)     SSE_SHL_EACH(v, n)
#define GREATER(a, b)      _mm_cmpgt_epi32(a, b)
#define CHOOSE(m, a, b)    _mm_or_si128(_mm_and_si128(m, a), _mm_andnot_si128(m, b))
#define MIN_S(a, b)        min_sse2(a, b)
#define MAX_S(a, b)        max_sse2(a, b)
#define LOG2(v)            SSE_LOG2(v)
#define STEREO(l, r)       _mm_or_si128(_mm_and_si128(l, _mm_set1_epi32(0xFFFF)), _mm_slli_epi32(r, 16))
#define DONE()             ((void)0)

TARGET static INLINE __m128i min_sse2(__m128i a, __m128i b)
{
   const __m128i greater = _mm_cmpgt_epi32(a, b);
   return CHOOSE(greater, b, a);
}

TARGET static INLINE __m128i max_sse2(__m128i a, __m128i b)
{
   const __m128i greater = _mm_cmpgt_epi32(a, b);
   return CHOOSE(greater, a, b);
}

#define WAVE               wave_c
#include "SCSPVector.h"
#undef CHOOSE
#endif

#if defined(HAVE_KERNELS_SSE41)
#define KERNEL(name)       name##_sse41
#define KERNEL_NAME        "SSE4.1"
#define TARGET             FOR_TARGET("sse4.1")
#define V                  __m128i
#define WIDTH              4
#define LOAD(p)            _mm_loadu_si128((const __m128i *)(const void *)(p))
#define STORE(p, v)        _mm_storeu_si128((__m128i *)(void *)(p), v)
#define LOAD16(p)          _mm_cvtepi16_epi32(SSE_LOAD16(p))
#define LOAD16U(p)         _mm_cvtepu16_epi32(SSE_LOAD16(p))
#define STORE16(p, v)      _mm_storel_epi64((__m128i *)(void *)(p), SSE_LOWER(v))
#define SET(n)             _mm_set1_epi32(n)
#define SET16(n)           SSE_SET16(n)
#define MUL16(a, b)        _mm_madd_epi16(a, b)
#define ADD(a, b)          _mm_add_epi32(a, b)
#define SUB(a, b)          _mm_sub_epi32(a, b)
#define AND(a, b)          _mm_and_si128(a, b)
#define OR(a, b)           _mm_or_si128(a, b)
#define XOR(a, b)          _mm_xor_si128(a, b)
#define SHL(v, n)          _mm_slli_epi32(v, n)
#define SHR(v, n)          _mm_srli_epi32(v, n)
#define SAR(v, n)          _mm_srai_epi32(v, n)
#define SAR_BY(v, n)       _mm_sra_epi32(v, _mm_cvtsi32_si128(n))
#define SHL_EACH(v, n)     SSE_SHL_EACH(v, n)
#define GREATER(a, b)      _mm_cmpgt_epi32(a, b)
#define MIN_S(a, b)        _mm_min_epi32(a, b)
#define MAX_S(a, b)        _mm_max_epi32(a, b)
#define LOG2(v)            SSE_LOG2(v)
#define STEREO(l, r)       _mm_blend_epi16(l, _mm_slli_epi32(r, 16), 0xAA)
#define DONE()             ((void)0)
#define WAVE               wave_c
#include "SCSPVector.h"
#endif

/*
 * AVX2. AVX itself has nothing for integers, and AVX-512 is not any faster: what is left of
 * the time is mostly spent on other things.
 */

#if defined(HAVE_KERNELS_AVX2)
#define KERNEL(name)       name##_avx2
#define KERNEL_NAME        "AVX2"
#define TARGET             FOR_TARGET("avx2")
#define V                  __m256i
#define WIDTH              8
#define LOAD(p)            _mm256_loadu_si256((const __m256i *)(const void *)(p))
#define STORE(p, v)        _mm256_storeu_si256((__m256i *)(void *)(p), v)
#define LOAD16(p)          _mm256_cvtepi16_epi32(_mm_loadu_si128((const __m128i *)(const void *)(p)))
#define LOAD16U(p)         _mm256_cvtepu16_epi32(_mm_loadu_si128((const __m128i *)(const void *)(p)))
#define STORE16(p, v) \
   _mm_storeu_si128((__m128i *)(void *)(p), _mm256_castsi256_si128(_mm256_permute4x64_epi64( \
         _mm256_packus_epi32(_mm256_and_si256(v, _mm256_set1_epi32(0xFFFF)), _mm256_setzero_si256()), 0x08)))
#define SET(n)             _mm256_set1_epi32(n)
#define SET16(n)           _mm256_set1_epi32((INT32)((UINT32)(n) & 0xFFFF))
#define MUL16(a, b)        _mm256_madd_epi16(a, b)
#define ADD(a, b)          _mm256_add_epi32(a, b)
#define SUB(a, b)          _mm256_sub_epi32(a, b)
#define AND(a, b)          _mm256_and_si256(a, b)
#define OR(a, b)           _mm256_or_si256(a, b)
#define XOR(a, b)          _mm256_xor_si256(a, b)
#define SHL(v, n)          _mm256_slli_epi32(v, n)
#define SHR(v, n)          _mm256_srli_epi32(v, n)
#define SAR(v, n)          _mm256_srai_epi32(v, n)
#define SAR_BY(v, n)       _mm256_sra_epi32(v, _mm_cvtsi32_si128(n))
#define SHL_EACH(v, n)     _mm256_sllv_epi32(v, n)
#define GREATER(a, b)      _mm256_cmpgt_epi32(a, b)
#define MIN_S(a, b)        _mm256_min_epi32(a, b)
#define MAX_S(a, b)        _mm256_max_epi32(a, b)
#define LOG2(v) \
   _mm256_sub_epi32(_mm256_srli_epi32(_mm256_castps_si256(_mm256_cvtepi32_ps(v)), 23), _mm256_set1_epi32(127))
#define STEREO(l, r)       _mm256_blend_epi16(l, _mm256_slli_epi32(r, 16), 0xAA)
#define DONE()             _mm256_zeroupper()
#define WAVE               wave_avx2

TARGET static void wave_avx2(INT16 *to, const scsp_wave_t *wave, int count)
{
   const __m256i start  = _mm256_set1_epi32((INT32)wave->start);
   const __m256i invert = _mm256_set1_epi16((INT16)wave->invert);
   const __m256i factor = _mm256_set1_epi32(wave->factor);
   const __m128i shift  = _mm_cvtsi32_si128(wave->shift);
   const __m256i step   = _mm256_set1_epi32((INT32)(wave->step * 8));
   const __m256i ones   = _mm256_set1_epi32(1);
   /* 0x40 - part in the lower half and part in the upper one are this much for each, and 0x40 */
   const __m256i pair   = _mm256_set1_epi32(0xFFFF);
   __m256i phase        = _mm256_add_epi32(_mm256_set1_epi32((INT32)wave->phase),
         _mm256_mullo_epi32(_mm256_set1_epi32((INT32)wave->step), _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7)));
   int i;

   for (i = 0; i < count; i += 8)
   {
      const __m256i at   = _mm256_add_epi32(start, _mm256_srli_epi32(phase, 14));
      const __m256i part = _mm256_and_si256(_mm256_srli_epi32(phase, 8), _mm256_set1_epi32(0x3F));
      const __m256i by   = _mm256_add_epi32(_mm256_mullo_epi32(part, pair), _mm256_set1_epi32(0x40));
      __m256i two, sample;

      if (wave->is_8bit)
      {
         /* The upper byte of a word is the first */
         two = _mm256_i32gather_epi32((const int *)(const void *)wave->ram, _mm256_srli_epi32(at, 1), 2);
         two = _mm256_or_si256(_mm256_slli_epi32(two, 16), _mm256_srli_epi32(two, 16));
         two = _mm256_sllv_epi32(two, _mm256_slli_epi32(_mm256_and_si256(at, ones), 3));
         two = _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi32(two, 16), _mm256_set1_epi32(0xFF00)),
               _mm256_and_si256(_mm256_slli_epi32(two, 8), _mm256_set1_epi32((INT32)0xFF000000)));
      }
      else
         two = _mm256_i32gather_epi32((const int *)(const void *)wave->ram, at, 2);
      sample = _mm256_srai_epi32(_mm256_madd_epi16(_mm256_xor_si256(two, invert), by), 6);
      sample = _mm256_sra_epi32(_mm256_madd_epi16(sample, factor), shift);
      _mm_storeu_si128((__m128i *)(void *)(to + i), _mm256_castsi256_si128(_mm256_permute4x64_epi64(
                  _mm256_packs_epi32(sample, sample), 0x08)));
      phase  = _mm256_add_epi32(phase, step);
   }
   DONE();
}

#include "SCSPVector.h"
#endif

/*
 * NEON
 */

#if defined(HAVE_KERNELS_NEON)
#define KERNEL(name)       name##_neon
#define KERNEL_NAME        "NEON"
#define TARGET
#define V                  int32x4_t
#define WIDTH              4
#define LOAD(p)            vld1q_s32((const int32_t *)(const void *)(p))
#define STORE(p, v)        vst1q_s32((int32_t *)(void *)(p), v)
#define LOAD16(p)          vmovl_s16(vld1_s16((const int16_t *)(p)))
#define LOAD16U(p)         vreinterpretq_s32_u32(vmovl_u16(vld1_u16((const uint16_t *)(p))))
#define STORE16(p, v)      vst1_s16((int16_t *)(void *)(p), vmovn_s32(v))
#define SET(n)             vdupq_n_s32(n)
#define SET16(n)           vdupq_n_s32(n)
#define MUL16(a, b)        vmulq_s32(a, b)
#define ADD(a, b)          vaddq_s32(a, b)
#define SUB(a, b)          vsubq_s32(a, b)
#define AND(a, b)          vandq_s32(a, b)
#define OR(a, b)           vorrq_s32(a, b)
#define XOR(a, b)          veorq_s32(a, b)
#define SHL(v, n)          vshlq_n_s32(v, n)
#define SHR(v, n)          vreinterpretq_s32_u32(vshrq_n_u32(vreinterpretq_u32_s32(v), n))
#define SAR(v, n)          vshrq_n_s32(v, n)
#define SAR_BY(v, n)       vshlq_s32(v, vdupq_n_s32(-(n)))
#define SHL_EACH(v, n)     vshlq_s32(v, n)
#define GREATER(a, b)      vreinterpretq_s32_u32(vcgtq_s32(a, b))
#define MIN_S(a, b)        vminq_s32(a, b)
#define MAX_S(a, b)        vmaxq_s32(a, b)
#define LOG2(v)            vsubq_s32(vdupq_n_s32(31), vclzq_s32(v))
#define STEREO(l, r)       vsliq_n_s32(l, r, 16)
#define DONE()             ((void)0)
#define WAVE               wave_c
#include "SCSPVector.h"
#endif

const scsp_kernels_t *scsp_kernels(UINT64 cpu)
{
#if defined(HAVE_KERNELS_NEON)
   (void)cpu;
   return &kernels_neon;
#else
#if defined(HAVE_KERNELS_AVX2)
   if (cpu & RETRO_SIMD_AVX2)
      return &kernels_avx2;
#endif
#if defined(HAVE_KERNELS_SSE41)
   if (cpu & RETRO_SIMD_SSE4)
      return &kernels_sse41;
#endif
#if defined(HAVE_KERNELS_SSE2)
   if (cpu & RETRO_SIMD_SSE2)
      return &kernels_sse2;
#endif
   (void)cpu;
   return &kernels_c;
#endif
}
