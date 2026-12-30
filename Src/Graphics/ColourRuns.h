/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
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
 * ColourRuns.h
 *
 * What is done to the colours of a run of pixels, which are 0x00RRGGBB: several of them at a time where the build
 * has the instructions for it. All results are the same without.
 */

#ifndef INCLUDED_COLOURRUNS_H
#define INCLUDED_COLOURRUNS_H

#include <retro_inline.h>
#include <retro_miscellaneous.h>

#include "Types.h"

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#define COLOURRUNS_SSE2
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__aarch64__) || defined(_M_ARM64)
#include <arm_neon.h>
#define COLOURRUNS_NEON
#endif

/* Each colour * @factor / 256, up to 255. @factors: a pixel each, 0 to MOST_LIGHT, from which on everything but 0 is
 * 255. */
#define MOST_LIGHT 0xFFFF

static INLINE void colour_scale_run(UINT32 *rgb, const INT32 *factors, int count)
{
   int i = 0;

#if defined(COLOURRUNS_SSE2)
   const __m128i zero = _mm_setzero_si128();
   const __m128i over = _mm_set1_epi16((short)0xFF00);

   for (; i + 4 <= count; i += 4)
   {
      const __m128i pixels = _mm_loadu_si128((const __m128i *)&rgb[i]);
      __m128i by           = _mm_loadu_si128((const __m128i *)&factors[i]);
      __m128i low, high;

      /* the lower halves, four times each. With a colour as the upper byte the product is 65536 times it. */
      by   = _mm_srai_epi32(_mm_slli_epi32(by, 16), 16);
      by   = _mm_packs_epi32(by, by);
      by   = _mm_unpacklo_epi16(by, by);
      low  = _mm_mulhi_epu16(_mm_unpacklo_epi8(zero, pixels), _mm_unpacklo_epi32(by, by));
      high = _mm_mulhi_epu16(_mm_unpackhi_epi8(zero, pixels), _mm_unpackhi_epi32(by, by));
      low  = _mm_subs_epu16(_mm_adds_epu16(low, over), over);
      high = _mm_subs_epu16(_mm_adds_epu16(high, over), over);
      _mm_storeu_si128((__m128i *)&rgb[i], _mm_packus_epi16(low, high));
   }
#elif defined(COLOURRUNS_NEON)
   for (; i + 2 <= count; i += 2)
   {
      const uint16x8_t pixels = vmovl_u8(vreinterpret_u8_u32(vld1_u32((const uint32_t *)&rgb[i])));
      const uint32x4_t low    = vmull_n_u16(vget_low_u16(pixels), (uint16_t)factors[i]);
      const uint32x4_t high   = vmull_n_u16(vget_high_u16(pixels), (uint16_t)factors[i + 1]);
      const uint16x8_t both   = vcombine_u16(vshrn_n_u32(low, 8), vshrn_n_u32(high, 8));
      vst1_u32((uint32_t *)&rgb[i], vreinterpret_u32_u8(vqmovn_u16(both)));
   }
#endif
   for (; i < count; i++)
   {
      const UINT32 factor = (UINT32)factors[i];
      const UINT32 r      = (rgb[i] >> 16) * factor >> 8;
      const UINT32 g      = (rgb[i] >> 8 & 0xFF) * factor >> 8;
      const UINT32 b      = (rgb[i] & 0xFF) * factor >> 8;
      rgb[i]              = MIN(r, 255) << 16 | MIN(g, 255) << 8 | MIN(b, 255);
   }
}

/* Each colour * its own of @factor, 0x00RRGGBB, + that of @added, which can be more than 8 bits, / 256. No sum is above
 * 65535. */
static INLINE void colour_mix_run(UINT32 *rgb, UINT32 factor, const UINT32 *added, int count)
{
   const UINT32 factor_r = factor >> 16;
   const UINT32 factor_g = factor >> 8 & 0xFF;
   const UINT32 factor_b = factor & 0xFF;
   int i                 = 0;

#if defined(COLOURRUNS_SSE2)
   const __m128i zero = _mm_setzero_si128();
   const __m128i by   = _mm_unpacklo_epi8(_mm_set1_epi32((int)factor), zero);
   const __m128i more = _mm_set_epi16(0, (short)added[0], (short)added[1], (short)added[2],
         0, (short)added[0], (short)added[1], (short)added[2]);

   for (; i + 4 <= count; i += 4)
   {
      const __m128i pixels = _mm_loadu_si128((const __m128i *)&rgb[i]);
      __m128i low          = _mm_mullo_epi16(_mm_unpacklo_epi8(pixels, zero), by);
      __m128i high         = _mm_mullo_epi16(_mm_unpackhi_epi8(pixels, zero), by);

      low  = _mm_srli_epi16(_mm_add_epi16(low, more), 8);
      high = _mm_srli_epi16(_mm_add_epi16(high, more), 8);
      _mm_storeu_si128((__m128i *)&rgb[i], _mm_packus_epi16(low, high));
   }
#elif defined(COLOURRUNS_NEON)
   const uint8x8_t by    = vreinterpret_u8_u32(vdup_n_u32(factor));
   const uint16x8_t more = vreinterpretq_u16_u32(vcombine_u32(
         vset_lane_u32(added[0], vdup_n_u32(added[1] << 16 | added[2]), 1),
         vset_lane_u32(added[0], vdup_n_u32(added[1] << 16 | added[2]), 1)));

   for (; i + 2 <= count; i += 2)
   {
      const uint8x8_t pixels = vreinterpret_u8_u32(vld1_u32((const uint32_t *)&rgb[i]));
      vst1_u32((uint32_t *)&rgb[i], vreinterpret_u32_u8(vshrn_n_u16(vmlal_u8(more, pixels, by), 8)));
   }
#endif
   for (; i < count; i++)
      rgb[i] = (((rgb[i] >> 16) * factor_r + added[0]) << 8 & 0xFF0000)
         | (((rgb[i] >> 8 & 0xFF) * factor_g + added[1]) & 0xFF00) | ((rgb[i] & 0xFF) * factor_b + added[2]) >> 8;
}

/* (a colour * @factor + that of @other * (256 - @factor)) / 256. @factor: 0 to 255 */
static INLINE void colour_blend_run(UINT32 *rgb, UINT32 other, UINT32 factor, int count)
{
   const UINT32 rest = 256 - factor;
   UINT32 added[3];

   added[0] = (other >> 16) * rest;
   added[1] = (other >> 8 & 0xFF) * rest;
   added[2] = (other & 0xFF) * rest;
   colour_mix_run(rgb, factor * 0x010101, added, count);
}

/* Each colour times its own of @factor, / 256 */
static INLINE void colour_multiply_run(UINT32 *rgb, UINT32 factor, int count)
{
   static const UINT32 nothing[3] = { 0, 0, 0 };
   colour_mix_run(rgb, factor, nothing, count);
}

#endif  /* INCLUDED_COLOURRUNS_H */
