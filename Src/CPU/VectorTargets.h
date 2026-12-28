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
 * VectorTargets.h
 *
 * Which vector instructions there can be functions for, whatever the build is for: they are
 * chosen when the program runs, by cpu_features_get(). FOR_TARGET() goes before each of them.
 */

#ifndef INCLUDED_VECTORTARGETS_H
#define INCLUDED_VECTORTARGETS_H

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#if defined(_MSC_VER) && !defined(__clang__)
/* Visual C++ makes any instruction that is asked for, as far as it knows it */
#if _MSC_VER >= 1500
#define HAVE_KERNELS_SSE2
#define HAVE_KERNELS_SSE41
#endif
#if _MSC_VER >= 1800
#define HAVE_KERNELS_AVX2
#endif
#define FOR_TARGET(name)
#elif defined(_MSC_VER)
/* Clang in its place only has those that the build is for */
#if defined(__SSE2__)
#define HAVE_KERNELS_SSE2
#endif
#if defined(__SSE4_1__)
#define HAVE_KERNELS_SSE41
#endif
#if defined(__AVX2__)
#define HAVE_KERNELS_AVX2
#endif
#define FOR_TARGET(name)
#elif defined(__clang__) || __GNUC__ > 4 || (__GNUC__ == 4 && __GNUC_MINOR__ >= 9)
#define HAVE_KERNELS_SSE2
#define HAVE_KERNELS_SSE41
/* GCC for Windows takes the stack to be aligned to 32 bytes when it is not. It only gets
 * there if it runs out of registers, which it does not do with optimization. */
#if !defined(_WIN32) || defined(__clang__) || defined(__OPTIMIZE__)
#define HAVE_KERNELS_AVX2
#endif
#if defined(__i386__)
#define FOR_TARGET(name) __attribute__((target(name), force_align_arg_pointer))
#else
#define FOR_TARGET(name) __attribute__((target(name)))
#endif
#endif
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__aarch64__) || defined(_M_ARM64)
/* The build needs it anyway */
#define HAVE_KERNELS_NEON
#endif

#if defined(HAVE_KERNELS_AVX2)
#include <immintrin.h>
#elif defined(HAVE_KERNELS_SSE41)
#include <smmintrin.h>
#elif defined(HAVE_KERNELS_SSE2)
#include <emmintrin.h>
#elif defined(HAVE_KERNELS_NEON)
#include <arm_neon.h>
#endif

#endif  /* INCLUDED_VECTORTARGETS_H */
