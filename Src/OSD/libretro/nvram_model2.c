/**
 ** Supermodel
 ** A Sega Model 3 Arcade Emulator.
 ** Copyright 2003-2026 The Supermodel Team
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
 * nvram_model2.c
 *
 * The link settings of games of the Sega Model 1, Model 2 and System 32: see nvram_model2.h.
 *
 * A record has a checksum of 16 bits, the lower half first, and most have a second copy
 * behind it. All was found by changing the settings in the Service Menus.
 */

#include <stdlib.h>
#include <string.h>

#include <retro_miscellaneous.h>

#include "nvram_model2.h"

enum checksum
{
   CHECKSUM_CRC = 0,       /* CRC-16-CCITT */
   CHECKSUM_ADDED,         /* the same, but the polynomial is added, */
   CHECKSUM_ADDED_LONG,    /* and with 16 zeros at the end, too */
   CHECKSUM_SUM
};

/* How a role is written */
enum style
{
   STYLE_TYPE = 0,         /* none, master, slave, relay, and the number elsewhere */
   STYLE_CAR,              /* none, or the number, and then the relay */
   STYLE_CAR_BITS,         /* the same from bit 5 of a word on */
   STYLE_CAR_AND_MOST,     /* the number from 0 on, and the number of cabinets less 1 */
   STYLE_FLAGS,            /* the number of cabinets, whether it is alone, whether the master, the number from 0 on */
   STYLE_VIRTUAL_ON,       /* slave, master, none */
   STYLE_ROLE,             /* none, master, slave, relay: all others are the same */
   STYLE_LINK_AND_ROLE,    /* whether it is linked, and that */
   STYLE_ALONE,            /* whether it is alone, whether the master, and the number from 0 on elsewhere if there is one */
   STYLE_ID,               /* the number, 1 is the master and can be alone */
   STYLE_TYPE_AND_ID       /* relay, master, slave, and that number, 0 for the relay */
};

typedef struct record
{
   const char *family;
   const char *relay;
   const char *start;      /* what it begins with, NULL: the length of what the checksum is of, at 2 */
   uint8_t roles;
   uint8_t style;
   uint8_t link, number;   /* where the settings are, 0 for none */
   uint8_t checksum;
   uint8_t at;             /* where the checksum is, */
   uint8_t first, end;     /* and what it is of */
   uint16_t with;          /* the checksum has this over the bits that a CRC from 0 on has */
   uint16_t copy;          /* from one to the other, 0 for none */
   bool in_backup_ram;
   uint16_t place;         /* in it */
} record_t;

