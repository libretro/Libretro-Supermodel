/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2011 Bart Trzynadlowski, Nik Henson 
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
 * Namco22Link.c
 *
 * The C139: see Namco22Link.h. Its registers:
 *
 *    0   read: bit 1 something came in, bit 2 nothing is being sent. Written: an interrupt is
 *        acknowledged, and without bit 1 what came in is seen.
 *    1   interrupts that are off: bit 1 for what comes in, bit 2 for what is sent. One that
 *        there was is off after it.
 *    2   bit 0: words of the RAM get bit 1 as their ninth
 *    5   words to be sent, which starts it. When it is done this is 0.
 *    6   where in the ring what comes in goes, and
 *    7   what is sent is. Both move on, and stay in their half of the RAM.
 */

#include <string.h>

#include <retro_miscellaneous.h>

#include "Namco22Link.h"

#define IRQ_RECEIVED 2
#define IRQ_SENT     4

#define HALF         (NAMCO22_LINK_WORDS / 2)

static void put16(UINT8 *to, UINT32 value)
{
   to[0] = (UINT8)value;
   to[1] = (UINT8)(value >> 8);
}

static UINT32 get16(const UINT8 *from)
{
   return from[0] | ((UINT32)from[1] << 8);
}

/******************************************************************************
 The chip
******************************************************************************/

UINT16 namco22_link_read_ram(const namco22_link_t *link, unsigned index)
{
   return link->state.ram[index & (NAMCO22_LINK_WORDS - 1)];
}

void namco22_link_write_ram(namco22_link_t *link, unsigned index, UINT32 data, UINT32 mask)
{
   const UINT16 *reg = link->state.reg;
   UINT16 *word      = &link->state.ram[index & (NAMCO22_LINK_WORDS - 1)];

   *word = (UINT16)((*word & ~(mask & 0x1FF)) | (data & mask & 0x1FF));
   if ((reg[2] & 1) && (mask & 0xFF))
      *word = (UINT16)((*word & 0xFF) | (reg[2] & 2) << 7);
}

UINT16 namco22_link_read(const namco22_link_t *link, unsigned reg)
{
   const namco22_link_state_t *s = &link->state;

   reg &= 7;
   if (reg == 0)
      return (UINT16)((s->received ? 2 : 0) | (s->sending ? 0 : 4));
   if (reg == 5 && !s->sending)
      return 0;
   return s->reg[reg];
}

/* How many bytes at the start of @data the oldest blocks have, of which there are to be @room less */
static UINT32 oldest(const UINT8 *data, UINT32 size, UINT32 room)
{
   UINT32 at = 0;

   while (at < room && at < size)
      at += 2 + 2 * get16(&data[at]);
   return MIN(at, size);
}

static void transmit(namco22_link_state_t *s)
{
   const UINT32 count = s->reg[5] & 0x1FF;
   const UINT32 half  = s->reg[7] & HALF;
   const UINT32 size  = 2 + 2 * count;
   UINT8 *to;
   UINT32 i;

   if (s->sent_size + size > NAMCO22_LINK_BLOCK)
   {
      const UINT32 lost = oldest(s->sent, s->sent_size, s->sent_size + size - NAMCO22_LINK_BLOCK);
      s->sent_size     -= lost;
      memmove(s->sent, s->sent + lost, s->sent_size);
   }
   to            = &s->sent[s->sent_size];
   s->sent_size += size;
   put16(to, count);
   for (i = 0; i < count; i++)
      put16(&to[2 + 2 * i], s->ram[half | ((s->reg[7] + i) & (HALF - 1))]);
   /* Time Crisis II sets it for the first piece of a long message only */
   s->reg[7]     = (UINT16)((s->reg[7] & ~(HALF - 1)) | ((s->reg[7] + count) & (HALF - 1)));
}

