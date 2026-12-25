#ifndef INCLUDED_LIBRETROCONFIG_H
#define INCLUDED_LIBRETROCONFIG_H

#include <stdint.h>

#include "Util/Config.h"

RETRO_BEGIN_DECLS

void config_set_defaults(config_t *config);

/*
 * The controls of the RetroPad for a game with the inputs (enum game_inputs).
 * They go over what Supermodel.ini has, which is why an older one does not
 * matter. Only the driving layout depends on an option.
 */
void config_apply_layouts(config_t *config, uint32_t inputs);
void config_apply_driving_layout(config_t *config);

RETRO_END_DECLS

#endif  /* INCLUDED_LIBRETROCONFIG_H */
