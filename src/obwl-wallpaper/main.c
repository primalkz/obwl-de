#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gdk/wayland/gdkwayland.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <math.h>
#include <cairo/cairo.h>

#include "common/log.h"
#include "common/config.h"
#include "common/ipc.h"
#include "common/style.h"

// one window per monitor
typedef struct {
    GdkMonitor *monitor;
    GtkWindow  *win;
    GtkWidget  *picture;
    GtkWidget  *overlay;
    bool        interactive;  // primary output also hosts the desktop icons
} WallpaperOutput;

// lives in obwl-desktop built into this binary so icons share the picture surface
void obwl_desktop_start(GtkApplication *app, GtkWindow *host, GtkWidget *overlay);

static GList  *g_outputs    = NULL;
static char    g_image_path[1024] = "";
static char    g_mode[32]   = "fill";  // fill | fit | center | tile | gradient
static GDBusConnection *g_bus = NULL;


static GtkContentFit mode_to_fit(const char *mode) {
    if (strcmp(mode, "fit")    == 0) return GTK_CONTENT_FIT_CONTAIN;
    if (strcmp(mode, "center") == 0) return GTK_CONTENT_FIT_SCALE_DOWN;
    if (strcmp(mode, "tile")   == 0) return GTK_CONTENT_FIT_FILL;  // tile is done via CSS
    return GTK_CONTENT_FIT_COVER;
}

static void update_wallpaper_on_output(WallpaperOutput *out) {
    if (!g_image_path[0]) {
        gtk_picture_set_paintable(GTK_PICTURE(out->picture), NULL);
        return;
    }

    // decode at output size since a 5k jpeg is ~59 MB as a full texture
    GdkRectangle geo;
    gdk_monitor_get_geometry(out->monitor, &geo);
    double scale = gdk_monitor_get_scale(out->monitor);
    int iw = 0, ih = 0;
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    gdk_pixbuf_get_file_info(g_image_path, &iw, &ih);
    double fx = geo.width * scale / MAX(iw, 1), fy = geo.height * scale / MAX(ih, 1);
    double f = MIN(mode_to_fit(g_mode) == GTK_CONTENT_FIT_CONTAIN ? MIN(fx, fy) : MAX(fx, fy), 1.0);
    int w = iw > 0 ? MAX((int)ceil(iw * f), 1) : -1;

    GdkPixbuf *pb = gdk_pixbuf_new_from_file_at_scale(g_image_path, w, -1, TRUE, NULL);
    if (pb) {
        GdkTexture *tex = gdk_texture_new_for_pixbuf(pb);
        gtk_picture_set_paintable(GTK_PICTURE(out->picture), GDK_PAINTABLE(tex));
        g_object_unref(tex);
        g_object_unref(pb);
        malloc_trim(0);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
    if (!pb) {
        GFile *file = g_file_new_for_path(g_image_path);
        gtk_picture_set_file(GTK_PICTURE(out->picture), file);
        g_object_unref(file);
    }
    gtk_picture_set_content_fit(GTK_PICTURE(out->picture), mode_to_fit(g_mode));
}

static void update_all(void) {
    for (GList *l = g_outputs; l; l = l->next) {
        update_wallpaper_on_output(l->data);
    }
}


static void on_wallpaper_realize(GtkWidget *widget, gpointer data);  // forward decl

static WallpaperOutput *output_new(GdkMonitor *monitor, bool primary) {
    WallpaperOutput *out = g_new0(WallpaperOutput, 1);
    out->monitor = monitor;
    out->interactive = primary;

    out->win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_decorated(out->win, false);

    gtk_layer_init_for_window(out->win);
    gtk_layer_set_layer(out->win, GTK_LAYER_SHELL_LAYER_BACKGROUND);
    gtk_layer_set_namespace(out->win, "obwl-wallpaper");
    gtk_layer_set_monitor(out->win, monitor);
    gtk_layer_set_exclusive_zone(out->win, -1);
    gtk_layer_set_keyboard_mode(out->win,
        primary ? GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(out->win, GTK_LAYER_SHELL_EDGE_TOP,    true);
    gtk_layer_set_anchor(out->win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_anchor(out->win, GTK_LAYER_SHELL_EDGE_LEFT,   true);
    gtk_layer_set_anchor(out->win, GTK_LAYER_SHELL_EDGE_RIGHT,  true);

    out->picture = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(out->picture), true);
    gtk_widget_add_css_class(out->picture, "wallpaper");
    out->overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(out->overlay), out->picture);
    gtk_window_set_child(out->win, out->overlay);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css,
        "window.background { background-color: #1a1a1a; }"
        ".wallpaper { min-width: 0; min-height: 0; }"
    );
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(out->win)),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    g_signal_connect(out->win, "realize", G_CALLBACK(on_wallpaper_realize), out);

    gtk_window_present(out->win);
    update_wallpaper_on_output(out);

    log_info("wallpaper output created for monitor %s",
        gdk_monitor_get_model(monitor) ?: "unknown");

    return out;
}

static void output_destroy(WallpaperOutput *out) {
    gtk_window_destroy(out->win);
    g_free(out);
}

static void on_wallpaper_realize(GtkWidget *widget, gpointer data) {
    WallpaperOutput *out = data;
    if (out && out->interactive) return;  // desktop icons need pointer input
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(widget));
    if (!surf) return;
    // empty input region so right clicks reach the labwc root menu
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surf, empty);
    cairo_region_destroy(empty);
}

