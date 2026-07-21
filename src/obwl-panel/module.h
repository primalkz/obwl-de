#pragma once

#include <gtk/gtk.h>
#include "../../third_party/tomlc99/toml.h"

/* each panel module implements this interface.
 * modules are compiled in (not dlopen'd) and registered in a static table. */

typedef struct ObwlModule {
    const char *name;

    GtkWidget *(*build)(GtkOrientation orientation, toml_table_t *opts);
    void (*orient_changed)(GtkWidget *widget, GtkOrientation new_orient);
    void (*destroy)(GtkWidget *widget);

    // optional module properties dialog, parent is transient for
    void (*properties)(GtkWindow *parent, const char *module_name);
} ObwlModule;

// NULL-terminated
extern const ObwlModule *obwl_modules[];

// NULL when nothing matches
const ObwlModule *module_find(const char *name);
