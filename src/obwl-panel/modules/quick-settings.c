#include "../module.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

/* quick-settings: control-center style popover.
 * a single icon button in the panel end section that opens a popover with
 * network status, volume slider, brightness slider, and settings shortcut. */

static const char QS_CSS[] =
    ".qs-popover > * { margin: 2px 0; }"
    ".qs-tile {"
    "  background-color: #2a2a2a;"
    "  border-radius: 10px;"
    "  padding: 10px 12px;"
    "}"
    ".qs-tile:hover { background-color: #333; }"
    ".qs-tile.active { background-color: #3a7bd5; }"
    ".qs-tile-label { font-size: 12px; font-weight: 500; color: #e0e0e0; }"
    ".qs-tile-sub   { font-size: 10px; color: #909090; }"
    ".qs-tile.active .qs-tile-label,"
    ".qs-tile.active .qs-tile-sub { color: #ffffff; }"
    ".qs-slider-row { padding: 4px 0; }"
    ".qs-slider-label { font-size: 11px; color: #808080; }"
    "scale trough { background-color: #383838; min-height: 4px; border-radius: 2px; }"
    "scale highlight { background-color: #3a7bd5; border-radius: 2px; }";

// --- wifi tile ---

typedef struct { GtkWidget *tile; GtkWidget *label; GtkWidget *sub; guint timer; } WifiTile;

static gboolean wifi_refresh(gpointer data) {
    WifiTile *w = data;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) return G_SOURCE_CONTINUE;

    GError *err = NULL;
    GVariant *all = g_dbus_connection_call_sync(bus,
        "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
        "org.freedesktop.DBus.Properties", "GetAll",
        g_variant_new("(s)", "org.freedesktop.NetworkManager"),
        G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 800, NULL, &err);
    g_object_unref(bus);
    if (err || !all) { if (err) g_error_free(err); return G_SOURCE_CONTINUE; }

    GVariant *dict;
    g_variant_get(all, "(@a{sv})", &dict);

    guint32 state = 0;
    GVariant *sv = g_variant_lookup_value(dict, "State", NULL);
    if (sv) { state = g_variant_get_uint32(sv); g_variant_unref(sv); }

    const char *ctype = NULL;
    GVariant *ct = g_variant_lookup_value(dict, "PrimaryConnectionType", NULL);
    if (ct && g_variant_is_of_type(ct, G_VARIANT_TYPE_STRING))
        ctype = g_variant_get_string(ct, NULL);

    bool connected = (state >= 70);
    bool is_wifi = ctype && strcmp(ctype, "802-11-wireless") == 0;

    if (connected) {
        gtk_widget_add_css_class(w->tile, "active");
        gtk_label_set_text(GTK_LABEL(w->label), is_wifi ? "Wi-Fi" : "Ethernet");
        gtk_label_set_text(GTK_LABEL(w->sub), "Connected");
    } else {
        gtk_widget_remove_css_class(w->tile, "active");
        gtk_label_set_text(GTK_LABEL(w->label), "Wi-Fi");
        gtk_label_set_text(GTK_LABEL(w->sub), "Off");
    }

    if (ct) g_variant_unref(ct);
    g_variant_unref(dict);
    g_variant_unref(all);
    return G_SOURCE_CONTINUE;
}

static GtkWidget *qs_tile(const char *icon_name, const char *label_txt,
    const char *sub_txt, GtkWidget **out_label, GtkWidget **out_sub)
{
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "qs-tile");
    gtk_widget_add_css_class(btn, "flat");
    gtk_widget_set_hexpand(btn, true);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *icon = gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 20);
    gtk_box_append(GTK_BOX(row), icon);

    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
    GtkWidget *lbl = gtk_label_new(label_txt);
    GtkWidget *sub = gtk_label_new(sub_txt);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_widget_add_css_class(lbl, "qs-tile-label");
    gtk_widget_add_css_class(sub, "qs-tile-sub");
    gtk_box_append(GTK_BOX(col), lbl);
    gtk_box_append(GTK_BOX(col), sub);
    gtk_box_append(GTK_BOX(row), col);

    gtk_button_set_child(GTK_BUTTON(btn), row);
    if (out_label) *out_label = lbl;
    if (out_sub)   *out_sub   = sub;
    return btn;
}

