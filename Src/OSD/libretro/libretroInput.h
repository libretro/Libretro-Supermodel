#ifndef INCLUDED_LIBRETROINPUT_H
#define INCLUDED_LIBRETROINPUT_H

#include "Inputs/InputDevices.h"

RETRO_BEGIN_DECLS

/* What the core knows that the devices depend on */
extern bool g_joypad_enabled[INPUT_NUM_JOYS];    /* the device of the port is not None */
extern bool g_star_wars_invert_x;   /* the game is set up as the Upright cabinet */

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROINPUT_H */
