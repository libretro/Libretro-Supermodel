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
 * Mat4.h
 *
 * 4x4 matrices as OpenGL takes them: 16 floats, one column after the other.
 */

#ifndef INCLUDED_MAT4_H
#define INCLUDED_MAT4_H

#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define mat4_copy(m, from) memcpy((m), (from), 16 * sizeof(float))

/* These set @m */
void mat4_identity(float *m);
void mat4_ortho(float *m, float left, float right, float bottom, float top, float near_val, float far_val);
void mat4_perspective(float *m, float fov_y_degrees, float aspect, float z_near, float z_far);
/* A frustum without a far plane, for reverse z: the near plane is at depth 1
 * and infinity at 0 */
void mat4_frustum_rz(float *m, float left, float right, float bottom, float top, float near_val);

/* These multiply @m by another one, which is applied before it */
void mat4_mult(float *m, const float *b);
void mat4_translate(float *m, float x, float y, float z);
void mat4_scale(float *m, float x, float y, float z);

#ifdef __cplusplus
}
#endif

#endif  /* INCLUDED_MAT4_H */
