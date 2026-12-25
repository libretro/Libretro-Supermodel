/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011-2012 Bart Trzynadlowski, Nik Henson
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
 * GLSLVersion.h
 *
 * What a GLSL shader of the core starts with: its #version line and, for
 * OpenGL ES, the default precisions. Each is a string constant.
 */

#ifndef INCLUDED_GLSLVERSION_H
#define INCLUDED_GLSLVERSION_H

#if defined(ANDROID) || defined(CORE_GLES) || defined(HAVE_GLES)

#define GLSL_ES_VERSION          "#version 300 es\n"
#define GLSL_ES_FLOAT            "precision highp float;\n"
#define GLSL_ES_INT              "precision highp int;\n"
#define GLSL_ES_SAMPLER_UINT     "precision highp usampler2D;\n"
#define GLSL_ES_SAMPLER_INT      "precision highp isampler2D;\n"
#define GLSL_ES_ANDROID          "#define ANDROID 1\n"

#define GLSL_VERSION_2D          GLSL_ES_VERSION GLSL_ES_FLOAT GLSL_ES_INT
#define GLSL_VERSION_3D          GLSL_ES_VERSION GLSL_ES_FLOAT
#define GLSL_VERSION_POSTPROCESS GLSL_ES_VERSION GLSL_ES_FLOAT
#define GLSL_VERSION_3D_ADVANCED GLSL_ES_VERSION GLSL_ES_FLOAT GLSL_ES_SAMPLER_UINT GLSL_ES_SAMPLER_INT GLSL_ES_ANDROID
#define GLSL_VERSION_R3D         GLSL_VERSION_3D_ADVANCED
#define GLSL_VERSION_R3D_FRAGMENT \
   GLSL_ES_VERSION GLSL_ES_INT GLSL_ES_SAMPLER_UINT GLSL_ES_SAMPLER_INT GLSL_ES_ANDROID "precision mediump float;\n"
#define GLSL_VERSION_IMGUI       "#version 300 es"

#else

#define GLSL_VERSION_2D           "#version 410 core\n"
#define GLSL_VERSION_3D           "#version 410 core\n"
#define GLSL_VERSION_POSTPROCESS  "#version 410 core\n"
#define GLSL_VERSION_3D_ADVANCED  "#version 410 core\n"
#define GLSL_VERSION_R3D          "#version 410 core\n"
#define GLSL_VERSION_R3D_FRAGMENT "#version 410 core\n"
#define GLSL_VERSION_IMGUI        "#version 410"

#endif

#endif  /* INCLUDED_GLSLVERSION_H */
