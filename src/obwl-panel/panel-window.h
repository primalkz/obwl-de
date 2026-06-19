#pragma once

#include <gtk/gtk.h>
#include "../../third_party/tomlc99/toml.h"
#include "../common/layer.h"

typedef struct PanelWindow PanelWindow;

/* create a panel from a specific [[panels]] entry by index.
 * pass idx=-1 to fall back to legacy [panel] section. */
PanelWindow *panel_window_new(GtkApplication *app, int panel_idx);
void         panel_window_free(PanelWindow *panel);
void         panel_window_reload(PanelWindow *panel);

/* create all panels defined in panel.toml [[panels]] array.
 * returns a NULL-terminated GPtrArray - caller owns it. */
GPtrArray   *panels_create_all(GtkApplication *app);
void         panels_reload_all(GPtrArray *panels);
