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
 * Config.c
 *
 * The settings, and the INI files they come from.
 */

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#include <compat/msvc.h>
#else
#include <strings.h>
#endif

#include <compat/posix_string.h>
#include <string/rstrtod.h>

#include "Util/Config.h"
#include "OSD/Logger.h"

#define IS_SPACE(c) isspace((unsigned char)(c))

/******************************************************************************
 Values
******************************************************************************/

uint64_t config_parse_integer(const char *text)
{
   const char *p      = text;
   uint64_t value     = 0;
   bool negative;

   while (IS_SPACE(*p))
      p++;
   negative = *p == '-';
   if (*p == '-' || *p == '+')
      p++;

   if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
   {
      p += 2;
      for (; isxdigit((unsigned char)*p); p++)
         value = (value << 4) | (unsigned)(isdigit((unsigned char)*p)
               ? *p - '0' : tolower((unsigned char)*p) - 'a' + 10);
      if (*p)
         return 0;
   }
   else
   {
      for (; isdigit((unsigned char)*p); p++)
      {
         const unsigned digit = (unsigned)(*p - '0');
         if (value > (~(uint64_t)0 - digit) / 10)
            value = ~(uint64_t)0;
         else
            value = value * 10 + digit;
      }
   }
   return negative ? 0 - value : value;
}

bool config_parse_bool(const char *text)
{
   if (!strcasecmp(text, "true") || !strcasecmp(text, "on") || !strcasecmp(text, "yes"))
      return true;
   return config_parse_integer(text) != 0;
}

/******************************************************************************
 Settings
******************************************************************************/

void config_init(config_t *config)
{
   config->entries  = NULL;
   config->count    = 0;
   config->capacity = 0;
}

void config_free(config_t *config)
{
   size_t i;
   for (i = 0; i < config->count; i++)
      free(config->entries[i].key);
   free(config->entries);
   config_init(config);
}

/* The entry of a key, or where it would be */
static size_t config_find(const config_t *config, const char *key, bool *found)
{
   size_t first = 0;
   size_t end   = config->count;

   while (first < end)
   {
      const size_t middle = first + (end - first) / 2;
      const int order     = strcmp(config->entries[middle].key, key);
      if (!order)
      {
         *found = true;
         return middle;
      }
      if (order < 0)
         first = middle + 1;
      else
         end   = middle;
   }
   *found = false;
   return first;
}

static config_entry_t *config_store(config_t *config, const char *key, const char *text)
{
   bool found;
   const size_t index    = config_find(config, key, &found);
   const size_t key_size = strlen(key) + 1;
   const size_t size     = strlen(text) + 1;
   config_entry_t *entry;
   const char *p         = text;
   char *copy            = (char*)malloc(key_size + size);

   if (!copy)
      return NULL;
   if (!found && config->count == config->capacity)
   {
      const size_t capacity   = config->capacity ? config->capacity * 2 : 256;
      config_entry_t *entries = (config_entry_t*)realloc(config->entries,
            capacity * sizeof(*entries));
      if (!entries)
      {
         free(copy);
         return NULL;
      }
      config->entries  = entries;
      config->capacity = capacity;
   }

   entry = &config->entries[index];
   memcpy(copy, key, key_size);
   memcpy(copy + key_size, text, size);
   if (found)
      free(entry->key);
   else
   {
      memmove(entry + 1, entry, (config->count - index) * sizeof(*entry));
      config->count++;
   }

   while (IS_SPACE(*p))
      p++;
   entry->key      = copy;
   entry->text     = copy + key_size;
   entry->integer  = config_parse_integer(entry->text);
   entry->real     = (float)rstrtod(p, NULL);
   entry->negative = *p == '-';
   entry->boolean  = config_parse_bool(entry->text);
   return entry;
}

void config_set(config_t *config, const char *key, const char *text)
{
   config_store(config, key, text);
}

void config_set_int(config_t *config, const char *key, int value)
{
   char text[16];
   snprintf(text, sizeof(text), "%d", value);
   config_store(config, key, text);
}

void config_set_bool(config_t *config, const char *key, bool value)
{
   config_store(config, key, value ? "1" : "0");
}

void config_set_float(config_t *config, const char *key, float value)
{
   char text[64];
   config_entry_t *entry;
   snprintf(text, sizeof(text), "%f", value);
   entry = config_store(config, key, text);
   if (entry)
      entry->real = value;
}

void config_set_table(config_t *config, const config_default_t *table)
{
   for (; table->key; table++)
      config_store(config, table->key, table->text);
}

