#pragma once

#include <gio/gio.h>
#include <stdbool.h>

// session bus helpers, they just cut boilerplate in each component

// shared singleton, don't unref
GDBusConnection *ipc_bus(void);

// own a well-known name, owner id or 0 on failure
guint ipc_own_name(const char *name,
    GBusNameAcquiredCallback on_acquired,
    GBusNameLostCallback on_lost,
    gpointer user_data);

// fire and forget
void ipc_call(const char *dest, const char *path,
    const char *iface, const char *method,
    GVariant *args);  // args can be NULL

// synchronous with a short timeout
GVariant *ipc_call_sync(const char *dest, const char *path,
    const char *iface, const char *method,
    GVariant *args, GError **err);

// emit a signal on our own path
void ipc_emit(GDBusConnection *conn, const char *path,
    const char *iface, const char *signal,
    GVariant *args);
