#include "layer.h"
#include "log.h"

#include <string.h>

void layer_window_init(GtkWindow *win, GtkLayerShellLayer layer,
    ObwlEdge edge, int size, int exclusive_zone, const char *ns)
{
    gtk_layer_init_for_window(win);
    gtk_layer_set_layer(win, layer);
    gtk_layer_set_namespace(win, ns);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    false);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, false);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   false);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  false);

    layer_window_set_edge(win, edge, size);
    if (exclusive_zone == -1) {
        gtk_layer_auto_exclusive_zone_enable(win);
    } else {
        gtk_layer_set_exclusive_zone(win, exclusive_zone);
    }
}

void layer_window_set_edge(GtkWindow *win, ObwlEdge edge, int size) {
    // clear all anchors first
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    false);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, false);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   false);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  false);

    switch (edge) {
    case OBWL_EDGE_TOP:
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,   true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
        gtk_widget_set_size_request(GTK_WIDGET(win), -1, size);
        break;
    case OBWL_EDGE_BOTTOM:
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  true);
        gtk_widget_set_size_request(GTK_WIDGET(win), -1, size);
        break;
    case OBWL_EDGE_LEFT:
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,   true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  true);
        gtk_widget_set_size_request(GTK_WIDGET(win), size, -1);
        break;
    case OBWL_EDGE_RIGHT:
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,   true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
        gtk_widget_set_size_request(GTK_WIDGET(win), size, -1);
        break;
    }
}

ObwlEdge layer_edge_from_str(const char *s) {
    if (!s) return OBWL_EDGE_TOP;
    if (strcmp(s, "bottom") == 0) return OBWL_EDGE_BOTTOM;
    if (strcmp(s, "left")   == 0) return OBWL_EDGE_LEFT;
    if (strcmp(s, "right")  == 0) return OBWL_EDGE_RIGHT;
    return OBWL_EDGE_TOP;
}

GtkWindow *layer_overlay_new(GdkDisplay *display, double opacity) {
    (void)display;
    GtkWindow *win = GTK_WINDOW(gtk_window_new());
    gtk_layer_init_for_window(win);
    gtk_layer_set_layer(win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(win, "obwl-overlay");
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  true);
    gtk_layer_set_exclusive_zone(win, -1);
    gtk_widget_set_opacity(GTK_WIDGET(win), opacity);

    // black box - just dims everything underneath
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "dim-overlay");
    gtk_window_set_child(win, box);

    return win;
}
