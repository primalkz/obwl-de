#pragma once

#include <gtk/gtk.h>
#include "../../third_party/tomlc99/toml.h"

/* each panel module implements this interface.
 * modules are compiled in (not dlopen'd) and registered in a static table. */

typedef struct ObwlModule {
    const char *name;

    // build the widget for this module
    // orientation: HORIZONTAL for top/bottom panel, VERTICAL for left/right
    // opts: the [modules.name] table from panel.toml (can be NULL)
    GtkWidget *(*build)(GtkOrientation orientation, toml_table_t *opts);

    // called when the panel edge changes (top<->left etc.)
    // gives the module a chance to rotate labels, swap icons, etc
    void (*orient_changed)(GtkWidget *widget, GtkOrientation new_orient);

    // optional cleanup - called before the module widget is destroyed on reload
    void (*destroy)(GtkWidget *widget);
} ObwlModule;

// all registered modules - NULL-terminated
extern const ObwlModule *obwl_modules[];

// look up a module by name
const ObwlModule *module_find(const char *name);
