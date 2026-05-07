#pragma once

#include <stdbool.h>
#include "../../third_party/tomlc99/toml.h"

/* thin wrappers around tomlc99 that handle errors gracefully and
 * fall back to defaults so we don't crash on missing keys */

toml_table_t *config_load(const char *path);
void          config_free(toml_table_t *cfg);

// get helpers - all return the default value if the key is missing
const char *config_str (toml_table_t *tbl, const char *key, const char *def);
long        config_int (toml_table_t *tbl, const char *key, long def);
double      config_float(toml_table_t *tbl, const char *key, double def);
bool        config_bool (toml_table_t *tbl, const char *key, bool def);

// get a subtable - returns NULL if missing
toml_table_t *config_table(toml_table_t *tbl, const char *key);
toml_array_t *config_array(toml_table_t *tbl, const char *key);

// build the default config path for a given filename
// result is in a static buffer - copy it if you need it long-term
const char *config_path(const char *filename);
