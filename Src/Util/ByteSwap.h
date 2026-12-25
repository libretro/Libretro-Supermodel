#ifndef INCLUDED_BYTESWAP_H
#define INCLUDED_BYTESWAP_H

#include <stddef.h>
#include <stdint.h>

#include <retro_common_api.h>

RETRO_BEGIN_DECLS

/* Reverse the bytes of each half-word or word. The size is in bytes. */
void byte_swap16(uint8_t *data, size_t size);
void byte_swap32(uint8_t *data, size_t size);

RETRO_END_DECLS

#endif  /* INCLUDED_BYTESWAP_H */
