#pragma once

/* needs gtk4-layer-shell so only include from targets that have
 * dep_layer_shell. not obwl-session or obwl-session-children */

#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>

typedef enum {
    OBWL_EDGE_TOP,
    OBWL_EDGE_BOTTOM,
    OBWL_EDGE_LEFT,
    OBWL_EDGE_RIGHT,
} ObwlEdge;

// exclusive_zone: -1 for auto (what panels want), 0 to disable or a
// fixed pixel count
void layer_window_init(GtkWindow *win, GtkLayerShellLayer layer,
    ObwlEdge edge, int size, int exclusive_zone,
    const char *ns);

void layer_window_set_edge(GtkWindow *win, ObwlEdge edge, int size);

ObwlEdge layer_edge_from_str(const char *s);

GtkWindow *layer_overlay_new(GdkDisplay *display, double opacity);

// pin a popup to a panel edge read from panel.toml when NULL
// pos is the center along the edge with -1 for the far end and -2 for the middle
void layer_popup_anchor(GtkWindow *win, const char *edge, int pos);

// room for the card shadow inside the layer surface
#define POPUP_PAD 24

void layer_popup_card(GtkWindow *win, GtkWidget *child, const char *css_class);
