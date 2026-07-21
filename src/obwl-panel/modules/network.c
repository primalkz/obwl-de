#include "../module.h"
#include "../../common/ipc.h"

#include <gio/gio.h>
#include <string.h>

/* network status from NetworkManager signals, no polling. clicking opens
 * the control center which has the real wifi UI */

#define NM_BUS     "org.freedesktop.NetworkManager"
#define NM_PATH    "/org/freedesktop/NetworkManager"
#define NM_IFACE   NM_BUS
#define NM_STATE_CONNECTED 70

typedef struct {
    GtkWidget       *btn;
    GtkWidget       *icon;
    GDBusConnection *bus;
    guint            state_sub;
    GCancellable    *cancel;
} NetworkData;

static void apply_state(NetworkData *d, guint32 state, const char *ctype) {
    bool connected = (state >= NM_STATE_CONNECTED);
    bool is_wifi   = connected && ctype && strcmp(ctype, "802-11-wireless") == 0;

    const char *icon;
    if (!connected)      icon = "network-offline-symbolic";
    else if (is_wifi)    icon = "network-wireless-signal-excellent-symbolic";
    else                 icon = "network-wired-symbolic";
    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon);
}

static void on_nm_props(GObject *src, GAsyncResult *res, gpointer data) {
    NetworkData *d = data;
    GError *err = NULL;
    GVariant *result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !result) { if (err) g_error_free(err); return; }
    if (!d->cancel || g_cancellable_is_cancelled(d->cancel)) {
        g_variant_unref(result);
        return;
    }
    GVariant *dict;
    g_variant_get(result, "(@a{sv})", &dict);

    guint32 state = 0;
    GVariant *sv = g_variant_lookup_value(dict, "State", NULL);
    if (sv) { state = g_variant_get_uint32(sv); g_variant_unref(sv); }

    const char *ctype = NULL;
    GVariant *ct = g_variant_lookup_value(dict, "PrimaryConnectionType", NULL);
    if (ct && g_variant_is_of_type(ct, G_VARIANT_TYPE_STRING))
        ctype = g_variant_get_string(ct, NULL);

    apply_state(d, state, ctype);

    if (ct)   g_variant_unref(ct);
    g_variant_unref(dict);
    g_variant_unref(result);
}

static void fetch_nm_state(NetworkData *d) {
    if (!d->bus) return;
    if (d->cancel && g_cancellable_is_cancelled(d->cancel)) return;
    g_dbus_connection_call(d->bus,
        NM_BUS, NM_PATH, "org.freedesktop.DBus.Properties", "GetAll",
        g_variant_new("(s)", NM_IFACE),
        G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
        800, d->cancel, on_nm_props, d);
}

static void on_state_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    NetworkData *d = data;
    guint32 new_state = 0;
    g_variant_get(params, "(uuu)", &new_state, NULL, NULL);
    fetch_nm_state(d);
}

// the AP list lives in the control center so don't build it twice
static void on_btn_clicked(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    ipc_call("org.obwl.Control", "/org/obwl/Control",
        "org.obwl.Control", "Toggle", NULL);
}

static gboolean network_do_free(gpointer p) {
    NetworkData *d = p;
    if (d->bus) g_object_unref(d->bus);
    g_free(d);
    return G_SOURCE_REMOVE;
}

static void network_destroy(GtkWidget *w, gpointer data) {
    (void)w;
    NetworkData *d = data;
    if (!d) return;
    if (d->cancel) {
        g_cancellable_cancel(d->cancel);
        g_object_unref(d->cancel);
        d->cancel = NULL;
    }
    if (d->bus && d->state_sub)
        g_dbus_connection_signal_unsubscribe(d->bus, d->state_sub);
    g_idle_add_full(G_PRIORITY_LOW, network_do_free, d, NULL);
}

static GtkWidget *network_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient; (void)opts;

    NetworkData *d = g_new0(NetworkData, 1);

    d->btn = gtk_button_new();
    gtk_widget_add_css_class(d->btn, "panel-network");
    gtk_widget_add_css_class(d->btn, "flat");
    gtk_widget_set_tooltip_text(d->btn, "Network (click for wifi settings)");

    d->icon = gtk_image_new_from_icon_name("network-offline-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_button_set_child(GTK_BUTTON(d->btn), d->icon);

    g_signal_connect(d->btn, "clicked", G_CALLBACK(on_btn_clicked), d);
    g_signal_connect(d->btn, "destroy", G_CALLBACK(network_destroy), d);

    d->cancel = g_cancellable_new();

    GError *err = NULL;
    d->bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (err || !d->bus) { if (err) g_error_free(err); return d->btn; }

    d->state_sub = g_dbus_connection_signal_subscribe(d->bus,
        NM_BUS, NM_IFACE, "StateChanged", NM_PATH, NULL,
        G_DBUS_SIGNAL_FLAGS_NONE, on_state_changed, d, NULL);

    fetch_nm_state(d);
    return d->btn;
}

const ObwlModule module_network = {
    .name    = "network",
    .build   = network_build,
};
