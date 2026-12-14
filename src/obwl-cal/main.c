#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include "../common/layer.h"
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <time.h>

// obwl-cal: calendar overlay toggled over DBus, anchored below the panel

static const char CAL_CSS[] =
    "window.obwl-cal, window.obwl-cal.background, window.obwl-cal.csd { background: none; border: none; box-shadow: none; }"
    ".cal-card {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  border-radius: 16px;"
    "  border: 1px solid alpha(@theme_fg_color, 0.12);"
    "  box-shadow: 0 8px 16px -4px rgba(0, 0, 0, 0.40),"
    "              0 2px 4px rgba(0, 0, 0, 0.20),"
    "              inset 0 1px 0 alpha(@theme_fg_color, 0.06);"
    "}"
    ".cal-time {"
    "  font-size: 3rem;"
    "  font-weight: 300;"
    "  color: @theme_fg_color;"
    "  margin-top: 4px;"
    "}"
    ".cal-date {"
    "  font-size: 0.93rem;"
    "  font-weight: 500;"
    "  color: @theme_fg_color;"
    "  opacity: 0.70;"
    "  margin-bottom: 8px;"
    "}"
    "calendar { color: @theme_fg_color; background: transparent; }"
    "calendar header { color: @theme_fg_color; background: transparent; }"
    "calendar header label { color: @theme_fg_color; font-weight: 600; }"
    "calendar header button { color: @theme_fg_color; background: transparent; border: none; }"
    "calendar header button:hover { background-color: alpha(@theme_fg_color, 0.10); border-radius: 6px; }"
    "calendar grid label {"
    "  color: @theme_fg_color;"
    "  min-width: 2.2em;"
    "  min-height: 2.2em;"
    "  padding: 0;"
    "}"
    "calendar grid label.day-name { opacity: 0.50; font-size: 0.79rem; }"
    "calendar grid label.other-month { opacity: 0.25; }"
    "calendar grid label.today { color: @theme_selected_bg_color; font-weight: 700; }"
    // cells stretch to the header width so a gradient keeps the mark a true circle
    "calendar grid label:selected {"
    "  background: radial-gradient(circle closest-side, @theme_selected_bg_color 94%, transparent 100%);"
    "  color: @theme_selected_fg_color;"
    "}"
    ;

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    GtkWidget      *time_lbl;
    GtkWidget      *date_lbl;
    bool            visible;
    guint           tick_id;
} CalState;

static CalState *g_cal = NULL;

static void update_time(void) {
    if (!g_cal || !g_cal->time_lbl) return;
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char tbuf[16], dbuf[64];
    strftime(tbuf, sizeof(tbuf), "%H:%M", tm);
    strftime(dbuf, sizeof(dbuf), "%A, %B %-d  %Y", tm);
    gtk_label_set_text(GTK_LABEL(g_cal->time_lbl), tbuf);
    gtk_label_set_text(GTK_LABEL(g_cal->date_lbl), dbuf);
}

static gboolean on_tick(gpointer data) {
    (void)data;
    update_time();
    return G_SOURCE_CONTINUE;
}

static guint g_hide_timer = 0;
static void cal_hide(void);  // forward declaration

static gboolean do_focus_hide(gpointer data) {
    (void)data;
    g_hide_timer = 0;
    // only hide if still visible AND focus really left (not back)
    if (g_cal && g_cal->visible && !gtk_window_is_active(g_cal->win))
        cal_hide();
    return G_SOURCE_REMOVE;
}

static void on_focus_change(GtkWindow *win, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    if (!gtk_window_is_active(win)) {
        // the compositor needs a beat to hand us focus after present()
        if (!g_hide_timer)
            g_hide_timer = g_timeout_add(400, do_focus_hide, NULL);
    } else {
        if (g_hide_timer) {
            g_source_remove(g_hide_timer);
            g_hide_timer = 0;
        }
    }
}

static void cal_hide(void) {
    if (!g_cal || !g_cal->visible) return;
    if (g_hide_timer) { g_source_remove(g_hide_timer); g_hide_timer = 0; }
    g_cal->visible = false;
    gtk_widget_set_visible(GTK_WIDGET(g_cal->win), false);
}

static gboolean enable_focus_watch(gpointer data) {
    (void)data;
    if (g_cal && g_cal->visible)
        g_signal_connect(g_cal->win, "notify::is-active",
            G_CALLBACK(on_focus_change), NULL);
    return G_SOURCE_REMOVE;
}

static void cal_show(void) {
    if (!g_cal || g_cal->visible) return;
    g_signal_handlers_disconnect_by_func(g_cal->win,
        G_CALLBACK(on_focus_change), NULL);
    g_cal->visible = true;
    update_time();
    gtk_widget_set_visible(GTK_WIDGET(g_cal->win), true);
    gtk_window_present(g_cal->win);
    // wait before watching focus or the handler hides us right away
    g_timeout_add(400, enable_focus_watch, NULL);
}

static void cal_toggle(void) {
    if (g_cal && g_cal->visible) cal_hide();
    else cal_show();
}

static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
    guint keycode, GdkModifierType state, gpointer data)
{
    (void)ctrl; (void)keycode; (void)state; (void)data;
    if (keyval == GDK_KEY_Escape) { cal_hide(); return true; }
    return false;
}

