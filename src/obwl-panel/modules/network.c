#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* network status via NetworkManager.
 *
 * NM exposes two useful properties directly on /org/freedesktop/NetworkManager:
 *   State                : u  (70 = connected globally)
 *   PrimaryConnectionType: s  ("802-11-wireless", "802-3-ethernet", ...)
 *
 * We use PrimaryConnectionType instead of chasing the ActiveConnection object
 * path and querying its Type property separately - one call, no null issues. */

typedef struct {
    GtkWidget *icon;
    GtkWidget *box;
    guint      timer_id;
} NetworkData;

#define NM_STATE_CONNECTED_GLOBAL 70
#define NM_BUS   "org.freedesktop.NetworkManager"
#define NM_PATH  "/org/freedesktop/NetworkManager"
#define NM_IFACE "org.freedesktop.NetworkManager"

static void update_network(NetworkData *d) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) {
        gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), "network-offline-symbolic");
        return;
    }

    // fetch State and PrimaryConnectionType together
    GError *err = NULL;
    GVariant *all = g_dbus_connection_call_sync(bus,
        NM_BUS, NM_PATH, "org.freedesktop.DBus.Properties",
        "GetAll",
        g_variant_new("(s)", NM_IFACE),
        G_VARIANT_TYPE("(a{sv})"),
        G_DBUS_CALL_FLAGS_NONE,
        1000, NULL, &err);

    g_object_unref(bus);

    if (err || !all) {
        if (err) g_error_free(err);
        gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), "network-offline-symbolic");
        return;
    }

    GVariant *dict;
    g_variant_get(all, "(@a{sv})", &dict);

    // read State
    guint32 state = 0;
    GVariant *sv = g_variant_lookup_value(dict, "State", NULL);
    if (sv) {
        state = g_variant_get_uint32(sv);
        g_variant_unref(sv);
    }

    // read PrimaryConnectionType
    const char *conn_type = NULL;
    GVariant *ct = g_variant_lookup_value(dict, "PrimaryConnectionType", NULL);
    if (ct) {
        if (g_variant_is_of_type(ct, G_VARIANT_TYPE_STRING))
            conn_type = g_variant_get_string(ct, NULL);
        // keep conn_type alive until we use it, then unref below
    }

    const char *icon;
    if (state < NM_STATE_CONNECTED_GLOBAL) {
        icon = "network-offline-symbolic";
    } else if (conn_type && strcmp(conn_type, "802-11-wireless") == 0) {
        icon = "network-wireless-signal-excellent-symbolic";
    } else {
        icon = "network-wired-symbolic";
    }

    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon);

    if (ct) g_variant_unref(ct);
    g_variant_unref(dict);
    g_variant_unref(all);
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
    (void)opts;
    NetworkData *d = g_new0(NetworkData, 1);

    d->box  = gtk_box_new(orient, 2);
    d->icon = gtk_image_new_from_icon_name("network-offline-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_box_append(GTK_BOX(d->box), d->icon);
    gtk_widget_add_css_class(d->box, "panel-network");

    g_object_set_data(G_OBJECT(d->box), "net-data", d);

    update_network(d);
    d->timer_id = g_timeout_add_seconds(15, poll_network, d);

    return d->box;
}

const ObwlModule module_network = {
    .name    = "network",
    .build   = network_build,
    .destroy = network_destroy,
};
