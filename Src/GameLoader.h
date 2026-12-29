#ifndef INCLUDED_GAMELOADER_H
#define INCLUDED_GAMELOADER_H

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>
#include <retro_common_api.h>

#include "Game.h"

RETRO_BEGIN_DECLS

/*
 * The ROMs of a game: the regions Games.xml defines for it, in the archives
 * they are in. The archives stay open and are read when a region is.
 */
typedef struct rom_set rom_set_t;

/*
 * Finds which game of Games.xml the archive has. The text of Games.xml has to be
 * from malloc() and is freed. If the game needs its parent's ROMs too, they are
 * in the archive named after the parent next to it. NULL if the archive has no
 * game whose ROMs are all there.
 */
rom_set_t *rom_set_open(game_t *game, char *xml, size_t xml_size,
      const char *xml_name, const char *zip_path);
void rom_set_close(rom_set_t *set);

/*
 * Turns a set of optional patches of the game on or off, before the regions are read
 * that it changes. It is ignored if these are not of the version that it is for. False
 * if the game has no such set.
 */
bool rom_set_choose_patches(rom_set_t *set, const char *name, bool active);

/* The size of a region, 0 if the game has none */
size_t rom_set_region_size(const rom_set_t *set, const char *region);

/*
 * Reads a region straight to where it goes and applies its patches. What is past
 * the capacity is left out. False if a file can't be read and the region is
 * required; one that is not is of size 0 from then on.
 */
bool rom_set_read_region(rom_set_t *set, const char *region, uint8_t *dest,
      size_t capacity);

/*
 * The same for a region of words, 1, 2 or 4 bytes each with the lowest first, which then
 * are in the order of the host. One that is @needed has to be there: an error is logged if it is not.
 */
bool rom_set_load_region(rom_set_t *set, const char *region, void *dest, size_t capacity, size_t word, bool needed);

/*
 * Custom music: tracks that play in place of the MPEG ROM's.
 *
 * <games>
 *  <game name="...">
 *    <track mpeg_rom_start_offset="" file_start_offset="0" filepath="song1.mp3" />
 *    <track mpeg_rom_start_offset="" file_start_offset="0x1000" filepath="song2.mp3" />
 *  </game>
 * </games>
 */
void load_custom_music(const char *xml_path, const game_t *game);

RETRO_END_DECLS

#endif  /* INCLUDED_GAMELOADER_H */