/* The next one of those that wait goes to the ring in the RAM */
static void receive_block(namco22_link_state_t *s)
{
   const UINT8 *from  = &s->waiting[s->waiting_from];
   const UINT32 count = get16(from);
   UINT32 i;

   for (i = 0; i < count; i++)
      s->ram[HALF | ((s->reg[6] + i) & (HALF - 1))] = (UINT16)(get16(&from[2 + 2 * i]) & 0x1FF);
   s->reg[6]        = (UINT16)((s->reg[6] & ~(HALF - 1)) | ((s->reg[6] + count) & (HALF - 1)));
   s->received      = 1;
   s->waiting_from += 2 + 2 * count;
   s->waiting_size -= 2 + 2 * count;
   if (!s->waiting_size)
      s->waiting_from = 0;
}

void namco22_link_write(namco22_link_t *link, unsigned reg, UINT32 data, UINT32 mask)
{
   namco22_link_state_t *s = &link->state;

   reg &= 7;
   s->reg[reg] = (UINT16)((s->reg[reg] & ~mask) | (data & mask));
   if (reg == 0)
   {
      s->requests = 0;
      if (!(s->reg[0] & 2))
         s->received = 0;
   }
   else if (reg == 1)
      s->reg[1] &= 0xF;
   else if (reg == 5 && (s->reg[5] & 0x1FF) && !s->sending)
   {
      transmit(s);
      s->sending = 1;
   }
}

bool namco22_link_run(namco22_link_t *link, bool irq_enabled)
{
   namco22_link_state_t *s = &link->state;
   unsigned causes         = 0;

   if (s->sending)
      s->sending--;
   if (!s->received && s->waiting_size)
      receive_block(s);
   if (s->received)
      causes |= IRQ_RECEIVED;
   if (!s->sending)
      causes |= IRQ_SENT;
   causes &= ~(unsigned)s->reg[1];
   if (!causes || !irq_enabled)
      return false;
   s->reg[1]  |= (UINT16)causes;
   s->requests = 1;
   return true;
}

/******************************************************************************
 The cable
******************************************************************************/

/* Whether data that are complete have come in, for the chip to receive */
static bool is_data(const UINT8 *data, UINT32 size)
{
   UINT32 at = 0;

   while (at + 2 <= size && get16(&data[at]) < 0x200)
      at += 2 + 2 * get16(&data[at]);
   return at == size;
}

static void take(void *object, const UINT8 *data, UINT32 size, bool is_previous)
{
   namco22_link_state_t *s = &((namco22_link_t *)object)->state;

   (void)is_previous;
   if (!size || size > NAMCO22_LINK_BLOCK || !is_data(data, size))
      return;
   if (s->waiting_from + s->waiting_size + size > sizeof(s->waiting))
   {
      UINT32 lost = 0;
      if (s->waiting_size + size > sizeof(s->waiting))
         lost            = oldest(&s->waiting[s->waiting_from], s->waiting_size, s->waiting_size + size - sizeof(s->waiting));
      s->waiting_size   -= lost;
      memmove(s->waiting, &s->waiting[s->waiting_from + lost], s->waiting_size);
      s->waiting_from    = 0;
   }
   memcpy(&s->waiting[s->waiting_from + s->waiting_size], data, size);
   s->waiting_size      += size;
}

static const UINT8 *give(void *object, UINT32 *size)
{
   namco22_link_state_t *s = &((namco22_link_t *)object)->state;

   *size                   = s->sent_size;
   s->sent_size            = 0;
   return s->sent;
}

static const net_ring_calls_t calls = { give, take };

void namco22_link_exchange(namco22_link_t *link)
{
   net_ring_exchange(&link->ring);
}

/******************************************************************************
 Setup and states
******************************************************************************/

typedef struct game_link
{
   const char *name;
   const char *family;
   enum namco22_link_wiring wiring;
} game_link_t;

