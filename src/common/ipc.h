#pragma once

#include <gio/gio.h>
#include <stdbool.h>

/* DBus helpers - we use the session bus for everything.
 * These just reduce boilerplate in each component. */

// get the session bus - shared singleton, don't unref
GDBusConnection *ipc_bus(void);

// own a well-known name on the session bus
// returns the owner id, or 0 on failure
guint ipc_own_name(const char *name,
    GBusNameAcquiredCallback on_acquired,
    GBusNameLostCallback on_lost,
    gpointer user_data);

// call a method on another component - fire and forget
void ipc_call(const char *dest, const char *path,
    const char *iface, const char *method,
    GVariant *args);  // args can be NULL

// call a method and get the reply (synchronous, short timeout)
GVariant *ipc_call_sync(const char *dest, const char *path,
    const char *iface, const char *method,
    GVariant *args, GError **err);

// emit a signal on our own path
void ipc_emit(GDBusConnection *conn, const char *path,
    const char *iface, const char *signal,
    GVariant *args);
