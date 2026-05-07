#pragma once

#include <gtk/gtk.h>
#include "../../third_party/tomlc99/toml.h"
#include "../common/layer.h"

typedef struct PanelWindow PanelWindow;

// create the panel - reads from panel.toml
PanelWindow *panel_window_new(GtkApplication *app);
void         panel_window_free(PanelWindow *panel);

// reload config and rebuild all modules without destroying the window
void panel_window_reload(PanelWindow *panel);
