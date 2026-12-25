#ifndef INCLUDED_UTIL_BMPFILE_H
#define INCLUDED_UTIL_BMPFILE_H

#include <stdint.h>

#include <boolean.h>
#include <retro_common_api.h>

RETRO_BEGIN_DECLS

/* The formats of textures, in the order of the numbers the Real3D has for them
 * but for the first two. One pixel is 16 bits, except for RGBA8's. */
enum bmp_format
{
   BMP_FORMAT_RGBA8 = 0,
   BMP_FORMAT_T1RGB5_OPAQUE,  /* format 0 without its transparency */
   BMP_FORMAT_T1RGB5,         /* TRRR RRGG GGGB BBBB, T is transparent */
   BMP_FORMAT_A4L4_LOW,       /* xxxx xxxx AAAA LLLL */
   BMP_FORMAT_L4A4_LOW,       /* xxxx xxxx LLLL AAAA */
   BMP_FORMAT_A4L4_HIGH,      /* AAAA LLLL xxxx xxxx */
   BMP_FORMAT_L4A4_HIGH,      /* LLLL AAAA xxxx xxxx */
   BMP_FORMAT_L8_LOW,         /* xxxx xxxx LLLL LLLL, 0xFF is transparent */
   BMP_FORMAT_L8_HIGH,        /* LLLL LLLL xxxx xxxx */
   BMP_FORMAT_RGBA4,          /* RRRR GGGG BBBB AAAA */
   BMP_FORMAT_L4_0,           /* xxxx xxxx xxxx LLLL, 0xF is transparent */
   BMP_FORMAT_L4_1,           /* xxxx xxxx LLLL xxxx */
   BMP_FORMAT_L4_2,           /* xxxx LLLL xxxx xxxx */
   BMP_FORMAT_L4_3            /* LLLL xxxx xxxx xxxx */
};

/*
 * Writes a picture as a 32-bit BMP file. The first row of the pixels is the
 * bottom one if bottom_up is set, the top one if not.
 */
bool bmp_write(const char *path, enum bmp_format format, const uint8_t *pixels,
      unsigned width, unsigned height, bool bottom_up);

RETRO_END_DECLS

#endif  /* INCLUDED_UTIL_BMPFILE_H */
