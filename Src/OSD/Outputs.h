#ifndef INCLUDED_OUTPUTS_H
#define INCLUDED_OUTPUTS_H

#include <stdint.h>

#include <retro_common_api.h>

RETRO_BEGIN_DECLS

/* The lamps, the drive board commands and the billboard digits of the cabinet */
enum output
{
   OUTPUT_PAUSE = 0,
   OUTPUT_LAMP_START,
   OUTPUT_LAMP_VIEW1,
   OUTPUT_LAMP_VIEW2,
   OUTPUT_LAMP_VIEW3,
   OUTPUT_LAMP_VIEW4,
   OUTPUT_LAMP_LEADER,
   OUTPUT_RAW_DRIVE,
   OUTPUT_RAW_LAMPS,
   OUTPUT_BILLBOARD1,
   OUTPUT_BILLBOARD2,
   OUTPUT_BILLBOARD3,
   OUTPUT_BILLBOARD4,
   OUTPUT_BILLBOARD5,
   NUM_OUTPUTS
};

typedef struct outputs
{
   uint8_t values[NUM_OUTPUTS];   /* by enum output */
} outputs_t;

RETRO_END_DECLS

#endif  /* INCLUDED_OUTPUTS_H */
