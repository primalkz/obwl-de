#pragma once

/* This header requires gtk4-layer-shell.
 * It is only compiled into targets that have dep_layer_shell available.
 * Do not include it from obwl-session or obwl-session-children. */

#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>

typedef enum {
    OBWL_EDGE_TOP,
    OBWL_EDGE_BOTTOM,
    OBWL_EDGE_LEFT,
    OBWL_EDGE_RIGHT,
} ObwlEdge;

// exclusive_zone: pass -1 to use auto_exclusive_zone (recommended for panels),
// 0 to disable, or a fixed pixel value
void layer_window_init(GtkWindow *win, GtkLayerShellLayer layer,
    ObwlEdge edge, int size, int exclusive_zone,
    const char *ns);

void layer_window_set_edge(GtkWindow *win, ObwlEdge edge, int size);

ObwlEdge layer_edge_from_str(const char *s);

GtkWindow *layer_overlay_new(GdkDisplay *display, double opacity);