static const record_t records[] =
{
   { "daytona",  NULL,    "SEGA",     8, STYLE_TYPE,         0x0B, 0x0C, CHECKSUM_CRC,        8, 0x0A, 0x80, 0x0000, 0x80, true, 0 },
   /* Both the EEPROM and the backup RAM have them */
   { "daytona",  NULL,    "SEGA",     8, STYLE_TYPE,         0x0B, 0x0C, CHECKSUM_CRC,        8, 0x0A, 0x80, 0x0000, 0x00, false, 0 },
   { "indy500",  NULL,    "S32A",     8, STYLE_TYPE,         0x1E, 0x1F, CHECKSUM_ADDED,      8, 0x0A, 0x2C, 0x0000, 0x24, false, 0 },
   { "manxtt",   "Relay", NULL,       8, STYLE_TYPE,         0x0B, 0x0C, CHECKSUM_CRC,        0, 0x02, 0x38, 0x0000, 0x00, false, 0 },
   { "motoraid", "Live",  "S32A",     4, STYLE_TYPE,         0x1E, 0x1F, CHECKSUM_ADDED,      8, 0x0A, 0x2C, 0x0000, 0x24, false, 0 },
   { "overrev",  NULL,    "S32A",     4, STYLE_CAR_AND_MOST, 0x35, 0x36, CHECKSUM_ADDED_LONG, 8, 0x0A, 0x3B, 0x0000, 0x34, false, 0 },
   { "sgt24h",   NULL,    "S32A",     4, STYLE_FLAGS,        0x19, 0x1C, CHECKSUM_SUM,        8, 0x0A, 0x28, 0x0000, 0x20, false, 0 },
   { "skisuprg", NULL,    "S32A",     4, STYLE_TYPE,         0x20, 0x21, CHECKSUM_ADDED_LONG, 8, 0x0A, 0x30, 0x0000, 0x28, false, 0 },
   { "srallyc",  "Relay", NULL,       4, STYLE_CAR,          0x0B, 0x00, CHECKSUM_CRC,        0, 0x02, 0x24, 0x0000, 0x00, false, 0 },
   { "stcc",     "Relay", "SEGASTCb", 8, STYLE_CAR_BITS,     0x10, 0x00, CHECKSUM_CRC,        8, 0x10, 0x80, 0x8781, 0x00, false, 0 },
   { "von",      NULL,    "SEGA",     2, STYLE_VIRTUAL_ON,   0x22, 0x00, CHECKSUM_CRC,        8, 0x0C, 0x30, 0xB689, 0x3C, false, 0 },
   /* Here too */
   { "von",      NULL,    "SEGA",     2, STYLE_VIRTUAL_ON,   0x28, 0x00, CHECKSUM_CRC,     0x14, 0x16, 0x36, 0x1D39, 0x20C, true, 0 },
   { "waverunr", NULL,    "S32A",     4, STYLE_TYPE,         0x1E, 0x1F, CHECKSUM_ADDED,      8, 0x0A, 0x2C, 0x0000, 0x24, false, 0 },
   /* Of the Model 1, the EEPROM of which is that of the I/O board */
   { "vr",       "Live",  "SEGA",     8, STYLE_ROLE,         0x0C, 0x00, CHECKSUM_CRC,        8, 0x0A, 0x80, 0x0000, 0x00, true, 0xDC80 },
   { "vr",       "Live",  "SEGA",     8, STYLE_ROLE,         0x0C, 0x00, CHECKSUM_CRC,        8, 0x0A, 0x80, 0x0000, 0x00, false, 0 },
   { "wingwar",  NULL,    "S32A",     2, STYLE_LINK_AND_ROLE, 0x24, 0x25, CHECKSUM_CRC,       8, 0x0A, 0x42, 0x2746, 0x3C, true, 0xF800 },
   { "wingwar",  NULL,    "S32A",     2, STYLE_LINK_AND_ROLE, 0x24, 0x25, CHECKSUM_CRC,       8, 0x0A, 0x42, 0x2746, 0x3C, false, 0 },
   /* Of the System 32 */
   { "f1lap",    "Relay", "S32A",     8, STYLE_TYPE_AND_ID,  0x24, 0x25, CHECKSUM_CRC,        8, 0x0A, 0x3B, 0x8E99, 0x3C, false, 0 },
   { "orunners", NULL,    "S32A",     4, STYLE_ALONE,        0x20, 0x22, CHECKSUM_CRC,        8, 0x0A, 0x42, 0x1FC8, 0x3C, false, 0 },
   { "radr",     NULL,    "SEGA",     4, STYLE_ID,           0x1D, 0x00, CHECKSUM_CRC,        8, 0x0A, 0x3E, 0x0000, 0x40, false, 0 },
   { "scrossa",  NULL,    "S32A",     4, STYLE_ALONE,        0x26, 0x00, CHECKSUM_CRC,        8, 0x0A, 0x42, 0x1F37, 0x3C, false, 0 }
};

static const record_t *find_record(const char *family)
{
   unsigned i;

   for (i = 0; family && i < ARRAY_SIZE(records); i++)
      if (!strcmp(family, records[i].family))
         return &records[i];
   return NULL;
}

unsigned nvram_model2_roles(const char *family)
{
   const record_t *record = find_record(family);
   return record ? record->roles : 0;
}

const char *nvram_model2_relay(const char *family)
{
   const record_t *record = find_record(family);
   return record ? record->relay : NULL;
}