static void apply_gtk_setting(const char *prop, GVariant *params) {
    const char *name = NULL;
    g_variant_get(params, "(&s)", &name);
    if (name) g_object_set(gtk_settings_get_default(), prop, name, NULL);
}

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;
    if (strcmp(method, "Toggle") == 0) {
        layer_popup_anchor(g_cal->win, NULL, -2);
        cal_toggle();
    }
    else if (strcmp(method, "ToggleAt") == 0) {
        const char *edge;
        int pos;
        g_variant_get(params, "(&si)", &edge, &pos);
        layer_popup_anchor(g_cal->win, edge, pos);
        cal_toggle();
    }
    else if (strcmp(method, "Show")   == 0) cal_show();
    else if (strcmp(method, "Hide")   == 0) cal_hide();
    else if (strcmp(method, "SetTheme")     == 0) apply_gtk_setting("gtk-theme-name", params);
    else if (strcmp(method, "SetIconTheme") == 0) apply_gtk_setting("gtk-icon-theme-name", params);
    else if (strcmp(method, "SetFont")      == 0) apply_gtk_setting("gtk-font-name", params);
    else {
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
    "  <interface name='org.obwl.Cal'>"
    "    <method name='Toggle'/>"
    "    <method name='ToggleAt'><arg type='s' direction='in'/><arg type='i' direction='in'/></method>"
    "    <method name='Show'/>"
    "    <method name='Hide'/>"
    "    <method name='SetTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetIconTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetFont'><arg type='s' direction='in'/></method>"
    "  </interface>"
    "</node>";

static void on_name_acquired(GDBusConnection *conn, const char *name, gpointer data) {
    (void)name; (void)data;
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    g_dbus_connection_register_object(conn, "/org/obwl/Cal",
        node->interfaces[0], &vtable, NULL, NULL, NULL);
    g_dbus_node_info_unref(node);
}

static void build_window(GtkApplication *app) {
    g_cal->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_decorated(g_cal->win, false);
    gtk_widget_add_css_class(GTK_WIDGET(g_cal->win), "obwl-cal");

    gtk_layer_init_for_window(g_cal->win);
    gtk_layer_set_layer(g_cal->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_cal->win, "obwl-cal");
    gtk_layer_set_keyboard_mode(g_cal->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    layer_popup_anchor(g_cal->win, NULL, -2);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CAL_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_cal->win)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(vbox, 20);
    gtk_widget_set_margin_end(vbox, 20);
    gtk_widget_set_margin_top(vbox, 20);
    gtk_widget_set_margin_bottom(vbox, 16);

    g_cal->time_lbl = gtk_label_new("00:00");
    gtk_widget_add_css_class(g_cal->time_lbl, "cal-time");
    gtk_widget_set_halign(g_cal->time_lbl, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(vbox), g_cal->time_lbl);

    g_cal->date_lbl = gtk_label_new("");
    gtk_widget_add_css_class(g_cal->date_lbl, "cal-date");
    gtk_widget_set_halign(g_cal->date_lbl, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(vbox), g_cal->date_lbl);

    GtkWidget *cal = gtk_calendar_new();
    gtk_widget_set_halign(cal, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(vbox), cal);

    layer_popup_card(g_cal->win, vbox, "cal-card");

    GtkEventController *kp = gtk_event_controller_key_new();
    g_signal_connect(kp, "key-pressed", G_CALLBACK(on_key_pressed), NULL);
    gtk_widget_add_controller(GTK_WIDGET(g_cal->win), kp);

    g_cal->tick_id = g_timeout_add_seconds(10, on_tick, NULL);

    gtk_widget_set_visible(GTK_WIDGET(g_cal->win), false);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;
    if (g_cal)
        return;
    g_cal = g_new0(CalState, 1);
    g_cal->app = app;

    build_window(app);

    // own the name here since NON_UNIQUE skips bus registration
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.obwl.Cal",
        G_BUS_NAME_OWNER_FLAGS_REPLACE | G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT,
        NULL, on_name_acquired, NULL, NULL, NULL);

    g_application_hold(G_APPLICATION(app));
}

#ifdef OBWL_SHELL
// hosted by obwl-shell
void obwl_cal_start(GtkApplication *app) { app_activate(app, NULL); }
#else
static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    if (argc >= 1 && strstr(argv[0], "toggle")) {
        GError *err = NULL;
        GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
        if (bus) {
            // let the panel click its clock so the popup lines up
            GVariant *r = g_dbus_connection_call_sync(bus,
                "org.obwl.Panel", "/org/obwl/Panel", "org.obwl.Panel",
                "ToggleCal", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
            if (r) g_variant_unref(r);
            else g_dbus_connection_call_sync(bus,
                "org.obwl.Cal", "/org/obwl/Cal", "org.obwl.Cal",
                "Toggle", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
            g_object_unref(bus);
        }
        if (err) g_error_free(err);
        return 0;
    }

    GtkApplication *app = gtk_application_new("org.obwl.Cal",
        G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    if (g_cal) {
        if (g_cal->tick_id) g_source_remove(g_cal->tick_id);
        g_free(g_cal);
    }
    g_object_unref(app);
    return status;
}
#endif
