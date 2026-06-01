#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "../common/log.h"

/* on-screen display for volume and brightness.
 * shows a small popup with an icon and progress bar when media keys are pressed.
 * hides itself after 1.5 seconds. */

static GtkWindow  *g_win     = NULL;
static GtkWidget  *g_icon    = NULL;
static GtkWidget  *g_bar     = NULL;
static GtkWidget  *g_label   = NULL;
static guint       g_hide_id = 0;

static const char OSD_CSS[] =
    // OSD uses theme colors so it looks right on both light and dark themes
    "window.osd {"
    "  background-color: @theme_base_color;"
    "  border-radius: 14px;"
    "  border: 1px solid @borders;"
    "}"
    "window.osd progressbar trough {"
    "  background-color: alpha(@theme_fg_color, 0.14);"
    "  border-radius: 3px;"
    "  min-height: 5px;"
    "}"
    "window.osd progressbar progress {"
    "  background-color: @theme_selected_bg_color;"
    "  border-radius: 3px;"
    "}"
    ".osd-label {"
    "  font-size: 11px;"
    "  font-weight: 600;"
    "  color: @theme_fg_color;"
    "  opacity: 0.65;"
    "}";

static gboolean hide_osd(gpointer data) {
    (void)data;
    gtk_widget_set_visible(GTK_WIDGET(g_win), false);
    g_hide_id = 0;
    return G_SOURCE_REMOVE;
}

static void show_osd(const char *icon_name, double fraction, int pct, bool muted) {
    gtk_image_set_from_icon_name(GTK_IMAGE(g_icon), icon_name);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(g_bar),
        CLAMP(fraction, 0.0, 1.0));

    char buf[32];
    if (muted) {
        snprintf(buf, sizeof(buf), "Muted");
    } else {
        snprintf(buf, sizeof(buf), "%d%%", pct);
    }
    gtk_label_set_text(GTK_LABEL(g_label), buf);

    gtk_widget_set_visible(GTK_WIDGET(g_win), true);
    gtk_window_present(g_win);

    // reset the auto-hide timer
    if (g_hide_id)
        g_source_remove(g_hide_id);
    g_hide_id = g_timeout_add(1500, hide_osd, NULL);
}

// --- actual volume/brightness control ---

static void handle_volume(const char *arg) {
    char cmd[128];
    if (strcmp(arg, "mute") == 0 || strcmp(arg, "mic-mute") == 0) {
        const char *target = strcmp(arg, "mute") == 0
            ? "@DEFAULT_AUDIO_SINK@"
            : "@DEFAULT_AUDIO_SOURCE@";
        snprintf(cmd, sizeof(cmd), "wpctl set-mute %s toggle", target);
        g_spawn_command_line_async(cmd, NULL);

        char *out = NULL;
        snprintf(cmd, sizeof(cmd), "wpctl get-volume %s", target);
        g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
        bool muted = out && strstr(out, "[MUTED]");
        g_free(out);

        show_osd(muted ? "audio-volume-muted-symbolic" : "audio-volume-medium-symbolic",
            0.5, 50, muted);
        return;
    }

    // "+5" or "-5" style
    bool is_up = (arg[0] == '+');
    int step = abs(atoi(arg));
    if (step == 0) step = 5;

    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%%c",
        step, is_up ? '+' : '-');
    g_spawn_command_line_async(cmd, NULL);

    // give wpctl a moment to apply then read back
    g_usleep(50000);

    char *out = NULL;
    g_spawn_command_line_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@",
        &out, NULL, NULL, NULL);

    double vol = 0.0;
    bool muted = false;
    if (out) {
        sscanf(out, "Volume: %lf", &vol);
        muted = strstr(out, "[MUTED]") != NULL;
        g_free(out);
    }

    int pct = (int)round(vol * 100.0);
    const char *icon;
    if (muted || pct == 0) icon = "audio-volume-muted-symbolic";
    else if (pct < 33)     icon = "audio-volume-low-symbolic";
    else if (pct < 66)     icon = "audio-volume-medium-symbolic";
    else                   icon = "audio-volume-high-symbolic";

    show_osd(icon, vol, pct, muted);
}

