#include "../module.h"
#include "../panel-window.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <math.h>

// battery via UPower PropertiesChanged on the display device, no polling

typedef struct {
    GtkWidget *label;
    GtkWidget *icon;
    GtkWidget *box;
    int        warn_at;
    int        critical_at;
    bool       show_pct;

    GDBusConnection *bus;
    char            *dev_path;
    guint            props_sub;
    GCancellable    *cancel;  // cancelled in destroy to stop in-flight async calls
} BattData;

// icon for a percentage and charge state
static const char *battery_icon(int pct, bool charging) {
    if (charging) return "battery-good-charging-symbolic";
    if (pct > 80)  return "battery-full-symbolic";
    if (pct > 50)  return "battery-good-symbolic";
    if (pct > 20)  return "battery-low-symbolic";
    if (pct > 10)  return "battery-caution-symbolic";
    return "battery-empty-symbolic";
}

static void apply_battery_state(BattData *d, GVariant *dict) {
    guint32 dev_type = 0;
    GVariant *tv = g_variant_lookup_value(dict, "Type", NULL);
    if (tv) { dev_type = g_variant_get_uint32(tv); g_variant_unref(tv); }

    if (dev_type != 2) {  // 2 = Battery; hide on desktops with no battery
        gtk_widget_set_visible(d->box, false);
        return;
    }

    double pct_d = 0.0;
    GVariant *v = g_variant_lookup_value(dict, "Percentage", NULL);
    if (v) { pct_d = g_variant_get_double(v); g_variant_unref(v); }

    guint32 state = 0;
    v = g_variant_lookup_value(dict, "State", NULL);
    if (v) { state = g_variant_get_uint32(v); g_variant_unref(v); }

    int pct     = (int)round(pct_d);
    bool charging = (state == 1);

    gtk_widget_set_visible(d->box, true);
    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), battery_icon(pct, charging));

    if (d->show_pct) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d%%", pct);
        gtk_label_set_text(GTK_LABEL(d->label), buf);
    }

    if (pct <= d->critical_at)
        gtk_widget_add_css_class(d->box, "battery-critical");
    else if (pct <= d->warn_at)
        gtk_widget_add_css_class(d->box, "battery-warning");
    else {
        gtk_widget_remove_css_class(d->box, "battery-critical");
        gtk_widget_remove_css_class(d->box, "battery-warning");
    }
}

static void fetch_battery_state(BattData *d);

static void on_getall_done(GObject *src, GAsyncResult *res, gpointer data) {
    BattData *d = data;
    GError *err = NULL;
    GVariant *result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !result) {
        if (err) g_error_free(err);
        return;
    }
    if (!d->cancel || g_cancellable_is_cancelled(d->cancel)) {
        g_variant_unref(result);
        return;
    }
    GVariant *dict;
    g_variant_get(result, "(@a{sv})", &dict);
    apply_battery_state(d, dict);
    g_variant_unref(dict);
    g_variant_unref(result);
}

static void fetch_battery_state(BattData *d) {
    if (!d->bus || !d->dev_path) return;
    if (d->cancel && g_cancellable_is_cancelled(d->cancel)) return;
    g_dbus_connection_call(d->bus,
        "org.freedesktop.UPower", d->dev_path,
        "org.freedesktop.DBus.Properties", "GetAll",
        g_variant_new("(s)", "org.freedesktop.UPower.Device"),
        G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
        1000, d->cancel, on_getall_done, d);
}

static void on_props_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    BattData *d = data;
    const char *changed_iface;
    g_variant_get(params, "(&s@a{sv}as)", &changed_iface, NULL, NULL);
    if (strcmp(changed_iface, "org.freedesktop.UPower.Device") == 0)
        fetch_battery_state(d);
}

static void on_device_path(GObject *src, GAsyncResult *res, gpointer data) {
    BattData *d = data;
    GError *err = NULL;
    GVariant *result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !result) { if (err) g_error_free(err); return; }
    if (!d->cancel || g_cancellable_is_cancelled(d->cancel)) {
        g_variant_unref(result);
        return;
    }

    const char *path_borrow;
    g_variant_get(result, "(&o)", &path_borrow);

    if (!path_borrow || !*path_borrow || strcmp(path_borrow, "/") == 0) {
        gtk_widget_set_visible(d->box, false);
        g_variant_unref(result);
        return;
    }

    d->dev_path = g_strdup(path_borrow);
    g_variant_unref(result);

    d->props_sub = g_dbus_connection_signal_subscribe(d->bus,
        "org.freedesktop.UPower",
        "org.freedesktop.DBus.Properties", "PropertiesChanged",
        d->dev_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_props_changed, d, NULL);

    fetch_battery_state(d);
}

