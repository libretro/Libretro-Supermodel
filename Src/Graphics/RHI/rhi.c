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
 * rhi.c
 *
 * Which renderer the "supermodel_renderer" core option means. Everything a
 * build has is in the table; the OpenGL renderer is not, as New3D draws with
 * it directly.
 */

#include <math.h>
#include <string.h>

#include "rhi.h"

const rhi_backend_t *g_rhi = NULL;

static const rhi_backend_t *const rhi_backends[] =
{
#ifdef HAVE_METAL
   &rhi_backend_metal,
#endif
#ifdef HAVE_VULKAN
   &rhi_backend_vulkan,
#endif
#ifdef HAVE_D3D12
   &rhi_backend_d3d12,
#endif
#ifdef HAVE_D3D11
   &rhi_backend_d3d11,
#endif
#ifdef HAVE_D3D9
   &rhi_backend_d3d9,
#endif
#ifdef HAVE_DEKO3D
   &rhi_backend_deko3d,
#endif
#ifdef HAVE_ARB2
   &rhi_backend_arb2,
#endif
   NULL
};

/* Whether a backend can run in this frontend, as far as that is known without a
 * context */
static bool rhi_there(const rhi_backend_t *backend)
{
#ifdef HAVE_DEKO3D
   if (backend == &rhi_backend_deko3d)
      return rhi_deko3d_library();
#endif
   (void)backend;
   return true;
}

const rhi_backend_t *rhi_select(const char *option, retro_environment_t env, retro_log_printf_t log)
{
   unsigned preferred = RETRO_HW_CONTEXT_NONE;
   unsigned i;

   if (option && strcmp(option, "auto") && strcmp(option, "opengl"))
   {
      for (i = 0; rhi_backends[i]; i++)
      {
         if (!strcmp(option, rhi_backends[i]->name) && rhi_there(rhi_backends[i]))
            return rhi_backends[i];
      }
      log(RETRO_LOG_WARN, "[Supermodel] This build has no renderer \"%s\"; choosing one.\n", option);
   }
   else if (option && !strcmp(option, "opengl"))
      return NULL;

   /* The frontend writes its driver's context whether or not it returns true:
    * false means that it cannot switch drivers. */
   env(RETRO_ENVIRONMENT_GET_PREFERRED_HW_RENDER, &preferred);
   log(RETRO_LOG_INFO, "[Supermodel] Renderer on auto, the frontend prefers context type %u.\n", preferred);
   for (i = 0; rhi_backends[i]; i++)
   {
      if (rhi_backends[i]->context_type == (enum retro_hw_context_type)preferred
            && rhi_there(rhi_backends[i]))
         return rhi_backends[i];
   }
   return NULL;
}

void rhi_quad_indices(uint16_t *indices)
{
   static const uint8_t corners[6] = { 1, 0, 2, 0, 2, 3 };
   unsigned i;

   for (i = 0; i < RHI_QUAD_INDICES; i++)
      indices[i] = (uint16_t)(i / 6 * 4 + corners[i % 6]);
}

float rhi_depth_from_log(float stored)
{
   return (float)pow(2.0, ((double)stored - 1.0) * 40.0);
}
