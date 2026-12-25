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
 ** ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 ** FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License for
 ** more details.
 **
 ** You should have received a copy of the GNU General Public License along
 ** with Supermodel.  If not, see <http://www.gnu.org/licenses/>.
 **/

/*
 * Mat4.c
 *
 * 4x4 matrices as OpenGL takes them.
 */

#include <math.h>

#include "Mat4.h"

void mat4_identity(float *m)
{
   memset(m, 0, 16 * sizeof(*m));
   m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void mat4_ortho(float *m, float left, float right, float bottom, float top, float near_val, float far_val)
{
   memset(m, 0, 16 * sizeof(*m));
   m[0]  =  2.0f / (right - left);
   m[5]  =  2.0f / (top - bottom);
   m[10] = -2.0f / (far_val - near_val);
   m[12] = -(right + left) / (right - left);
   m[13] = -(top + bottom) / (top - bottom);
   m[14] = -(far_val + near_val) / (far_val - near_val);
   m[15] =  1.0f;
}

void mat4_perspective(float *m, float fov_y_degrees, float aspect, float z_near, float z_far)
{
   const float y_max = (float)tan(fov_y_degrees * (float)(3.14159265358979323846 / 360.0));
   const float x_max = y_max * aspect;

   memset(m, 0, 16 * sizeof(*m));
   m[0]  = 2.0f / (x_max + x_max);
   m[5]  = 2.0f / (y_max + y_max);
   m[10] = -(z_far + z_near) / (z_far - z_near);
   m[11] = -1.0f;
   m[14] = -(2.0f * z_far * z_near) / (z_far - z_near);
}

void mat4_frustum_rz(float *m, float left, float right, float bottom, float top, float near_val)
{
   memset(m, 0, 16 * sizeof(*m));
   m[0]  = 2.0f / (right - left);
   m[5]  = 2.0f / (top - bottom);
   m[8]  = (right + left) / (right - left);
   m[9]  = (top + bottom) / (top - bottom);
   m[11] = -1.0f;
   m[14] = near_val;
}

void mat4_mult(float *m, const float *b)
{
   int i;

   for (i = 0; i < 4; i++)
   {
      const float m0 = m[i], m1 = m[4 + i], m2 = m[8 + i], m3 = m[12 + i];

      m[i]      = m0 * b[0]  + m1 * b[1]  + m2 * b[2]  + m3 * b[3];
      m[4 + i]  = m0 * b[4]  + m1 * b[5]  + m2 * b[6]  + m3 * b[7];
      m[8 + i]  = m0 * b[8]  + m1 * b[9]  + m2 * b[10] + m3 * b[11];
      m[12 + i] = m0 * b[12] + m1 * b[13] + m2 * b[14] + m3 * b[15];
   }
}

void mat4_translate(float *m, float x, float y, float z)
{
   int i;

   for (i = 0; i < 4; i++)
      m[12 + i] = m[i] * x + m[4 + i] * y + m[8 + i] * z + m[12 + i];
}

void mat4_scale(float *m, float x, float y, float z)
{
   int i;

   for (i = 0; i < 4; i++)
   {
      m[i]     *= x;
      m[4 + i] *= y;
      m[8 + i] *= z;
   }
}
