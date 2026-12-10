#include "layer.h"
#include "log.h"
#include "config.h"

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

void layer_popup_anchor(GtkWindow *win, const char *edge, int pos) {
    ObwlEdge e = layer_edge_from_str(edge);
    if (!edge) {
        toml_table_t *cfg = config_load(config_path("panel.toml"));
        toml_array_t *arr = config_array(cfg, "panels");
        toml_table_t *main_panel = arr ? toml_table_at(arr, 0) : config_table(cfg, "panel");
        e = layer_edge_from_str(config_str(main_panel, "edge", "top"));
        config_free(cfg);
    }
    bool horiz = e == OBWL_EDGE_TOP || e == OBWL_EDGE_BOTTOM;
    GtkLayerShellEdge side = horiz ? GTK_LAYER_SHELL_EDGE_LEFT : GTK_LAYER_SHELL_EDGE_TOP;
    GtkLayerShellEdge end = horiz ? GTK_LAYER_SHELL_EDGE_RIGHT : GTK_LAYER_SHELL_EDGE_BOTTOM;
    GtkLayerShellEdge edges[] = {GTK_LAYER_SHELL_EDGE_TOP, GTK_LAYER_SHELL_EDGE_BOTTOM,
        GTK_LAYER_SHELL_EDGE_LEFT, GTK_LAYER_SHELL_EDGE_RIGHT};

    for (int i = 0; i < 4; i++) {
        gtk_layer_set_anchor(win, edges[i], false);
        gtk_layer_set_margin(win, edges[i], 0);
    }
    // 0 keeps us clear of the panels exclusive zone so no hardcoded offsets
    gtk_layer_set_exclusive_zone(win, 0);
    gtk_layer_set_anchor(win, edges[e], true);
    gtk_layer_set_margin(win, edges[e], 8 - POPUP_PAD);

    if (pos == -2) return;
    if (pos < 0) {
        gtk_layer_set_anchor(win, end, true);
        gtk_layer_set_margin(win, end, 8 - POPUP_PAD);
        return;
    }
    int nat = 0, span = 0;
    gtk_widget_measure(GTK_WIDGET(win), horiz ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL,
        -1, NULL, &nat, NULL, NULL);
    GdkMonitor *mon = g_list_model_get_item(gdk_display_get_monitors(gdk_display_get_default()), 0);
    if (mon) {
        GdkRectangle geo;
        gdk_monitor_get_geometry(mon, &geo);
        span = horiz ? geo.width : geo.height;
        g_object_unref(mon);
    }
    gtk_layer_set_anchor(win, side, true);
    int lo = 8 - POPUP_PAD;
    gtk_layer_set_margin(win, side, CLAMP(pos - nat / 2, lo, MAX(lo, span - nat - lo)));
}

static void on_card_layout(GdkSurface *s, int w, int h, gpointer data) {
    cairo_rectangle_int_t r = {POPUP_PAD, POPUP_PAD, w - 2 * POPUP_PAD, h - 2 * POPUP_PAD};
    cairo_region_t *region = cairo_region_create_rectangle(&r);
    gdk_surface_set_input_region(s, region);
    cairo_region_destroy(region);
}

static void on_card_realize(GtkWidget *win, gpointer data) {
    g_signal_connect(gtk_native_get_surface(GTK_NATIVE(win)), "layout", G_CALLBACK(on_card_layout), NULL);
}

void layer_popup_card(GtkWindow *win, GtkWidget *child, const char *css_class) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(card, css_class);
    gtk_widget_set_margin_start(card, POPUP_PAD);
    gtk_widget_set_margin_end(card, POPUP_PAD);
    gtk_widget_set_margin_top(card, POPUP_PAD);
    gtk_widget_set_margin_bottom(card, POPUP_PAD);
    gtk_box_append(GTK_BOX(card), child);
    gtk_window_set_child(win, card);
    g_signal_connect(win, "realize", G_CALLBACK(on_card_realize), NULL);
}

GtkWindow *layer_overlay_new(GdkDisplay *display, double opacity) {
    // black on purpose. the theme bg would wash a light theme white
    static bool css_done = false;
    if (!css_done) {
        css_done = true;
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css,
            "window.obwl-dim, window.obwl-dim.background, window.obwl-dim.csd { background: none; border: none; box-shadow: none; }"
            ".dim-overlay { background-color: black; }");
        gtk_style_context_add_provider_for_display(display,
            GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
    }

    GtkWindow *win = GTK_WINDOW(gtk_window_new());
    gtk_widget_add_css_class(GTK_WIDGET(win), "obwl-dim");
    gtk_layer_init_for_window(win);
    gtk_layer_set_layer(win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(win, "obwl-overlay");
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  true);
    gtk_layer_set_exclusive_zone(win, -1);
    gtk_widget_set_opacity(GTK_WIDGET(win), opacity);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "dim-overlay");
    gtk_window_set_child(win, box);

    return win;
}