static uint32_t shift_added(uint32_t state)
{
   unsigned bit;

   for (bit = 0; bit < 8; bit++)
      state = (state << 1) + (state & 0x80000000u ? 0x10210000u : 0);
   return state;
}

static uint16_t checksum_of(const record_t *record, const uint8_t *data)
{
   uint32_t state = record->checksum == CHECKSUM_ADDED ? 0xDEBDEC00u : record->checksum == CHECKSUM_ADDED_LONG ? 0xDEBDEB00u
      : record->start ? 0 : 0xFFFF;
   unsigned i, bit;

   for (i = record->first; i < record->end; i++)
      switch (record->checksum)
      {
         case CHECKSUM_CRC:
            state ^= (uint32_t)data[i] << 8;
            for (bit = 0; bit < 8; bit++)
               state = ((state << 1) ^ (state & 0x8000 ? 0x1021 : 0)) & 0xFFFF;
            break;
         case CHECKSUM_SUM:
            state += data[i];
            break;
         default:
            state = shift_added((state & 0xFFFFFF00u) + data[i]);
            break;
      }
   if (record->checksum == CHECKSUM_ADDED)
      return (uint16_t)(state >> 16);
   if (record->checksum == CHECKSUM_ADDED_LONG)
      return (uint16_t)(shift_added(state) >> 16);
   return (uint16_t)((record->start ? state : ~state) ^ record->with);
}

static bool is_right(const record_t *record, const uint8_t *data)
{
   const uint16_t checksum = checksum_of(record, data);

   if (record->start ? strncmp((const char*)data, record->start, strlen(record->start)) != 0
         : data[2] != record->end || data[3] != 0)
      return false;
   return data[record->at] == (checksum & 0xFF) && data[record->at + 1] == checksum >> 8;
}

/* Whether the machine starts without others as it is */
static bool can_be_alone(const record_t *record, const uint8_t *data)
{
   const unsigned link = data[record->link];

   switch (record->style)
   {
      case STYLE_CAR_BITS:
         return !(((link | (unsigned)data[record->link + 1] << 8) >> 5) & 15);
      case STYLE_CAR_AND_MOST:
         return !data[record->number];
      case STYLE_FLAGS:
         return data[record->link + 1] != 0;
      case STYLE_VIRTUAL_ON:
         return link == 2;
      case STYLE_ALONE:
         return link != 0;
      case STYLE_ID:
      case STYLE_TYPE_AND_ID:
         return link == 1;
      default:
         /* Daytona USA is a master from the factory, and is content with itself */
         return !link || (link == 1 && !strcmp(record->family, "daytona"));
   }
}

/* @role: 0 for none, and one more than there are for the one that watches */
static void write_role(const record_t *record, uint8_t *data, unsigned role, unsigned cabinets)
{
   const unsigned type   = role > record->roles ? 3 : role > 1 ? 2 : role;
   const unsigned number = role && type < 3 ? role - 1 : 0;
   uint8_t *link         = &data[record->link];
   unsigned word;

   cabinets              = MIN(MAX(cabinets, 2), record->roles);
   switch (record->style)
   {
      case STYLE_TYPE:
         *link                = (uint8_t)type;
         if (role)
            data[record->number] = (uint8_t)number;
         break;
      case STYLE_CAR:
         *link                = (uint8_t)role;
         break;
      case STYLE_CAR_BITS:
         word                 = ((link[0] | (unsigned)link[1] << 8) & ~(15u << 5)) | role << 5;
         link[0]              = (uint8_t)word;
         link[1]              = (uint8_t)(word >> 8);
         break;
      case STYLE_CAR_AND_MOST:
         *link                = (uint8_t)number;
         data[record->number] = (uint8_t)(role ? cabinets - 1 : 0);
         break;
      case STYLE_FLAGS:
         link[0]              = (uint8_t)(role ? cabinets : 1);
         link[1]              = !role;
         link[2]              = role < 2;
         link[3]              = (uint8_t)number;
         break;
      case STYLE_ROLE:
         *link                = (uint8_t)type;
         break;
      case STYLE_LINK_AND_ROLE:
         *link                = type != 0;
         if (role)
            data[record->number] = (uint8_t)type;
         break;
      case STYLE_ALONE:
         link[0]              = !role;
         link[1]              = role < 2;
         if (role && record->number)
            data[record->number] = (uint8_t)number;
         break;
      case STYLE_ID:
         *link                = (uint8_t)MAX(role, 1);
         break;
      case STYLE_TYPE_AND_ID:
         link[0]              = (uint8_t)(!role ? 1 : type % 3);
         link[1]              = (uint8_t)(type == 3 ? 0 : MAX(role, 1));
         break;
      default:
         *link                = (uint8_t)(!role ? 2 : role == 1);
         break;
   }
}