static const game_link_t games[] =
{
   { "acedrive",    "acedrive",    NAMCO22_LINK_RING },
   { "victlap",     "victlap",     NAMCO22_LINK_RING },
   { "cybrcomm",    "cybrcomm",    NAMCO22_LINK_RING },
   { "cybrcycc",    "cybrcycc",    NAMCO22_LINK_RING },
   { "raverace",    "raverace",    NAMCO22_LINK_RING },
   { "ridgera2",    "ridgera2",    NAMCO22_LINK_RING },
   { "tokyowar",    "tokyowar",    NAMCO22_LINK_RING },
   { "ridgerac3m",  "ridgerac3m",  NAMCO22_LINK_SCREENS },
   { "driveyes",    "driveyes",    NAMCO22_LINK_SCREENS },
   { "timecrs2",    "timecrs2",    NAMCO22_LINK_SIDES },
   { "timecrs2v2b", "timecrs2",    NAMCO22_LINK_SIDES }
};

static const game_link_t *find_game(const char *name, const char *parent)
{
   unsigned i;

   for (i = 0; i < ARRAY_SIZE(games); i++)
      if (!strcmp(name, games[i].name))
         return &games[i];
   for (i = 0; i < ARRAY_SIZE(games); i++)
      if (!strcmp(parent, games[i].name))
         return &games[i];
   return NULL;
}

const char *namco22_link_family(const char *name, const char *parent)
{
   const game_link_t *game = find_game(name, parent);
   return game ? game->family : NULL;
}

/* Those who watch have a number as well */
static unsigned find_place(const namco22_link_t *link)
{
   const unsigned number = net_ring_number(&link->ring);

   return link->wiring == NAMCO22_LINK_RING ? 0 : MIN(number, link->ring.cabinets - 1);
}

void namco22_link_connect(namco22_link_t *link, const char *name, const char *parent, unsigned cabinets)
{
   const game_link_t *game = find_game(name, parent);

   link->wiring            = game ? game->wiring : NAMCO22_LINK_RING;
   link->ring.calls        = &calls;
   link->ring.board        = link;
   link->ring.name         = "C139";
   link->ring.wiring       = link->wiring == NAMCO22_LINK_SCREENS ? NET_RING_FIRST : NET_RING_PREVIOUS;
   link->ring.part_most    = NAMCO22_LINK_BLOCK;
   link->ring.parts        = link->state.parts[0];
   link->ring.part_sizes   = link->state.part_sizes;
   net_ring_connect(&link->ring, game ? game->family : NULL, cabinets);
   link->place             = find_place(link);
}

bool namco22_link_has_moved(const namco22_link_t *link)
{
   return link->place != find_place(link);
}

void namco22_link_reset(namco22_link_t *link)
{
   namco22_link_state_t *s    = &link->state;

   memset(s->reg, 0, sizeof(s->reg));
   s->reg[1]                  = 0xF;
   s->received                = 0;
   s->sending                 = 0;
   s->requests                = 0;
   s->sent_size               = 0;
   s->waiting_from            = 0;
   s->waiting_size            = 0;
   link->ring.state.is_linked = 0;
   net_ring_unplug(&link->ring, "");
}

void namco22_link_save_state(const namco22_link_t *link, blockfile_t *file)
{
   blockfile_new_block(file, "Namco C139 2", "");
   blockfile_write(file, &link->state, sizeof(link->state));
   blockfile_write(file, &link->ring.state, sizeof(link->ring.state));
}

void namco22_link_load_state(namco22_link_t *link, blockfile_t *file)
{
   namco22_link_state_t *s = &link->state;
   const UINT32 number     = link->ring.state.ring;

   if (!blockfile_find_block(file, "Namco C139 2"))
   {
      namco22_link_reset(link);
      return;
   }
   blockfile_read(file, s, sizeof(*s));
   blockfile_read(file, &link->ring.state, sizeof(link->ring.state));
   /* It could come from elsewhere */
   s->waiting_from         = MIN(s->waiting_from, sizeof(s->waiting));
   s->waiting_size         = MIN(s->waiting_size, sizeof(s->waiting) - s->waiting_from);
   if (!is_data(&s->waiting[s->waiting_from], s->waiting_size))
      s->waiting_size      = 0;
   if (s->sent_size > sizeof(s->sent) || !is_data(s->sent, s->sent_size))
      s->sent_size         = 0;
   net_ring_check_state(&link->ring, number);
}
