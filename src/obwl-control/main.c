#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>

#include "wifi.h"
#include "bluetooth.h"
#include "audio.h"
#include "../common/log.h"
#include "../common/ipc.h"

/* obwl-control: full control center as a layer-shell overlay.
 * launched once at session start (by session-children supervisor).
 * shows/hides via DBus Toggle() call — no process spawn overhead.
 * sections: wifi (libnm), bluetooth (org.bluez), audio (wpctl/pactl). */

static const char CONTROL_CSS[] =
    "window.obwl-control {"
    "  background-color: @theme_base_color;"
    "  border-radius: 14px;"
    "  border: none;"
    "  box-shadow: 0 6px 24px alpha(@theme_fg_color, 0.14),"
    "              0 1px  4px alpha(@theme_fg_color, 0.08);"
    "}"
    // section separators
    ".ctrl-sep { margin: 6px 14px; }"
    // scale tracks match panel.css
    "window.obwl-control scale trough {"
    "  background-color: alpha(@theme_fg_color, 0.14);"
    "  min-height: 4px;"
    "  border-radius: 2px;"
    "}"
    "window.obwl-control scale highlight {"
    "  background-color: @theme_selected_bg_color;"
    "  border-radius: 2px;"
    "}"
    "window.obwl-control scale slider {"
    "  all: unset;"
    "  background-color: @theme_fg_color;"
    "  border-radius: 50%;"
    "  min-width: 14px;"
    "  min-height: 14px;"
    "  margin: -5px 0;"
    "}"
    // quick action buttons at the bottom
    ".ctrl-action {"
    "  border-radius: 8px;"
    "  padding: 6px 10px;"
    "  font-size: 11px;"
    "}"
    ;

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    bool            visible;

    WifiPanel      *wifi;
    BluetoothPanel *bt;
    AudioPanel     *audio;
} ControlState;

static ControlState *g_ctrl = NULL;

// forward decl so on_quick_action_clicked can call ctrl_hide
static void ctrl_hide(void);

// GClosureNotify wrapper for g_free (needs two-arg signature)
static void closure_free_cmd(gpointer data, GClosure *closure) {
    (void)closure; g_free(data);
}

static void on_quick_action_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    g_spawn_command_line_async((const char *)data, NULL);
    ctrl_hide();
}

static void ctrl_hide(void) {
    if (!g_ctrl || !g_ctrl->visible) return;
    g_ctrl->visible = false;
    gtk_widget_set_visible(GTK_WIDGET(g_ctrl->win), false);
}

static void ctrl_show(void) {
    if (!g_ctrl || g_ctrl->visible) return;
    g_ctrl->visible = true;
    gtk_widget_set_visible(GTK_WIDGET(g_ctrl->win), true);
    gtk_window_present(g_ctrl->win);
}

static void ctrl_toggle(void) {
    if (g_ctrl && g_ctrl->visible) ctrl_hide();
    else ctrl_show();
}

static void on_focus_change(GtkWindow *win, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    if (!gtk_window_is_active(win) && g_ctrl && g_ctrl->visible)
        ctrl_hide();
}

/* DBus interface: org.obwl.Control
 * methods: Toggle(), Show(), Hide(), SetTheme(s), SetIconTheme(s) */
static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if      (strcmp(method, "Toggle") == 0) ctrl_toggle();
    else if (strcmp(method, "Show")   == 0) ctrl_show();
    else if (strcmp(method, "Hide")   == 0) ctrl_hide();
    else if (strcmp(method, "SetTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-theme-name", name, NULL);
    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "unknown method: %s", method);
        return;
    }
    g_dbus_method_invocation_return_value(inv, NULL);
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Control'>"
    "    <method name='Toggle'/>"
    "    <method name='Show'/>"
    "    <method name='Hide'/>"
    "    <method name='SetTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetIconTheme'><arg type='s' direction='in'/></method>"
    "  </interface>"
    "</node>";

