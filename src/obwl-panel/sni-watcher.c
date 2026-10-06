#include <gio/gio.h>
#include <stdbool.h>
#include <string.h>

#include "../common/log.h"

// StatusNotifierWatcher so tray apps have a host without waybar

#define IFACE "org.kde.StatusNotifierWatcher"
#define PATH  "/StatusNotifierWatcher"

static GDBusConnection *g_conn;
static GPtrArray *g_items;
static GHashTable *g_watches;  // bus name to watch id

static const char XML[] =
    "<node><interface name='" IFACE "'>"
    "<method name='RegisterStatusNotifierItem'><arg type='s' direction='in'/></method>"
    "<method name='RegisterStatusNotifierHost'><arg type='s' direction='in'/></method>"
    "<property name='RegisteredStatusNotifierItems' type='as' access='read'/>"
    "<property name='IsStatusNotifierHostRegistered' type='b' access='read'/>"
    "<property name='ProtocolVersion' type='i' access='read'/>"
    "<signal name='StatusNotifierItemRegistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierItemUnregistered'><arg type='s'/></signal>"
    "<signal name='StatusNotifierHostRegistered'/>"
    "</interface></node>";

static void emit(const char *signal, const char *item) {
    g_dbus_connection_emit_signal(g_conn, NULL, PATH, IFACE, signal,
        item ? g_variant_new("(s)", item) : NULL, NULL);
}

static void on_vanished(GDBusConnection *conn, const char *name, gpointer data) {
    size_t n = strlen(name);
    for (guint i = g_items->len; i-- > 0;) {
        const char *item = g_ptr_array_index(g_items, i);
        if (strncmp(item, name, n) == 0 && (item[n] == '/' || item[n] == 0)) {
            emit("StatusNotifierItemUnregistered", item);
            g_ptr_array_remove_index(g_items, i);
        }
    }
    g_hash_table_remove(g_watches, name);
}

static void method_call(GDBusConnection *conn, const char *sender, const char *path,
    const char *iface, const char *method, GVariant *params,
    GDBusMethodInvocation *inv, gpointer data)
{
    const char *arg;
    g_variant_get(params, "(&s)", &arg);
    if (strcmp(method, "RegisterStatusNotifierItem") == 0) {
        // libappindicator passes a path and everyone else their bus name
        char *item = arg[0] == '/' ? g_strconcat(sender, arg, NULL) : g_strdup(arg);
        char *bus = arg[0] == '/' ? g_strdup(sender) : g_strndup(arg, strcspn(arg, "/"));
        bool known = false;
        for (guint i = 0; i < g_items->len && !known; i++)
            known = strcmp(g_ptr_array_index(g_items, i), item) == 0;
        if (!known) {
            g_ptr_array_add(g_items, g_strdup(item));
            emit("StatusNotifierItemRegistered", item);
        }
        if (!g_hash_table_contains(g_watches, bus))
            g_hash_table_insert(g_watches, g_strdup(bus), GUINT_TO_POINTER(
                g_bus_watch_name_on_connection(conn, bus, G_BUS_NAME_WATCHER_FLAGS_NONE,
                    NULL, on_vanished, NULL, NULL)));
        g_free(bus);
        g_free(item);
    } else {
        emit("StatusNotifierHostRegistered", NULL);
    }
    g_dbus_method_invocation_return_value(inv, NULL);
}

static GVariant *get_property(GDBusConnection *conn, const char *sender, const char *path,
    const char *iface, const char *prop, GError **err, gpointer data)
{
    if (strcmp(prop, "RegisteredStatusNotifierItems") == 0)
        return g_variant_new_strv((const char * const *)g_items->pdata, g_items->len);
    if (strcmp(prop, "IsStatusNotifierHostRegistered") == 0)
        return g_variant_new_boolean(true);
    return g_variant_new_int32(0);
}

static void unwatch(gpointer id) {
    g_bus_unwatch_name(GPOINTER_TO_UINT(id));
}

void sni_watcher_start(void) {
    static const GDBusInterfaceVTable vtable = {method_call, get_property, NULL, {0}};
    g_conn = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!g_conn) return;
    g_items = g_ptr_array_new_with_free_func(g_free);
    g_watches = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, unwatch);

    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(XML, NULL);
    g_dbus_connection_register_object(g_conn, PATH, node->interfaces[0], &vtable, NULL, NULL, NULL);
    g_dbus_node_info_unref(node);
    // if waybar or plasma already own it their watcher keeps working for us
    g_bus_own_name_on_connection(g_conn, IFACE, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
    log_info("tray watcher registered");
}