// monitor hotplug
// GTK4 4.12+ dropped monitor-added/removed so watch items-changed on the
// GListModel from gdk_display_get_monitors() instead

static void on_monitors_changed(GListModel *monitors,
    guint pos, guint removed, guint added, gpointer data)
{
    (void)data;

    if (removed > 0) {
        GList *l = g_outputs;
        while (l) {
            WallpaperOutput *out = l->data;
            GList *next = l->next;
            bool still_here = false;
            guint n = g_list_model_get_n_items(monitors);
            for (guint i = 0; i < n; i++) {
                GdkMonitor *m = GDK_MONITOR(g_list_model_get_item(monitors, i));
                if (m == out->monitor) still_here = true;
                g_object_unref(m);
            }
            if (!still_here) {
                output_destroy(out);
                g_outputs = g_list_delete_link(g_outputs, l);
            }
            l = next;
        }
    }

    for (guint i = pos; i < pos + added; i++) {
        GdkMonitor *mon = GDK_MONITOR(g_list_model_get_item(monitors, i));
        WallpaperOutput *out = output_new(mon, false);
        g_outputs = g_list_append(g_outputs, out);
        g_object_unref(mon);
    }
}

// DBus interface
// org.obwl.Wallpaper
// set(path: s, mode: s) -> ()
// getImage() -> (path: s, mode: s)

static const char WALLPAPER_IFACE[] = "org.obwl.Wallpaper";
static const char WALLPAPER_PATH[]  = "/org/obwl/Wallpaper";

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "SetTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetCursorTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-cursor-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "Set") == 0) {
        const char *new_path, *new_mode;
        g_variant_get(params, "(&s&s)", &new_path, &new_mode);
        snprintf(g_image_path, sizeof(g_image_path), "%s", new_path);
        snprintf(g_mode, sizeof(g_mode), "%s", new_mode);
        update_all();
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "GetImage") == 0) {
        g_dbus_method_invocation_return_value(inv,
            g_variant_new("(ss)", g_image_path, g_mode));

    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "Unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable wallpaper_vtable = {
    .method_call = handle_method,
};

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Wallpaper'>"
    "    <method name='Set'>"
    "      <arg type='s' name='path' direction='in'/>"
    "      <arg type='s' name='mode' direction='in'/>"
    "    </method>"
    "    <method name='GetImage'>"
    "      <arg type='s' name='path' direction='out'/>"
    "      <arg type='s' name='mode' direction='out'/>"
    "    </method>"
    "    <method name='Reload'/>"
    "    <method name='SetTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";


static void app_activate(GtkApplication *app, gpointer data) {
    obwl_follow_color_scheme();
    (void)data;

    if (g_bus)
        return;

    const char *cfg_path = config_path("wallpaper.toml");
    toml_table_t *cfg = config_load(cfg_path);
    if (cfg) {
        snprintf(g_image_path, sizeof(g_image_path), "%s",
            config_str(cfg, "image", ""));
        snprintf(g_mode, sizeof(g_mode), "%s",
            config_str(cfg, "mode", "fill"));
        config_free(cfg);
    }

    GdkDisplay *display = gdk_display_get_default();
    GListModel *monitors = gdk_display_get_monitors(display);

    guint n = g_list_model_get_n_items(monitors);
    for (guint i = 0; i < n; i++) {
        GdkMonitor *mon = GDK_MONITOR(g_list_model_get_item(monitors, i));
        WallpaperOutput *out = output_new(mon, i == 0);
        g_outputs = g_list_append(g_outputs, out);
        g_object_unref(mon);
    }
    if (g_outputs) {
        WallpaperOutput *first = g_outputs->data;
        obwl_desktop_start(app, first->win, first->overlay);
    }

    g_signal_connect(monitors, "items-changed", G_CALLBACK(on_monitors_changed), NULL);

    g_bus = g_application_get_dbus_connection(G_APPLICATION(app));
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(g_bus, WALLPAPER_PATH,
        node->interfaces[0], &wallpaper_vtable, NULL, NULL, &err);
    if (err) {
        log_error("failed to register DBus object: %s", err->message);
        g_error_free(err);
    }
    g_dbus_node_info_unref(node);
    log_info("DBus interface registered");

    g_application_hold(G_APPLICATION(app));

    log_info("wallpaper daemon started");
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("wallpaper", LOG_INFO);

    GtkApplication *app = gtk_application_new("org.obwl.Wallpaper",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);

    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    if (argc >= 3 && strcmp(argv[1], "--set") == 0) {
        GError *err = NULL;
        GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
        if (!bus) {
            fprintf(stderr, "obwl-wallpaper: can't connect to session bus: %s\n",
                err ? err->message : "unknown");
            return 1;
        }
        const char *mode = argc >= 4 ? argv[3] : "fill";
        g_dbus_connection_call_sync(bus,
            "org.obwl.Wallpaper", WALLPAPER_PATH, WALLPAPER_IFACE, "Set",
            g_variant_new("(ss)", argv[2], mode),
            NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
        if (err) {
            fprintf(stderr, "obwl-wallpaper: %s\n", err->message);
            return 1;
        }
        return 0;
    }

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