static void on_bus_ready(GObject *src, GAsyncResult *res, gpointer data) {
    (void)src;
    BattData *d = data;
    GError *err = NULL;
    d->bus = g_bus_get_finish(res, &err);
    if (err || !d->bus) { if (err) g_error_free(err); return; }
    if (!d->cancel || g_cancellable_is_cancelled(d->cancel)) return;

    g_dbus_connection_call(d->bus,
        "org.freedesktop.UPower", "/org/freedesktop/UPower",
        "org.freedesktop.UPower", "GetDisplayDevice",
        NULL, G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE,
        1000, d->cancel, on_device_path, d);
}

static gboolean battery_do_free(gpointer p) {
    BattData *d = p;
    if (d->bus) g_object_unref(d->bus);
    g_free(d->dev_path);
    g_free(d);
    return G_SOURCE_REMOVE;
}

static void battery_destroy(GtkWidget *widget) {
    BattData *d = g_object_get_data(G_OBJECT(widget), "batt-data");
    if (!d) return;
    if (d->cancel) {
        g_cancellable_cancel(d->cancel);
        g_object_unref(d->cancel);
        d->cancel = NULL;  // async callbacks check this sentinel before touching d
    }
    if (d->bus && d->props_sub)
        g_dbus_connection_signal_unsubscribe(d->bus, d->props_sub);
    g_idle_add_full(G_PRIORITY_LOW, battery_do_free, d, NULL);
}

static void on_click(GtkGestureClick *g, int n, double x, double y, gpointer data) {
    panel_popup_toggle(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), "Control", false);
}

static GtkWidget *battery_build(GtkOrientation orient, toml_table_t *opts) {
    BattData *d = g_new0(BattData, 1);
    d->warn_at     = (int)config_int(opts, "warn_at",     20);
    d->critical_at = (int)config_int(opts, "critical_at", 10);
    d->show_pct    = config_bool(opts, "show_percentage", true);

    d->box   = gtk_box_new(orient, 2);
    d->icon  = gtk_image_new_from_icon_name("battery-full-symbolic");
    d->label = gtk_label_new("");

    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_box_append(GTK_BOX(d->box), d->icon);
    if (d->show_pct)
        gtk_box_append(GTK_BOX(d->box), d->label);

    gtk_widget_add_css_class(d->box, "panel-battery");
    gtk_widget_set_visible(d->box, false);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "released", G_CALLBACK(on_click), NULL);
    gtk_widget_add_controller(d->box, GTK_EVENT_CONTROLLER(click));

    d->cancel = g_cancellable_new();
    g_object_set_data(G_OBJECT(d->box), "batt-data", d);

    g_bus_get(G_BUS_TYPE_SYSTEM, d->cancel, on_bus_ready, d);

    return d->box;
}

static void write_battery_int(const char *key, int value) {
    const char *path = config_path("panel.toml");
    char *line = g_strdup_printf("%s = %d", key, value);
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) { g_free(line); return; }
    char *sk = g_strdup_printf("%s ", key);
    GString *out = g_string_new("");
    char **lines = g_strsplit(contents, "\n", -1);
    bool in_sec = false, wrote = false;
    for (int i = 0; lines[i]; i++) {
        char *t = g_strstrip(g_strdup(lines[i]));
        if (strcmp(t, "[modules.battery]") == 0) { in_sec = true; }
        else if (t[0] == '[' && in_sec) {
            if (!wrote) { g_string_append_printf(out, "%s\n", line); wrote = true; }
            in_sec = false;
        }
        if (in_sec && !wrote && g_str_has_prefix(t, sk)) {
            g_string_append_printf(out, "%s\n", line);
            wrote = true; g_free(t); continue;
        }
        g_string_append_printf(out, "%s\n", lines[i]);
        g_free(t);
    }
    if (!wrote) g_string_append_printf(out, "%s\n", line);
    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(sk); g_free(line);
    g_string_free(out, true);
}

