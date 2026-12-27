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
 * AlwaysInline.h
 *
 * For functions that are made again for each of several constants: they have to be inlined,
 * large or not.
 */

#ifndef INCLUDED_ALWAYSINLINE_H
#define INCLUDED_ALWAYSINLINE_H

#include <retro_inline.h>

#if defined(_MSC_VER)
#define ALWAYS_INLINE __forceinline
#elif defined(__GNUC__)
#define ALWAYS_INLINE __inline__ __attribute__((always_inline))
#else
#define ALWAYS_INLINE INLINE
#endif

#endif  /* INCLUDED_ALWAYSINLINE_H */