static void build_window(GtkApplication *app) {
    g_ctrl->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_decorated(g_ctrl->win, false);
    gtk_window_set_default_size(g_ctrl->win, 340, -1);
    gtk_widget_add_css_class(GTK_WIDGET(g_ctrl->win), "obwl-control");

    // layer shell: top-right overlay, no exclusive zone
    gtk_layer_init_for_window(g_ctrl->win);
    gtk_layer_set_layer(g_ctrl->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_ctrl->win, "obwl-control");
    gtk_layer_set_exclusive_zone(g_ctrl->win, -1);
    gtk_layer_set_keyboard_mode(g_ctrl->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    // anchor top-right, 8px from edge
    gtk_layer_set_anchor(g_ctrl->win, GTK_LAYER_SHELL_EDGE_TOP,   true);
    gtk_layer_set_anchor(g_ctrl->win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
    gtk_layer_set_margin(g_ctrl->win, GTK_LAYER_SHELL_EDGE_TOP,   44);  // below panel
    gtk_layer_set_margin(g_ctrl->win, GTK_LAYER_SHELL_EDGE_RIGHT, 8);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CONTROL_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_ctrl->win)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    // content: wifi + separator + bluetooth + separator + audio + quick actions
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(vbox, 6);
    gtk_widget_set_margin_bottom(vbox, 10);

    // wifi section
    g_ctrl->wifi = wifi_panel_new();
    gtk_box_append(GTK_BOX(vbox), wifi_panel_get_widget(g_ctrl->wifi));

    GtkWidget *sep1 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep1, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep1);

    // bluetooth section
    g_ctrl->bt = bluetooth_panel_new();
    gtk_box_append(GTK_BOX(vbox), bluetooth_panel_get_widget(g_ctrl->bt));

    GtkWidget *sep2 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep2, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep2);

    // audio section
    g_ctrl->audio = audio_panel_new();
    gtk_box_append(GTK_BOX(vbox), audio_panel_get_widget(g_ctrl->audio));

    GtkWidget *sep3 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep3, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep3);

    // quick action row: lock, settings, screenshot
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_start(actions, 14);
    gtk_widget_set_margin_end(actions, 14);
    gtk_widget_set_margin_top(actions, 6);
    gtk_widget_set_halign(actions, GTK_ALIGN_CENTER);

    const struct { const char *icon; const char *label; const char *cmd; } btns[] = {
        { "system-lock-screen-symbolic",   "Lock",       "loginctl lock-session" },
        { "preferences-system-symbolic",   "Settings",   "obwl-settings"         },
        { "view-refresh-symbolic",         "Reload DE",  "labwc -r"              },
        { NULL, NULL, NULL }
    };

    for (int i = 0; btns[i].icon; i++) {
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_add_css_class(btn, "ctrl-action");

        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *ic  = gtk_image_new_from_icon_name(btns[i].icon);
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 20);
        gtk_widget_set_halign(ic, GTK_ALIGN_CENTER);
        GtkWidget *lbl = gtk_label_new(btns[i].label);
        gtk_widget_add_css_class(lbl, "caption");
        gtk_box_append(GTK_BOX(col), ic);
        gtk_box_append(GTK_BOX(col), lbl);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        char *cmd_copy = g_strdup(btns[i].cmd);
        g_signal_connect_data(btn, "clicked",
            G_CALLBACK(on_quick_action_clicked),
            cmd_copy, closure_free_cmd, 0);

        gtk_box_append(GTK_BOX(actions), btn);
    }
    gtk_box_append(GTK_BOX(vbox), actions);

    gtk_window_set_child(g_ctrl->win, vbox);
    g_signal_connect(g_ctrl->win, "notify::is-active",
        G_CALLBACK(on_focus_change), NULL);

    // start hidden
    gtk_widget_set_visible(GTK_WIDGET(g_ctrl->win), false);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;
    g_ctrl = g_new0(ControlState, 1);
    g_ctrl->app = app;

    build_window(app);

    // register DBus
    GDBusConnection *conn = g_application_get_dbus_connection(G_APPLICATION(app));
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, "/org/obwl/Control",
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("dbus register: %s", err->message); g_error_free(err); }

    g_application_hold(G_APPLICATION(app));
    log_info("obwl-control ready");
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("control", LOG_INFO);

    // obwl-control-toggle: send DBus call and exit
    if (argc >= 1 && strstr(argv[0], "toggle")) {
        GError *err = NULL;
        GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
        if (bus) {
            g_dbus_connection_call_sync(bus,
                "org.obwl.Control", "/org/obwl/Control", "org.obwl.Control",
                "Toggle", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
            g_object_unref(bus);
        }
        if (err) g_error_free(err);
        return 0;
    }

    GtkApplication *app = gtk_application_new("org.obwl.Control",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
