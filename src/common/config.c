#include "config.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

toml_table_t *config_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        log_debug("config file not found: %s", path);
        return NULL;
    }

    char errbuf[256];
    toml_table_t *tbl = toml_parse_file(f, errbuf, sizeof(errbuf));
    fclose(f);

    if (!tbl) {
        log_error("failed to parse %s: %s", path, errbuf);
        return NULL;
    }

    log_debug("loaded config: %s", path);
    return tbl;
}

void config_free(toml_table_t *cfg) {
    if (cfg)
        toml_free(cfg);
}

const char *config_str(toml_table_t *tbl, const char *key, const char *def) {
    if (!tbl) return def;
    toml_datum_t d = toml_string_in(tbl, key);
    if (!d.ok) return def;
    // tomlc99 malloc's string values so stash them in a static ring and let
    // callers skip the free. values are read at startup mostly
    static char bufs[8][256];
    static int idx = 0;
    snprintf(bufs[idx % 8], 256, "%s", d.u.s);
    free(d.u.s);
    return bufs[idx++ % 8];
}

long config_int(toml_table_t *tbl, const char *key, long def) {
    if (!tbl) return def;
    toml_datum_t d = toml_int_in(tbl, key);
    return d.ok ? d.u.i : def;
}

double config_float(toml_table_t *tbl, const char *key, double def) {
    if (!tbl) return def;
    toml_datum_t d = toml_double_in(tbl, key);
    return d.ok ? d.u.d : def;
}

bool config_bool(toml_table_t *tbl, const char *key, bool def) {
    if (!tbl) return def;
    toml_datum_t d = toml_bool_in(tbl, key);
    if (d.ok) return (bool)d.u.b;
    // the settings writer emits bools as quoted strings
    toml_datum_t s = toml_string_in(tbl, key);
    if (s.ok) {
        bool v = strcmp(s.u.s, "true") == 0;
        free(s.u.s);
        return v;
    }
    return def;
}

toml_table_t *config_table(toml_table_t *tbl, const char *key) {
    if (!tbl) return NULL;
    return toml_table_in(tbl, key);
}

toml_array_t *config_array(toml_table_t *tbl, const char *key) {
    if (!tbl) return NULL;
    return toml_array_in(tbl, key);
}

const char *config_path(const char *filename) {
    static char buf[512];
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        snprintf(buf, sizeof(buf), "%s/obwl/%s", xdg, filename);
    } else {
        const char *home = getenv("HOME");
        snprintf(buf, sizeof(buf), "%s/.config/obwl/%s", home ? home : "/tmp", filename);
    }
    return buf;
}
