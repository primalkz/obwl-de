#pragma once

#include <stdbool.h>
#include <glib.h>

typedef struct {
    char *name;
    char *generic_name;
    char *comment;
    char *icon;
    char *exec;
    char *categories;
    bool  no_display;  // hidden apps we skip
    int   score;       // search scoring - higher = better match
} AppEntry;

// scan all .desktop dirs and return a list of AppEntry
// caller owns the list and all entries - use apps_list_free()
GList *apps_scan(void);

void   apps_list_free(GList *list);

// search the list - modifies 'score' in each entry and returns them sorted
// returns a new list (shallow copy - don't free entries)
GList *apps_search(GList *all, const char *query);
