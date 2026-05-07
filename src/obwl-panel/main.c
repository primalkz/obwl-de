#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>

#include "panel-window.h"
#include "../common/log.h"
#include "../common/ipc.h"

static PanelWindow *g_panel = NULL;
static guint g_name_owner   = 0;

// DBus interface: org.obwl.Panel
// methods: Reload()
static const char PANEL_IFACE[] = "org.obwl.Panel";
static const char PANEL_PATH[]  = "/org/obwl/Panel";

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)params; (void)data;

    if (strcmp(method, "Reload") == 0) {
        if (g_panel)
            panel_window_reload(g_panel);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "Unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static void on_name_acquired(GDBusConnection *conn, const char *name, gpointer data) {
    (void)name; (void)data;

    static const char iface_xml[] =
        "<node>"
        "  <interface name='org.obwl.Panel'>"
        "    <method name='Reload'/>"
        "  </interface>"
        "</node>";

    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, PANEL_PATH,
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("register object: %s", err->message); g_error_free(err); }
}

static void on_name_lost(GDBusConnection *conn, const char *name, gpointer data) {
    (void)conn; (void)data;
    log_warn("lost DBus name: %s", name);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    g_panel = panel_window_new(app);

    g_name_owner = g_bus_own_name(G_BUS_TYPE_SESSION,
        "org.obwl.Panel",
        G_BUS_NAME_OWNER_FLAGS_NONE,
        NULL, on_name_acquired, on_name_lost,
        NULL, NULL);

    // keep alive since GtkApplicationWindow is not the "main" window in the
    // usual sense - we never show a normal window
    g_application_hold(G_APPLICATION(app));
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("panel", LOG_INFO);

    GtkApplication *app = gtk_application_new("org.obwl.Panel",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);

    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);

    if (g_panel) panel_window_free(g_panel);
    if (g_name_owner) g_bus_unown_name(g_name_owner);

    g_object_unref(app);
    return status;
}
