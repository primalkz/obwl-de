#include "../module.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* system tray using StatusNotifierItem (KDE/modern freedesktop spec).
 * we register as a StatusNotifierHost on the session bus and watch for
 * StatusNotifierItem registrations via StatusNotifierWatcher.
 *
 * this is the spec that electron apps, discord, steam etc. all use.
 * the old XEmbed XSYSTRAY is ancient and not worth supporting on Wayland. */

typedef struct {
    char      *service;   // e.g. "org.kde.StatusNotifierItem-1234-1"
    GtkWidget *button;
} TrayItem;

typedef struct {
    GtkWidget *box;
    GList     *items;
    GtkOrientation orient;
} TrayData;

static void tray_item_free(TrayItem *item) {
    g_free(item->service);
    g_free(item);
}

static void on_new_item(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)path; (void)iface; (void)signal;
    TrayData *d = user_data;

    const char *service_name;
    g_variant_get(params, "(&s)", &service_name);

    // check we don't already have it
    for (GList *l = d->items; l; l = l->next) {
        TrayItem *item = l->data;
        if (strcmp(item->service, service_name) == 0)
            return;
    }

    // fetch the icon from the SNI via DBus
    GError *err = NULL;
    GVariant *icon_name_v = g_dbus_connection_call_sync(
        g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL),
        service_name,
        "/StatusNotifierItem",
        "org.kde.StatusNotifierItem",
        "IconName",
        NULL, NULL,
        G_DBUS_CALL_FLAGS_NONE,
        500, NULL, &err);

    const char *icon_name = "system-run-symbolic";  // fallback
    if (!err && icon_name_v) {
        g_variant_get(icon_name_v, "(&s)", &icon_name);
    }
    if (err) { g_error_free(err); err = NULL; }

    TrayItem *item = g_new0(TrayItem, 1);
    item->service = g_strdup(service_name);

    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-tray-item");
    gtk_widget_add_css_class(btn, "flat");

    GtkWidget *icon = gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
    gtk_button_set_child(GTK_BUTTON(btn), icon);

    // store service name for later lookup
    g_object_set_data_full(G_OBJECT(btn), "sni-service",
        g_strdup(service_name), g_free);

    item->button = btn;
    gtk_box_append(GTK_BOX(d->box), btn);
    d->items = g_list_append(d->items, item);

    if (icon_name_v) g_variant_unref(icon_name_v);

    log_debug("tray item added: %s", service_name);
}

static void on_item_removed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    TrayData *d = user_data;

    const char *service_name;
    g_variant_get(params, "(&s)", &service_name);

    for (GList *l = d->items; l; l = l->next) {
        TrayItem *item = l->data;
        if (strcmp(item->service, service_name) == 0) {
            gtk_box_remove(GTK_BOX(d->box), item->button);
            d->items = g_list_delete_link(d->items, l);
            tray_item_free(item);
            log_debug("tray item removed: %s", service_name);
            return;
        }
    }
}

static GtkWidget *tray_build(GtkOrientation orient, toml_table_t *opts) {
    (void)opts;

    TrayData *d = g_new0(TrayData, 1);
    d->orient = orient;
    d->box = gtk_box_new(orient, 2);
    gtk_widget_add_css_class(d->box, "panel-tray");

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) {
        log_warn("tray: no session bus");
        return d->box;
    }

    // register ourselves as a StatusNotifierHost
    g_dbus_connection_call(bus,
        "org.kde.StatusNotifierWatcher",
        "/StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
        "RegisterStatusNotifierHost",
        g_variant_new("(s)", ":obwl-panel"),
        NULL, G_DBUS_CALL_FLAGS_NONE,
        1000, NULL, NULL, NULL);

    // watch for new items
    g_dbus_connection_signal_subscribe(bus,
        "org.kde.StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
        "StatusNotifierItemRegistered",
        "/StatusNotifierWatcher",
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_new_item,
        d, NULL);

    g_dbus_connection_signal_subscribe(bus,
        "org.kde.StatusNotifierWatcher",
        "org.kde.StatusNotifierWatcher",
        "StatusNotifierItemUnregistered",
        "/StatusNotifierWatcher",
        NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_item_removed,
        d, NULL);

    g_object_set_data_full(G_OBJECT(d->box), "tray-data", d, g_free);

    return d->box;
}

const ObwlModule module_tray = {
    .name  = "tray",
    .build = tray_build,
};
