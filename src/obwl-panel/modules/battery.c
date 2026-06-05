#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <math.h>

/* polls UPower via DBus for battery percentage and charging state.
 * UPower is pretty much universal on Linux laptops. */

typedef struct {
    GtkWidget *label;
    GtkWidget *icon;
    GtkWidget *box;
    int        warn_at;
    int        critical_at;
    guint      timer_id;
    bool       show_pct;
} BattData;

// icon name based on percentage and charging state
static const char *battery_icon(int pct, bool charging) {
    if (charging) return "battery-good-charging-symbolic";
    if (pct > 80)  return "battery-full-symbolic";
    if (pct > 50)  return "battery-good-symbolic";
    if (pct > 20)  return "battery-low-symbolic";
    if (pct > 10)  return "battery-caution-symbolic";
    return "battery-empty-symbolic";
}

static gboolean poll_battery(gpointer user_data) {
    BattData *d = user_data;

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) return G_SOURCE_CONTINUE;

    GError *err = NULL;
    // get the display device - UPower's aggregate "what to show the user"
    GVariant *result = g_dbus_connection_call_sync(bus,
        "org.freedesktop.UPower",
        "/org/freedesktop/UPower",
        "org.freedesktop.UPower",
        "GetDisplayDevice",
        NULL,
        G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE,
        1000, NULL, &err);

    if (err || !result) {
        // upow not available or no real battery
        gtk_widget_set_visible(d->box, false);
        if (err) g_error_free(err);
        g_object_unref(bus);
        return G_SOURCE_CONTINUE;
    }

    const char *dev_path;
    g_variant_get(result, "(&o)", &dev_path);
    if (!dev_path || !*dev_path || strcmp(dev_path, "/") == 0) {
        gtk_widget_set_visible(d->box, false);
        g_variant_unref(result);
        g_object_unref(bus);
        return G_SOURCE_CONTINUE;
    }
    g_variant_unref(result);

    // get the properties we care about
    GVariant *props = g_dbus_connection_call_sync(bus,
        "org.freedesktop.UPower",
        dev_path,
        "org.freedesktop.DBus.Properties",
        "GetAll",
        g_variant_new("(s)", "org.freedesktop.UPower.Device"),
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        1000, NULL, &err);

    if (err || !props) {
        if (err) g_error_free(err);
        g_object_unref(bus);
        return G_SOURCE_CONTINUE;
    }

    GVariant *dict;
    g_variant_get(props, "(@a{sv})", &dict);

    /* UPower device types: 0=Unknown, 1=LinePower, 2=Battery, 3=UPS ...
     * Hide on desktops: Type 0 (Unknown) means no real battery detected */
    guint32 dev_type = 0;
    GVariant *tv = g_variant_lookup_value(dict, "Type", NULL);
    if (tv) { dev_type = g_variant_get_uint32(tv); g_variant_unref(tv); }

    if (dev_type != 2) {  // 2 = Battery
        gtk_widget_set_visible(d->box, false);
        g_variant_unref(dict);
        g_variant_unref(props);
        g_object_unref(bus);
        return G_SOURCE_CONTINUE;
    }

    double pct_d = 0.0;
    GVariant *v = g_variant_lookup_value(dict, "Percentage", NULL);
    if (v) { pct_d = g_variant_get_double(v); g_variant_unref(v); }

    guint32 state = 0;
    v = g_variant_lookup_value(dict, "State", NULL);
    if (v) { state = g_variant_get_uint32(v); g_variant_unref(v); }

    g_variant_unref(dict);
    g_variant_unref(props);
    g_object_unref(bus);

    int pct = (int)round(pct_d);
    bool charging = (state == 1);  // 1 = Charging in UPower spec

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

    return G_SOURCE_CONTINUE;
}

static void battery_destroy(GtkWidget *widget) {
    BattData *d = g_object_get_data(G_OBJECT(widget), "batt-data");
    if (d && d->timer_id)
        g_source_remove(d->timer_id);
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

    g_object_set_data(G_OBJECT(d->box), "batt-data", d);

    poll_battery(d);
    // poll every 30s - fine for battery status
    d->timer_id = g_timeout_add_seconds(30, poll_battery, d);

    return d->box;
}

const ObwlModule module_battery = {
    .name    = "battery",
    .build   = battery_build,
    .destroy = battery_destroy,
};
