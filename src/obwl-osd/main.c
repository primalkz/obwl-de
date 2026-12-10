#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "../common/log.h"

// volume and brightness popup, hides itself after 1.5s

static GtkWindow  *g_win     = NULL;
static GtkWidget  *g_icon    = NULL;
static GtkWidget  *g_bar     = NULL;
static GtkWidget  *g_label   = NULL;
static guint       g_hide_id = 0;

static const char OSD_CSS[] =
    // the card sits inside a bare window so its shadow is not clipped
    "window.osd, window.osd.background, window.osd.csd { background: none; border: none; box-shadow: none; outline: none; }"
    ".osd-pill {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  border-radius: 24px;"
    "  border: 1px solid alpha(@theme_fg_color, 0.08);"
    "  box-shadow: 0 6px 20px rgba(0, 0, 0, 0.35);"
    "  padding: 12px 18px;"
    "  margin: 12px;"
    "}"
    "window.osd image {"
    "  color: @theme_fg_color;"
    "  opacity: 0.80;"
    "}"
    "window.osd progressbar trough {"
    "  background-color: alpha(@theme_fg_color, 0.14);"
    "  border-radius: 4px;"
    "  min-height: 8px;"
    "}"
    "window.osd progressbar progress {"
    "  background-color: @theme_selected_bg_color;"
    "  border-radius: 4px;"
    "  min-height: 8px;"
    "}"
    ".osd-label {"
    "  font-weight: 600;"
    "  font-feature-settings: \"tnum\";"
    "  color: @theme_fg_color;"
    "  opacity: 0.8;"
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

    if (g_hide_id)
        g_source_remove(g_hide_id);
    g_hide_id = g_timeout_add(1500, hide_osd, NULL);
}

/* tool mode has no window so it sends the result over DBus to the daemon
 * that owns the surface */

static void send_show(const char *icon, double value, bool muted) {
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (err || !bus) {
        if (err) g_error_free(err);
        return;
    }
    g_dbus_connection_call_sync(bus,
        "org.obwl.Osd", "/org/obwl/Osd", "org.obwl.Osd", "Show",
        g_variant_new("(sdb)", icon, value, muted),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &err);
    if (err) g_error_free(err);
    g_object_unref(bus);
}

G_GNUC_UNUSED static void handle_volume(const char *arg) {
    char cmd[128];
    if (strcmp(arg, "mute") == 0 || strcmp(arg, "mic-mute") == 0) {
        const char *target = strcmp(arg, "mute") == 0
            ? "@DEFAULT_AUDIO_SINK@"
            : "@DEFAULT_AUDIO_SOURCE@";
        snprintf(cmd, sizeof(cmd), "wpctl set-mute %s toggle", target);
        g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);

        char *out = NULL;
        snprintf(cmd, sizeof(cmd), "wpctl get-volume %s", target);
        g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);

        double vol = 0.0;
        bool muted = false;
        if (out) {
            sscanf(out, "Volume: %lf", &vol);
            muted = strstr(out, "[MUTED]") != NULL;
            g_free(out);
        }

        send_show(muted ? "audio-volume-muted-symbolic"
                        : "audio-volume-medium-symbolic", vol, muted);
        return;
    }

    bool is_up = (arg[0] == '+');
    int step = abs(atoi(arg));
    if (step == 0) step = 5;

    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%%c",
        step, is_up ? '+' : '-');
    g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);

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

    send_show(icon, vol, muted);
}

G_GNUC_UNUSED static void handle_brightness(const char *arg) {
    bool is_up = (arg[0] == '+');
    int step = abs(atoi(arg));
    if (step == 0) step = 5;

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "brightnessctl set %d%%%c",
        step, is_up ? '+' : '-');
    g_spawn_command_line_sync(cmd, NULL, NULL, NULL, NULL);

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

    send_show("display-brightness-symbolic", fraction, false);
}


static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "Show") == 0) {
        const char *icon;
        double value;
        gboolean muted;
        g_variant_get(params, "(&sdb)", &icon, &value, &muted);
        int pct = (int)round(value * 100.0);
        show_osd(icon, value, pct, muted);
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
    "      <arg type='b' name='muted' direction='in'/>"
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
    // zone 0 keeps it above the bottom bar or dock instead of on top of it
    gtk_layer_set_exclusive_zone(g_win, 0);
    gtk_layer_set_keyboard_mode(g_win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(g_win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_margin(g_win, GTK_LAYER_SHELL_EDGE_BOTTOM, 12);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_add_css_class(box, "osd-pill");
    gtk_widget_set_size_request(box, 280, -1);

    g_icon = gtk_image_new_from_icon_name("audio-volume-medium-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(g_icon), 16);
    gtk_box_append(GTK_BOX(box), g_icon);

    g_bar = gtk_progress_bar_new();
    gtk_widget_set_hexpand(g_bar, true);
    gtk_widget_set_valign(g_bar, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), g_bar);

    g_label = gtk_label_new("");
    gtk_widget_add_css_class(g_label, "osd-label");
    gtk_label_set_width_chars(GTK_LABEL(g_label), 5);
    gtk_label_set_xalign(GTK_LABEL(g_label), 1);
    gtk_box_append(GTK_BOX(box), g_label);
    gtk_window_set_child(g_win, box);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, OSD_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_win)),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    gtk_widget_set_visible(GTK_WIDGET(g_win), false);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    if (g_win)
        return;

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

#ifdef OBWL_SHELL
// hosted by obwl-shell
void obwl_osd_start(GtkApplication *app) { app_activate(app, NULL); }
#else
static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("osd", LOG_INFO);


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
#endif
