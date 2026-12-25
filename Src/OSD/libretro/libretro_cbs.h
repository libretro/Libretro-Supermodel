#ifndef __LIBRETRO_CBS_H
#define __LIBRETRO_CBS_H

#include <retro_common_api.h>

#include "libretro.h"

RETRO_BEGIN_DECLS

/* What the frontend gave the core. log_cb is there from retro_init() on. */
extern retro_video_refresh_t video_cb;
extern retro_environment_t environ_cb;
extern retro_audio_sample_t audio_cb;
extern retro_audio_sample_batch_t audio_batch_cb;
extern retro_input_poll_t input_poll_cb;
extern retro_input_state_t input_state_cb;
extern retro_log_printf_t log_cb;
extern struct retro_hw_render_callback hw_render;

RETRO_END_DECLS

#endif
