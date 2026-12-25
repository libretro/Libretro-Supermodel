#ifndef INCLUDED_UTIL_CONFIG_H
#define INCLUDED_UTIL_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>
#include <retro_common_api.h>

RETRO_BEGIN_DECLS

/*
 * The settings: a value for each name. A value is text, and what the text is as
 * an integer, a real number and a boolean is known from when it is set, so that
 * reading one converts nothing.
 */
typedef struct config_entry
{
   char    *key;
   char    *text;          /* in the same allocation as the key */
   uint64_t integer;       /* two's complement when negative */
   float    real;
   bool     negative;
   bool     boolean;
} config_entry_t;

typedef struct config
{
   config_entry_t *entries; /* sorted by key */
   size_t          count;
   size_t          capacity;
} config_t;

/* One setting of a table of them, which a NULL key ends */
typedef struct config_default
{
   const char *key;
   const char *text;
} config_default_t;

/*
 * The integer a text starts with, or 0: decimal, or hexadecimal if all of it is
 * and 0x comes first. A negative one is in two's complement.
 */
uint64_t config_parse_integer(const char *text);
bool     config_parse_bool(const char *text);

void config_init(config_t *config);
void config_free(config_t *config);

/* Adds the setting or replaces its value */
void config_set(config_t *config, const char *key, const char *text);
void config_set_int(config_t *config, const char *key, int value);
void config_set_bool(config_t *config, const char *key, bool value);
void config_set_float(config_t *config, const char *key, float value);
void config_set_table(config_t *config, const config_default_t *table);

/*
 * Sets what the text of an INI file has in a section. Settings before the first
 * section are in "Global". Mistakes are logged under the name of the file, if
 * there is one.
 */
void config_set_ini(config_t *config, const char *ini, const char *section,
      const char *file_name);

bool        config_has(const config_t *config, const char *key);
/* These return the last argument when there is no such setting */
const char *config_get(const config_t *config, const char *key, const char *value);
int         config_get_int(const config_t *config, const char *key, int value);
unsigned    config_get_unsigned(const config_t *config, const char *key, unsigned value);
bool        config_get_bool(const config_t *config, const char *key, bool value);
float       config_get_float(const config_t *config, const char *key, float value);

RETRO_END_DECLS

#endif
