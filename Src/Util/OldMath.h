/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
 **
 ** This file is part of Supermodel.
 **
 ** Supermodel is free software: you can redistribute it and/or modify it under
 ** the terms of the GNU General Public License as published by the Free 
 ** Software Foundation, either version 3 of the License, or (at your option)
 ** any later version.
 **
 ** Supermodel is distributed in the hope that it will be useful, but WITHOUT
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * OldMath.h
 *
 * The functions of math.h that Visual Studio has had since 2013. For files that
 * use them, after math.h.
 */

#ifndef INCLUDED_OLDMATH_H
#define INCLUDED_OLDMATH_H

#if defined(_MSC_VER) && _MSC_VER < 1800
#include <float.h>

#define logb(x) _logb(x)

static double trunc(double x)
{
   return x < 0.0 ? ceil(x) : floor(x);
}

/* To the even one of two that are as near */
static double nearbyint(double x)
{
   const double below = floor(x);
   const double part  = x - below;

   return part > 0.5 || (part == 0.5 && fmod(below, 2.0) != 0.0) ? below + 1.0 : below;
}

#ifdef OLDMATH_LOGARITHMS
static double log2(double x)
{
   return log(x) / 0.69314718055994530942;
}

/* log(1 + x). What is lost of a small x in the sum is made up for. */
static double log1p(double x)
{
   const double sum = 1.0 + x;

   return sum == 1.0 || sum - 1.0 == sum ? x : log(sum) * x / (sum - 1.0);
}

/* exp(x) - 1, likewise */
static double expm1(double x)
{
   const double power = exp(x);

   if (power == 1.0)
      return x;
   if (x > 1.0 || x < -1.0 || x != x)
      return power - 1.0;
   return (power - 1.0) * x / log(power);
}
#endif
#endif

#endif  /* INCLUDED_OLDMATH_H */