typedef struct { GtkWindow *win; GtkWidget *warn_spin; GtkWidget *crit_spin; } BattPropCtx;
static void batt_prop_ctx_free(gpointer p, GClosure *c) { (void)c; g_free(p); }

static void on_batt_apply(GtkButton *btn, gpointer data) {
    (void)btn;
    BattPropCtx *ctx = data;
    int warn = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(ctx->warn_spin));
    int crit = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(ctx->crit_spin));
    write_battery_int("warn_at",     warn);
    write_battery_int("critical_at", crit);
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        g_dbus_connection_call(bus, "org.obwl.Panel", "/org/obwl/Panel",
            "org.obwl.Panel", "Reload", NULL, NULL,
            G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
        g_object_unref(bus);
    }
    gtk_window_destroy(ctx->win);
}

static void battery_properties(GtkWindow *parent, const char *module_name) {
    (void)module_name;

    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_table_t *modules = cfg ? config_table(cfg, "modules") : NULL;
    toml_table_t *bcfg  = modules ? toml_table_in(modules, "battery") : NULL;
    int warn = (int)config_int(bcfg, "warn_at",     20);
    int crit = (int)config_int(bcfg, "critical_at", 10);

    GtkWidget *dlg = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dlg), "Battery Properties");
    gtk_window_set_transient_for(GTK_WINDOW(dlg), parent);
    gtk_window_set_modal(GTK_WINDOW(dlg), true);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 320, -1);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dlg), true);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_start(vbox, 20);
    gtk_widget_set_margin_end(vbox, 20);
    gtk_widget_set_margin_top(vbox, 20);
    gtk_widget_set_margin_bottom(vbox, 20);

    GtkWidget *title = gtk_label_new("Battery Thresholds");
    gtk_widget_add_css_class(title, "heading");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(vbox), title);

    GtkWidget *group = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(group), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(group, "boxed-list");

    GtkWidget *warn_spin = gtk_spin_button_new_with_range(5, 50, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(warn_spin), warn);
    GtkWidget *warn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_start(warn_row, 12); gtk_widget_set_margin_end(warn_row, 12);
    gtk_widget_set_margin_top(warn_row, 10);   gtk_widget_set_margin_bottom(warn_row, 10);
    GtkWidget *warn_lbl = gtk_label_new("Warn at (%)");
    gtk_widget_set_hexpand(warn_lbl, true);
    gtk_widget_set_halign(warn_lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(warn_row), warn_lbl);
    gtk_box_append(GTK_BOX(warn_row), warn_spin);
    gtk_list_box_append(GTK_LIST_BOX(group), warn_row);

    GtkWidget *crit_spin = gtk_spin_button_new_with_range(1, 20, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(crit_spin), crit);
    GtkWidget *crit_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_start(crit_row, 12); gtk_widget_set_margin_end(crit_row, 12);
    gtk_widget_set_margin_top(crit_row, 10);   gtk_widget_set_margin_bottom(crit_row, 10);
    GtkWidget *crit_lbl = gtk_label_new("Critical at (%)");
    gtk_widget_set_hexpand(crit_lbl, true);
    gtk_widget_set_halign(crit_lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(crit_row), crit_lbl);
    gtk_box_append(GTK_BOX(crit_row), crit_spin);
    gtk_list_box_append(GTK_LIST_BOX(group), crit_row);

    gtk_box_append(GTK_BOX(vbox), group);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btns, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *apply  = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(apply, "suggested-action");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(gtk_window_destroy), dlg);
    gtk_box_append(GTK_BOX(btns), cancel);
    gtk_box_append(GTK_BOX(btns), apply);
    gtk_box_append(GTK_BOX(vbox), btns);

    BattPropCtx *ctx = g_new0(BattPropCtx, 1);
    ctx->win       = GTK_WINDOW(dlg);
    ctx->warn_spin = warn_spin;
    ctx->crit_spin = crit_spin;
    g_signal_connect_data(apply, "clicked",
        G_CALLBACK(on_batt_apply), ctx, batt_prop_ctx_free, 0);

    gtk_window_set_child(GTK_WINDOW(dlg), vbox);
    gtk_window_present(GTK_WINDOW(dlg));
    config_free(cfg);
}

const ObwlModule module_battery = {
    .name       = "battery",
    .build      = battery_build,
    .destroy    = battery_destroy,
    .properties = battery_properties,
};