static enum nvram_result apply(const record_t *record, unsigned role, unsigned cabinets, uint8_t *data)
{
   uint8_t old[256];
   uint16_t checksum;

   if (!role && can_be_alone(record, data))
      return NVRAM_UNCHANGED;
   memcpy(old, data, record->end);
   write_role(record, data, role, cabinets);
   if (!memcmp(old, data, record->end))
      return NVRAM_UNCHANGED;
   checksum             = checksum_of(record, data);
   data[record->at]     = (uint8_t)checksum;
   data[record->at + 1] = (uint8_t)(checksum >> 8);
   if (record->copy)
      memcpy(&data[record->at + record->copy], &data[record->at], record->end - record->at);
   return NVRAM_CHANGED;
}

/* The records of a game come one after the other */
static const record_t *next_record(const record_t *record)
{
   const record_t *next = record + 1;

   return next < records + ARRAY_SIZE(records) && !strcmp(next->family, record->family) ? next : NULL;
}

static void get_bytes(const uint16_t *eeprom, uint8_t *bytes)
{
   unsigned i;

   for (i = 0; i < NVRAM_EEPROM_WORDS; i++)
   {
      bytes[2 * i]     = (uint8_t)eeprom[i];
      bytes[2 * i + 1] = (uint8_t)(eeprom[i] >> 8);
   }
}

static bool are_right(const record_t *record, const uint8_t *bytes, const uint8_t *backup_ram)
{
   for (; record; record = next_record(record))
      if (!is_right(record, record->in_backup_ram ? &backup_ram[record->place] : bytes))
         return false;
   return true;
}

bool nvram_model2_is_set_up(const char *family, const uint16_t *eeprom, const uint8_t *backup_ram)
{
   const record_t *record = find_record(family);
   uint8_t bytes[2 * NVRAM_EEPROM_WORDS];

   get_bytes(eeprom, bytes);
   return record && are_right(record, bytes, backup_ram);
}

bool nvram_model2_is_finished(const char *family, const uint16_t *eeprom)
{
   const record_t *record = find_record(family);

   return !record || !record->start || strcmp(record->start, "S32A") || record->in_backup_ram || eeprom[2];
}

enum nvram_result nvram_model2_apply(const char *family, const char *role, unsigned cabinets, uint16_t *eeprom,
      uint8_t *backup_ram)
{
   const record_t *record   = find_record(family);
   enum nvram_result result = NVRAM_UNCHANGED;
   uint8_t bytes[2 * NVRAM_EEPROM_WORDS];
   const bool watches       = !strcmp(role, NVRAM_ROLE_RELAY);
   unsigned number, i;

   if (!record || (watches ? !record->relay : atoi(role) > record->roles))
      return NVRAM_UNSUPPORTED;
   number                   = watches ? record->roles + 1u : (unsigned)atoi(role);
   get_bytes(eeprom, bytes);
   if (!are_right(record, bytes, backup_ram) || !nvram_model2_is_finished(family, eeprom))
      return NVRAM_INVALID;
   for (; record; record = next_record(record))
      if (apply(record, number, cabinets, record->in_backup_ram ? &backup_ram[record->place] : bytes) == NVRAM_CHANGED)
         result             = NVRAM_CHANGED;
   for (i = 0; i < NVRAM_EEPROM_WORDS; i++)
      eeprom[i]             = (uint16_t)(bytes[2 * i] | bytes[2 * i + 1] << 8);
   return result;
}
