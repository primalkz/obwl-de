#include "ipc.h"
#include "log.h"

#define OBWL_DBUS_TIMEOUT 2000  // 2s - enough for local IPC

GDBusConnection *ipc_bus(void) {
    static GDBusConnection *bus = NULL;
    if (!bus) {
        GError *err = NULL;
        bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
        if (err) {
            log_error("can't connect to session bus: %s", err->message);
            g_error_free(err);
        }
    }
    return bus;
}

guint ipc_own_name(const char *name,
    GBusNameAcquiredCallback on_acquired,
    GBusNameLostCallback on_lost,
    gpointer user_data)
{
    guint id = g_bus_own_name(G_BUS_TYPE_SESSION, name,
        G_BUS_NAME_OWNER_FLAGS_NONE,
        NULL, on_acquired, on_lost,
        user_data, NULL);

    if (!id)
        log_error("failed to own DBus name: %s", name);

    return id;
}

void ipc_call(const char *dest, const char *path,
    const char *iface, const char *method, GVariant *args)
{
    GDBusConnection *bus = ipc_bus();
    if (!bus) return;

    g_dbus_connection_call(bus, dest, path, iface, method,
        args, NULL,
        G_DBUS_CALL_FLAGS_NONE,
        OBWL_DBUS_TIMEOUT,
        NULL, NULL, NULL);
}

GVariant *ipc_call_sync(const char *dest, const char *path,
    const char *iface, const char *method,
    GVariant *args, GError **err)
{
    GDBusConnection *bus = ipc_bus();
    if (!bus) return NULL;

    return g_dbus_connection_call_sync(bus, dest, path, iface, method,
        args, NULL,
        G_DBUS_CALL_FLAGS_NONE,
        OBWL_DBUS_TIMEOUT,
        NULL, err);
}

void ipc_emit(GDBusConnection *conn, const char *path,
    const char *iface, const char *signal, GVariant *args)
{
    GError *err = NULL;
    g_dbus_connection_emit_signal(conn, NULL, path, iface, signal, args, &err);
    if (err) {
        log_warn("signal emit failed (%s.%s): %s", iface, signal, err->message);
        g_error_free(err);
    }
}