// --- slider row helper ---
static GtkWidget *qs_slider_row(const char *icon_name, const char *label_txt,
    double val, double min, double max, GCallback on_change, gpointer cb_data)
{
    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class(col, "qs-slider-row");

    GtkWidget *lbl = gtk_label_new(label_txt);
    gtk_widget_add_css_class(lbl, "qs-slider-label");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(col), lbl);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *icon = gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
    gtk_box_append(GTK_BOX(row), icon);

    GtkWidget *slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, min, max, 1);
    gtk_scale_set_draw_value(GTK_SCALE(slider), false);
    gtk_widget_set_hexpand(slider, true);
    gtk_range_set_value(GTK_RANGE(slider), val);
    if (on_change)
        g_signal_connect(slider, "value-changed", on_change, cb_data);

    gtk_box_append(GTK_BOX(row), slider);
    gtk_box_append(GTK_BOX(col), row);
    return col;
}

// --- volume ---
static void on_vol_changed(GtkRange *r, gpointer data) {
    (void)data;
    double val = gtk_range_get_value(r);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %.2f", val / 100.0);
    g_spawn_command_line_async(cmd, NULL);
}

// --- brightness ---
static void on_bri_changed(GtkRange *r, gpointer data) {
    (void)data;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "brightnessctl set %.0f%%", gtk_range_get_value(r));
    g_spawn_command_line_async(cmd, NULL);
}

// --- settings shortcut ---
static void on_settings_clicked(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    g_spawn_command_line_async("obwl-settings", NULL);
}

// --- assemble the popover body ---
static GtkWidget *build_qs_body(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(box, "qs-popover");
    gtk_widget_set_margin_start(box, 4);
    gtk_widget_set_margin_end(box, 4);
    gtk_widget_set_margin_top(box, 6);
    gtk_widget_set_margin_bottom(box, 6);

    // --- connection tiles ---
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_widget_set_hexpand(grid, true);

    WifiTile *wt = g_new0(WifiTile, 1);
    wt->tile = qs_tile("network-wireless-symbolic", "Wi-Fi", "...", &wt->label, &wt->sub);
    wt->timer = g_timeout_add_seconds(8, wifi_refresh, wt);
    wifi_refresh(wt);
    gtk_grid_attach(GTK_GRID(grid), wt->tile, 0, 0, 1, 1);

    GtkWidget *bt = qs_tile("bluetooth-symbolic", "Bluetooth", "On", NULL, NULL);
    gtk_grid_attach(GTK_GRID(grid), bt, 1, 0, 1, 1);
    gtk_box_append(GTK_BOX(box), grid);

    // --- separator ---
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    // --- volume ---
    double vol = 50.0;
    char *vout = NULL;
    g_spawn_command_line_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@", &vout, NULL, NULL, NULL);
    if (vout) { double v = 0; sscanf(vout, "Volume: %lf", &v); vol = v * 100.0; g_free(vout); }

    gtk_box_append(GTK_BOX(box),
        qs_slider_row("audio-volume-medium-symbolic", "Volume",
            vol, 0, 100, G_CALLBACK(on_vol_changed), NULL));

    // --- brightness (only if available) ---
    char *bmax = NULL;
    g_spawn_command_line_sync("brightnessctl max", &bmax, NULL, NULL, NULL);
    if (bmax && atol(bmax) > 0) {
        char *bcur = NULL;
        g_spawn_command_line_sync("brightnessctl get", &bcur, NULL, NULL, NULL);
        double bpct = 80.0;
        if (bcur) { bpct = (double)atol(bcur) / (double)atol(bmax) * 100.0; g_free(bcur); }
        gtk_box_append(GTK_BOX(box),
            qs_slider_row("display-brightness-symbolic", "Brightness",
                bpct, 1, 100, G_CALLBACK(on_bri_changed), NULL));
    }
    g_free(bmax);

    // --- separator + settings link ---
    gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    GtkWidget *settings_btn = gtk_button_new_with_label("All Settings  →");
    gtk_widget_add_css_class(settings_btn, "flat");
    gtk_widget_set_halign(settings_btn, GTK_ALIGN_CENTER);
    g_signal_connect(settings_btn, "clicked", G_CALLBACK(on_settings_clicked), NULL);
    gtk_box_append(GTK_BOX(box), settings_btn);

    return box;
}

// --- the panel button ---
static GtkWidget *quick_settings_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient; (void)opts;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, QS_CSS);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *btn = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(btn), "emblem-system-symbolic");
    gtk_widget_add_css_class(btn, "flat");
    gtk_widget_add_css_class(btn, "panel-qs-btn");
    gtk_widget_set_tooltip_text(btn, "Quick Settings");

    GtkPopover *popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_has_arrow(popover, false);
    gtk_popover_set_child(popover, build_qs_body());
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(btn), GTK_WIDGET(popover));

    return btn;
}

const ObwlModule module_quick_settings = {
    .name  = "quick-settings",
    .build = quick_settings_build,
};