static void handle_brightness(const char *arg) {
    bool is_up = (arg[0] == '+');
    int step = abs(atoi(arg));
    if (step == 0) step = 5;

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "brightnessctl set %d%%%c",
        step, is_up ? '+' : '-');
    g_spawn_command_line_async(cmd, NULL);

    g_usleep(50000);

    char *out = NULL;
    g_spawn_command_line_sync("brightnessctl get", &out, NULL, NULL, NULL);
    char *max_out = NULL;
    g_spawn_command_line_sync("brightnessctl max", &max_out, NULL, NULL, NULL);

    double fraction = 0.5;
    if (out && max_out) {
        long cur = atol(out);
        long max = atol(max_out);
        fraction = max > 0 ? (double)cur / (double)max : 0.5;
    }
    g_free(out);
    g_free(max_out);

    int pct = (int)round(fraction * 100.0);
    show_osd("display-brightness-symbolic", fraction, pct, false);
}

// --- DBus: org.obwl.Osd.Show(icon, value) ---

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "Show") == 0) {
        const char *icon;
        double value;
        g_variant_get(params, "(&sd)", &icon, &value);
        int pct = (int)round(value * 100.0);
        show_osd(icon, value, pct, false);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "Unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Osd'>"
    "    <method name='Show'>"
    "      <arg type='s' name='icon'  direction='in'/>"
    "      <arg type='d' name='value' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

static void build_osd_window(void) {
    g_win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_decorated(g_win, false);
    gtk_widget_add_css_class(GTK_WIDGET(g_win), "osd");

    gtk_layer_init_for_window(g_win);
    gtk_layer_set_layer(g_win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_win, "obwl-osd");
    gtk_layer_set_exclusive_zone(g_win, -1);
    gtk_layer_set_keyboard_mode(g_win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    // center-bottom
    gtk_layer_set_anchor(g_win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_margin(g_win, GTK_LAYER_SHELL_EDGE_BOTTOM, 60);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_start(box,   16);
    gtk_widget_set_margin_end(box,     16);
    gtk_widget_set_margin_top(box,     12);
    gtk_widget_set_margin_bottom(box,  12);
    gtk_widget_set_size_request(box, 220, -1);

    g_icon = gtk_image_new_from_icon_name("audio-volume-medium-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(g_icon), 22);
    gtk_box_append(GTK_BOX(box), g_icon);

    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_hexpand(inner, true);

    g_bar = gtk_progress_bar_new();
    gtk_widget_set_hexpand(g_bar, true);
    gtk_box_append(GTK_BOX(inner), g_bar);

    g_label = gtk_label_new("");
    gtk_widget_add_css_class(g_label, "osd-label");
    gtk_widget_set_halign(g_label, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(inner), g_label);

    gtk_box_append(GTK_BOX(box), inner);
    gtk_window_set_child(g_win, box);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, OSD_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_win)),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    // start hidden
    gtk_widget_set_visible(GTK_WIDGET(g_win), false);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    build_osd_window();

    GDBusConnection *conn = g_application_get_dbus_connection(G_APPLICATION(app));
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, "/org/obwl/Osd",
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("register: %s", err->message); g_error_free(err); }
    log_info("DBus interface registered");

    g_application_hold(G_APPLICATION(app));
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("osd", LOG_INFO);

    // obwl-osd-tool volume +5 / brightness -5 / mute
    // just runs the action then sends the DBus show call
    if (argc >= 3 && strcmp(argv[1], "volume") == 0) {
        handle_volume(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "brightness") == 0) {
        handle_brightness(argv[2]);
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "mute") == 0) {
        handle_volume("mute");
        return 0;
    }
    if (argc >= 2 && strcmp(argv[1], "mic-mute") == 0) {
        handle_volume("mic-mute");
        return 0;
    }

    GtkApplication *app = gtk_application_new("org.obwl.Osd",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);

    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
