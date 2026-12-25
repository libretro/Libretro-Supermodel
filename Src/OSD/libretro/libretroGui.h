#ifndef _LIBRETRO_GUI_H_
#define _LIBRETRO_GUI_H_

#include "../../Model3/Model3.h"

// In-game timing overlay: drawn over the finished frame before it is submitted.
void Libretro_InitOverlay(const char* glslVersion);
void Libretro_ShutdownOverlay();
// Averages, in percent of the time from one frame to the next
struct LibretroFrontendTimings
{
    uint64_t frameIntervalTicks = 0;
    float engine = 0.0f;
    float audioSubmit = 0.0f;
    float overlay = 0.0f;
    float other = 0.0f;
    float core = 0.0f;
    float present = 0.0f;
    float retroRun = 0.0f;
    float worstRetroRun = 0.0f;
};

void Libretro_DrawTimingOverlay(const frame_timings_t& t,
                                const LibretroFrontendTimings& frontend,
                                int displayW, int displayH,
                                double framesPerSecond,
                                float gpuMs = 0.0f);

#endif