static const config_entry_t *config_lookup(const config_t *config, const char *key)
{
   bool found;
   const size_t index = config_find(config, key, &found);
   return found ? &config->entries[index] : NULL;
}

bool config_has(const config_t *config, const char *key)
{
   return config_lookup(config, key) != NULL;
}

const char *config_get(const config_t *config, const char *key, const char *value)
{
   const config_entry_t *entry = config_lookup(config, key);
   return entry ? entry->text : value;
}

int config_get_int(const config_t *config, const char *key, int value)
{
   const config_entry_t *entry = config_lookup(config, key);
   if (!entry)
      return value;
   if (entry->negative)
      return 0 - entry->integer > (uint64_t)INT_MAX
         ? INT_MIN : -(int)(0 - entry->integer);
   return entry->integer > (uint64_t)INT_MAX ? INT_MAX : (int)entry->integer;
}

unsigned config_get_unsigned(const config_t *config, const char *key, unsigned value)
{
   const config_entry_t *entry = config_lookup(config, key);
   if (!entry)
      return value;
   if (entry->negative)
      return (unsigned)entry->integer;
   return entry->integer > (uint64_t)UINT_MAX ? UINT_MAX : (unsigned)entry->integer;
}

bool config_get_bool(const config_t *config, const char *key, bool value)
{
   const config_entry_t *entry = config_lookup(config, key);
   return entry ? entry->boolean : value;
}

float config_get_float(const config_t *config, const char *key, float value)
{
   const config_entry_t *entry = config_lookup(config, key);
   return entry ? entry->real : value;
}

/******************************************************************************
 INI Files
******************************************************************************/

/* Takes the white space off both ends of a text */
static char *trim(char *text)
{
   char *end;
   while (IS_SPACE(*text))
      text++;
   end = text + strlen(text);
   while (end > text && IS_SPACE(end[-1]))
      end--;
   *end = '\0';
   return text;
}

/* Whether a list of sections, "a, b, c", has the section. No name is "Global". */
static bool has_section(char *list, const char *section)
{
   bool found = false;
   while (list)
   {
      char *next = strchr(list, ',');
      if (next)
         *next++ = '\0';
      list = trim(list);
      if (!strcmp(*list ? list : "Global", section))
         found = true;
      list = next;
   }
   return found;
}

static void set_assignment(config_t *config, char *line, const char *file_name,
      unsigned line_number)
{
   char *equals = strchr(line, '=');
   char *key;
   char *value;
   size_t length;

   if (!equals)
   {
      if (file_name)
         ErrorLog("%s:%u: Syntax error. No '=' found.", file_name, line_number);
      return;
   }
   *equals = '\0';
   key     = trim(line);
   value   = trim(equals + 1);
   if (!*key)
   {
      if (file_name)
         ErrorLog("%s:%u: Syntax error. Setting name missing before '='.",
               file_name, line_number);
      return;
   }

   /* One pair of quotes around the value is not part of it */
   length = strlen(value);
   if (length > 1 && value[0] == '"' && value[length - 1] == '"')
   {
      value[length - 1] = '\0';
      value++;
   }
   if (file_name && strchr(value, '"'))
      ErrorLog("%s:%u: Warning: Extraneous quotes present on line.",
            file_name, line_number);
   if (config)
      config_store(config, key, value);
}

void config_set_ini(config_t *config, const char *ini, const char *section,
      const char *file_name)
{
   const size_t size    = strlen(ini) + 1;
   char *text           = (char*)malloc(size);
   char *line           = text;
   bool in_section      = !strcmp(section, "Global");
   unsigned line_number = 1;

   if (!text)
      return;
   memcpy(text, ini, size);

   for (; line; line_number++)
   {
      char *next     = strchr(line, '\n');
      char *p;
      bool in_quotes = false;
      size_t length;

      if (next)
         *next++ = '\0';

      /* A semicolon outside of quotes starts a comment */
      for (p = line; *p; p++)
      {
         if (*p == '"')
            in_quotes = !in_quotes;
         else if (*p == ';' && !in_quotes)
         {
            *p = '\0';
            break;
         }
      }

      line   = trim(line);
      length = strlen(line);
      if (length > 1 && line[0] == '[' && line[length - 1] == ']')
      {
         line[length - 1] = '\0';
         in_section       = has_section(line + 1, section);
      }
      else if (length && (in_section || file_name))
         set_assignment(in_section ? config : NULL, line, file_name, line_number);
      line = next;
   }
   free(text);
}
