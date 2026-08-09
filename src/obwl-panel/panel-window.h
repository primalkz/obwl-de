#pragma once

#include <gtk/gtk.h>
#include "../../third_party/tomlc99/toml.h"
#include "../common/layer.h"

typedef struct PanelWindow PanelWindow;

/* build the [[panels]] entry at idx, or legacy [panel] when idx is -1.
 * a non-NULL monitor pins the window to that output */
PanelWindow *panel_window_new(GtkApplication *app, int panel_idx, GdkMonitor *monitor);
void         panel_window_free(PanelWindow *panel);
void         panel_window_reload(PanelWindow *panel);
void         panel_window_queue_content_resize(GtkWidget *child);
int          panel_window_thickness(GtkWidget *child);
int          panel_icon_size(GtkWidget *child, int want);
void         panel_icon_fit(GtkWidget *image);
void         panel_popup_toggle(GtkWidget *from, const char *name, bool centered);

// build every panel in panel.toml, caller owns the returned array
GPtrArray   *panels_create_all(GtkApplication *app);
void         panels_reload_all(GPtrArray *panels);
