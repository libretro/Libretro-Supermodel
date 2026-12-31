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
 * SCSPKernels.h
 *
 * What the SCSP does to many samples at once, in C and with the vector instructions of the
 * CPU that it runs on. All give the same, to the bit.
 */

#ifndef INCLUDED_SCSPKERNELS_H
#define INCLUDED_SCSPKERNELS_H

#include <boolean.h>

#include "Types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Kernels write whole vectors: there is room for a count that is a multiple of this. Only
 * finish() and what goes to 16 bits is exact. */
#define SCSP_VECTOR 8

typedef struct scsp_term
{
   const INT32 *x;      /* 24 bits */
   INT32 y;             /* 13 bits, 1.12 */
} scsp_term_t;

/* What a slot plays while nothing of it changes and it is all in one piece */
typedef struct scsp_wave
{
   const UINT16 *ram;
   UINT32 start;        /* in bytes if they are of 8 bits, or else in words */
   UINT32 phase, step;  /* from there on, 18.14 */
   UINT32 invert;       /* the bits that are turned around */
   INT32 factor;        /* the volume, 7 bits, */
   int shift;           /* and what the product is shifted to the right */
   bool is_8bit;
} scsp_wave_t;

/* How a sum of the DSP is taken from its 26 bits to 24 */
enum
{
   SCSP_HOLD = 0,       /* held within them */
   SCSP_HOLD_DOUBLE,
   SCSP_WRAP_DOUBLE,    /* cut off */
   SCSP_WRAP
};

typedef struct scsp_kernels
{
   const char *name;

   /* to = base + the products of the terms. No @base is 0. */
   void (*sum)(UINT32 *to, const INT32 *base, const scsp_term_t *terms, int num_terms, int count);
   void (*hold)(INT32 *to, const UINT32 *sum, int mode, int count);
   /* The floating point numbers of the RAM */
   void (*unpack)(INT32 *to, const UINT16 *from, int count);
   void (*pack)(UINT16 *to, const INT32 *from, int count);
   /* left and right += the upper 16 bits of from * volume, 1.14 */
   void (*effect)(INT32 *left, INT32 *right, const INT32 *from, const INT32 *volume, int count);
   /* to += from * volume, 1.14; to += from * 16 >> shift */
   void (*mix)(INT32 *to, const INT16 *from, INT32 volume, int count);
   void (*send)(INT32 *to, const INT16 *from, int shift, int count);
   /* Both channels and what is added to them, held within 16 bits */
   void (*finish)(INT16 *out, const INT32 *left, const INT32 *right, const INT32 *added, int count);
   /* Each sample is between two of the wave. This one, too, reads and writes whole vectors, and a word more. */
   void (*wave)(INT16 *to, const scsp_wave_t *wave, int count);
} scsp_kernels_t;

/* The best ones for a CPU with the features @cpu, of cpu_features_get() */
const scsp_kernels_t *scsp_kernels(UINT64 cpu);

#ifdef __cplusplus
}
#endif

#endif	/* INCLUDED_SCSPKERNELS_H */
