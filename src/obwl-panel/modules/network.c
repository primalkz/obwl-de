#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* network status via NetworkManager DBus.
 * NM is the de-facto standard and is available on pretty much every distro. */

typedef struct {
    GtkWidget *icon;
    GtkWidget *label;
    GtkWidget *box;
    bool       show_ssid;
    guint      timer_id;
} NetworkData;

// NM state enum values we care about
#define NM_STATE_CONNECTED_GLOBAL 70
#define NM_DEVICE_TYPE_WIFI 2
#define NM_DEVICE_TYPE_ETHERNET 1

static void update_network(NetworkData *d) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) return;

    GError *err = NULL;
    // get overall state first
    GVariant *state_v = g_dbus_connection_call_sync(bus,
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", "org.freedesktop.NetworkManager", "State"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        1000, NULL, &err);

    if (err) {
        gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), "network-offline-symbolic");
        gtk_label_set_text(GTK_LABEL(d->label), "");
        g_error_free(err);
        g_object_unref(bus);
        return;
    }

    GVariant *inner;
    g_variant_get(state_v, "(v)", &inner);
    guint32 state = g_variant_get_uint32(inner);
    g_variant_unref(inner);
    g_variant_unref(state_v);

    if (state < NM_STATE_CONNECTED_GLOBAL) {
        gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), "network-offline-symbolic");
        gtk_label_set_text(GTK_LABEL(d->label), "");
        g_object_unref(bus);
        return;
    }

    // connected - get the primary connection to figure out wifi vs ethernet
    GVariant *primary_v = g_dbus_connection_call_sync(bus,
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.DBus.Properties",
        "Get",
        g_variant_new("(ss)", "org.freedesktop.NetworkManager", "PrimaryConnection"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        1000, NULL, &err);

    bool is_wifi = false;
    char ssid[64] = "";

    if (!err && primary_v) {
        GVariant *pconn;
        g_variant_get(primary_v, "(v)", &pconn);
        const char *conn_path = g_variant_get_string(pconn, NULL);

        // check connection type
        if (strcmp(conn_path, "/") != 0) {
            GVariant *type_v = g_dbus_connection_call_sync(bus,
                "org.freedesktop.NetworkManager",
                conn_path,
                "org.freedesktop.DBus.Properties",
                "Get",
                g_variant_new("(ss)", "org.freedesktop.NetworkManager.Connection.Active", "Type"),
                G_VARIANT_TYPE("(v)"),
                G_DBUS_CALL_FLAGS_NONE,
                500, NULL, &err);

            if (!err && type_v) {
                GVariant *type_inner;
                g_variant_get(type_v, "(v)", &type_inner);
                const char *type_str = g_variant_get_string(type_inner, NULL);
                is_wifi = (strcmp(type_str, "802-11-wireless") == 0);
                g_variant_unref(type_inner);
                g_variant_unref(type_v);
            }
            if (err) { g_error_free(err); err = NULL; }
        }

        g_variant_unref(pconn);
        g_variant_unref(primary_v);
    }
    if (err) { g_error_free(err); err = NULL; }

    const char *icon;
    if (is_wifi) {
        icon = "network-wireless-signal-excellent-symbolic";
        // TODO: get actual signal strength and pick appropriate icon
    } else {
        icon = "network-wired-symbolic";
    }

    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon);
    if (d->show_ssid && is_wifi && ssid[0]) {
        gtk_label_set_text(GTK_LABEL(d->label), ssid);
        gtk_widget_set_visible(d->label, true);
    } else {
        gtk_widget_set_visible(d->label, false);
    }

    g_object_unref(bus);
}

static void network_destroy(GtkWidget *widget) {
    NetworkData *d = g_object_get_data(G_OBJECT(widget), "net-data");
    if (d && d->timer_id)
        g_source_remove(d->timer_id);
}

static gboolean poll_network(gpointer data) {
    update_network(data);
    return G_SOURCE_CONTINUE;
}

static GtkWidget *network_build(GtkOrientation orient, toml_table_t *opts) {
    NetworkData *d = g_new0(NetworkData, 1);
    d->show_ssid = config_bool(opts, "show_ssid", true);

    d->box   = gtk_box_new(orient, 2);
    d->icon  = gtk_image_new_from_icon_name("network-offline-symbolic");
    d->label = gtk_label_new("");

    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_box_append(GTK_BOX(d->box), d->icon);
    gtk_box_append(GTK_BOX(d->box), d->label);
    gtk_widget_add_css_class(d->box, "panel-network");

    g_object_set_data(G_OBJECT(d->box), "net-data", d);

    update_network(d);
    // update every 15s - should be enough for network status
    d->timer_id = g_timeout_add_seconds(15, poll_network, d);

    return d->box;
}

const ObwlModule module_network = {
    .name    = "network",
    .build   = network_build,
    .destroy = network_destroy,
};
