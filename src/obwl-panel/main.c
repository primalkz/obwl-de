#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>

#include "panel-window.h"
#include "../common/style.h"
#include "../common/log.h"
#include "../common/ipc.h"

static GPtrArray *g_panels = NULL;  // all active panel windows

void sni_watcher_start(void);
extern GtkWidget *clock_button;

/* org.obwl.Panel: Reload() and SetTheme(s). GtkSettings is per-process so
 * the settings app calls every component instead of just writing the file */
static const char PANEL_PATH[] = "/org/obwl/Panel";

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "Reload") == 0) {
        if (g_panels)
            panels_reload_all(g_panels);
        ipc_call("org.obwl.Desktop", "/org/obwl/Desktop", "org.obwl.Desktop", "Reload", NULL);
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "SetTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) {
            g_object_set(gtk_settings_get_default(), "gtk-theme-name", name, NULL);
            log_info("GTK theme: %s", *name ? name : "(default)");
        }
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) {
            g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
            log_info("icon theme: %s", name);
        }
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "SetCursorTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-cursor-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "SetFont") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-font-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "ToggleCal") == 0) {
        if (clock_button && gtk_widget_get_mapped(clock_button)) {
            gtk_widget_activate(clock_button);
            g_dbus_method_invocation_return_value(inv, NULL);
        } else {
            g_dbus_method_invocation_return_error(inv, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "no clock");
        }

    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "Unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Panel'>"
    "    <method name='Reload'/>"
    "    <method name='ToggleCal'/>"
    "    <method name='SetTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "    <method name='SetIconTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "    <method name='SetCursorTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    // duplicate launches re-enter here so don't build a second panel
    if (g_panels)
        return;

    obwl_follow_color_scheme();
    sni_watcher_start();
    g_panels = panels_create_all(app);

    GDBusConnection *conn = g_application_get_dbus_connection(G_APPLICATION(app));
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, PANEL_PATH,
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("register object: %s", err->message); g_error_free(err); }
    log_info("panel DBus interface registered");

    g_application_hold(G_APPLICATION(app));
}

#ifdef OBWL_SHELL
// obwl-shell hosts the bar next to the popups
void obwl_panel_start(GtkApplication *app) { app_activate(app, NULL); }
#else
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

    if (g_panels) {
        for (guint i = 0; i < g_panels->len; i++)
            panel_window_free(g_ptr_array_index(g_panels, i));
        g_ptr_array_free(g_panels, true);
    }
    g_object_unref(app);
    return status;
}
#endif
