#ifndef _LIBRETRO_GUI_H_
#define _LIBRETRO_GUI_H_

#include "../../Model3/Model3.h"

// In-game timing overlay: drawn over the finished frame before it is submitted.
void Libretro_InitOverlay(const char* glslVersion);
void Libretro_ShutdownOverlay();
struct LibretroFrontendTimings
{
    float engineMs = 0.0f;
    float audioSubmitMs = 0.0f;
    float overlayMs = 0.0f;
    float otherMs = 0.0f;
    float coreMs = 0.0f;
    float presentMs = 0.0f;
    float retroRunMs = 0.0f;
    float worstRetroRunMs = 0.0f;
    float actualFps = 0.0f;
};

void Libretro_DrawTimingOverlay(const FrameTimings& t,
                                const LibretroFrontendTimings& frontend,
                                int displayW, int displayH,
                                double framesPerSecond,
                                float gpuMs = 0.0f);

#endif