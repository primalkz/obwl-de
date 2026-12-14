#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>

#include "../common/log.h"
#include "../common/config.h"
#include "../common/layer.h"

#define DEFAULT_TIMEOUT_MS 4000
#define MAX_TOASTS         5      // max visible at once

typedef struct {
    guint32    id;
    GtkWindow *win;
    guint      timer_id;  // auto-close timer
} Toast;

static GList  *g_toasts     = NULL;
static guint32 g_next_id    = 1;
static GDBusConnection *g_bus = NULL;
static bool    g_dnd         = false;  // do not disturb: suppress popups
static const int TOAST_WIDTH = 360;
static const int TOAST_GAP   = 8;
static const int TOAST_MARGIN = 12;

static const char NOTIFY_CSS[] =
    "window.toast, window.toast.background, window.toast.csd { background: none; border: none; box-shadow: none; }"
    ".toast-card {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  color: @theme_fg_color;"
    "  border: 1px solid alpha(@theme_fg_color, 0.10);"
    "  border-radius: 12px;"
    "  box-shadow: 0 8px 16px -4px rgba(0, 0, 0, 0.40), 0 2px 4px rgba(0, 0, 0, 0.20);"
    "}"
    ".toast-title {"
    "  font-weight: 500;"
    "  font-size: 1rem;"
    "}"
    ".toast-body {"
    "  font-size: 1rem;"
    "  color: alpha(@theme_fg_color, 0.70);"
    "}"
    ".toast-image { border-radius: 8px; }"
    ".toast-body link { color: inherit; text-decoration: underline; }"
    ".toast-close {"
    "  all: unset;"
    "  min-width: 20px;"
    "  min-height: 20px;"
    "  border-radius: 4px;"
    "  color: alpha(@theme_fg_color, 0.55);"
    "}"
    ".toast-close image { -gtk-icon-size: 16px; }"
    ".toast-close:hover {"
    "  color: @theme_fg_color;"
    "  background-color: alpha(@theme_fg_color, 0.10);"
    "}";

// restack so toasts don't overlap
static void restack_toasts(void) {
    int offset = TOAST_MARGIN - POPUP_PAD;
    for (GList *l = g_toasts; l; l = l->next) {
        Toast *t = l->data;
        int h = 0;
        gtk_widget_measure(GTK_WIDGET(t->win), GTK_ORIENTATION_VERTICAL, TOAST_WIDTH + 2 * POPUP_PAD, NULL, &h, NULL, NULL);
        gtk_layer_set_margin(t->win, GTK_LAYER_SHELL_EDGE_TOP, offset);
        offset += h - 2 * POPUP_PAD + TOAST_GAP;
    }
}

static void dismiss_toast(Toast *t) {
    if (t->timer_id) {
        g_source_remove(t->timer_id);
        t->timer_id = 0;
    }

    if (g_bus) {
        g_dbus_connection_emit_signal(g_bus, NULL,
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "NotificationClosed",
            g_variant_new("(uu)", t->id, 2u),  // 2 = dismissed by user
            NULL);
    }

    gtk_window_destroy(t->win);
    g_toasts = g_list_remove(g_toasts, t);
    g_free(t);

    restack_toasts();
}

static gboolean on_toast_timeout(gpointer data) {
    Toast *t = data;
    t->timer_id = 0;

    if (g_bus) {
        g_dbus_connection_emit_signal(g_bus, NULL,
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "NotificationClosed",
            g_variant_new("(uu)", t->id, 1u),
            NULL);
    }

    gtk_window_destroy(t->win);
    g_toasts = g_list_remove(g_toasts, t);
    g_free(t);

    restack_toasts();
    return G_SOURCE_REMOVE;
}

static GtkWidget *notify_image(GVariant *hints, const char *app_icon) {
    GVariant *data = g_variant_lookup_value(hints, "image-data", G_VARIANT_TYPE("(iiibiiay)"));
    if (!data) data = g_variant_lookup_value(hints, "image_data", G_VARIANT_TYPE("(iiibiiay)"));
    if (data) {
        int w, h, stride, bits, ch;
        gboolean alpha;
        GVariant *px;
        g_variant_get(data, "(iiibii@ay)", &w, &h, &stride, &alpha, &bits, &ch, &px);
        GBytes *bytes = g_variant_get_data_as_bytes(px);
        GdkTexture *tex = NULL;
        if (w > 0 && h > 0 && bits == 8 && ch == (alpha ? 4 : 3) && stride >= w * ch
            && g_bytes_get_size(bytes) >= (gsize)stride * (h - 1) + (gsize)w * ch)
            tex = gdk_memory_texture_new(w, h, alpha ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes, stride);
        g_bytes_unref(bytes);
        g_variant_unref(px);
        g_variant_unref(data);
        if (tex) {
            GtkWidget *img = gtk_image_new_from_paintable(GDK_PAINTABLE(tex));
            g_object_unref(tex);
            return img;
        }
    }
    const char *path = NULL;
    if (!g_variant_lookup(hints, "image-path", "&s", &path))
        g_variant_lookup(hints, "image_path", "&s", &path);
    const char *name = path && *path ? path : app_icon;
    if (!name || !*name) return NULL;
    char *file = g_str_has_prefix(name, "file://") ? g_filename_from_uri(name, NULL, NULL) : NULL;
    GtkWidget *img = file || g_path_is_absolute(name) ? gtk_image_new_from_file(file ? file : name)
                                                     : gtk_image_new_from_icon_name(name);
    g_free(file);
    return img;
}

static guint32 show_notification(const char *app_name, const char *summary,
    const char *body, const char *icon, GVariant *hints, int timeout_ms)
{
    (void)app_name;

    if (g_dnd) {
        log_debug("DND active, suppressing: %s", summary ?: "");
        return g_next_id++;
    }

    while (g_list_length(g_toasts) >= MAX_TOASTS) {
        dismiss_toast(g_list_first(g_toasts)->data);
    }

    Toast *t = g_new0(Toast, 1);
    t->id = g_next_id++;

    t->win = GTK_WINDOW(gtk_window_new());
    gtk_window_set_decorated(t->win, false);
    gtk_widget_add_css_class(GTK_WIDGET(t->win), "toast");

    gtk_layer_init_for_window(t->win);
    gtk_layer_set_layer(t->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(t->win, "obwl-notify");
    gtk_layer_set_exclusive_zone(t->win, 0);
    gtk_layer_set_keyboard_mode(t->win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(t->win, GTK_LAYER_SHELL_EDGE_TOP,   true);
    gtk_layer_set_anchor(t->win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
    gtk_layer_set_margin(t->win, GTK_LAYER_SHELL_EDGE_RIGHT, TOAST_MARGIN - POPUP_PAD);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_size_request(row, TOAST_WIDTH - 32, -1);
    gtk_widget_set_margin_start(row,  16);
    gtk_widget_set_margin_end(row,    12);
    gtk_widget_set_margin_top(row,    10);
    gtk_widget_set_margin_bottom(row, 10);

    GtkWidget *img = notify_image(hints, icon);
    if (img) {
        gtk_image_set_pixel_size(GTK_IMAGE(img), 32);
        gtk_widget_set_valign(img, GTK_ALIGN_START);
        gtk_widget_set_overflow(img, GTK_OVERFLOW_HIDDEN);
        gtk_widget_add_css_class(img, "toast-image");
        gtk_box_append(GTK_BOX(row), img);
    }

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(outer, true);
    gtk_box_append(GTK_BOX(row), outer);

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    GtkWidget *title = gtk_label_new(summary ?: "");
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(title, true);
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_add_css_class(title, "toast-title");
    gtk_box_append(GTK_BOX(header), title);

    GtkWidget *close_btn = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(close_btn, "toast-close");
    gtk_widget_set_valign(close_btn, GTK_ALIGN_START);
    g_object_set_data(G_OBJECT(close_btn), "toast", t);
    g_signal_connect_swapped(close_btn, "clicked",
        G_CALLBACK(dismiss_toast), t);
    gtk_box_append(GTK_BOX(header), close_btn);

    gtk_box_append(GTK_BOX(outer), header);

    if (body && *body) {
        GtkWidget *body_label = gtk_label_new(NULL);
        if (pango_parse_markup(body, -1, 0, NULL, NULL, NULL, NULL))
            gtk_label_set_markup(GTK_LABEL(body_label), body);
        else
            gtk_label_set_text(GTK_LABEL(body_label), body);
        gtk_label_set_xalign(GTK_LABEL(body_label), 0);
        gtk_label_set_wrap(GTK_LABEL(body_label), true);
        gtk_label_set_wrap_mode(GTK_LABEL(body_label), PANGO_WRAP_WORD_CHAR);
        // wrap to the card width instead of widening it
        gtk_label_set_max_width_chars(GTK_LABEL(body_label), 1);
        gtk_widget_set_halign(body_label, GTK_ALIGN_START);
        gtk_widget_add_css_class(body_label, "toast-body");
        gtk_box_append(GTK_BOX(outer), body_label);
    }

    layer_popup_card(t->win, row, "toast-card");

    static bool styled = false;
    if (!styled) {
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css, NOTIFY_CSS);
        gtk_style_context_add_provider_for_display(
            gtk_widget_get_display(GTK_WIDGET(t->win)),
            GTK_STYLE_PROVIDER(css),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
        );
        g_object_unref(css);
        styled = true;
    }

    g_toasts = g_list_append(g_toasts, t);
    restack_toasts();

    gtk_window_present(t->win);

    int ms = timeout_ms > 0 ? timeout_ms : DEFAULT_TIMEOUT_MS;
    if (ms != -1) {  // -1 = sticky
        t->timer_id = g_timeout_add(ms, on_toast_timeout, t);
    }

    log_debug("notification %u: %s", t->id, summary ?: "");
    return t->id;
}


static void handle_notify_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "Notify") == 0) {
        const char *app_name, *summary, *body, *icon;
        guint32 replaces_id;
        gint32 timeout;

        GVariant *hints;
        g_variant_get(params, "(&su&s&s&s@as@a{sv}i)",
            &app_name, &replaces_id, &icon, &summary, &body,
            NULL, &hints, &timeout);

        if (replaces_id > 0) {
            for (GList *l = g_toasts; l; l = l->next) {
                Toast *t = l->data;
                if (t->id == replaces_id) {
                    dismiss_toast(t);
                    break;
                }
            }
        }

        guint32 id = show_notification(app_name, summary, body, icon, hints, timeout);
        g_variant_unref(hints);
        g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", id));

    } else if (strcmp(method, "CloseNotification") == 0) {
        guint32 id;
        g_variant_get(params, "(u)", &id);
        for (GList *l = g_toasts; l; l = l->next) {
            Toast *t = l->data;
            if (t->id == id) {
                dismiss_toast(t);
                break;
            }
        }
        g_dbus_method_invocation_return_value(inv, NULL);

    } else if (strcmp(method, "GetCapabilities") == 0) {
        GVariantBuilder builder;
        g_variant_builder_init(&builder, G_VARIANT_TYPE("as"));
        g_variant_builder_add(&builder, "s", "body");
        g_variant_builder_add(&builder, "s", "body-markup");
        g_variant_builder_add(&builder, "s", "icon-static");
        g_variant_builder_add(&builder, "s", "actions");
        g_variant_builder_add(&builder, "s", "persistence");
        g_dbus_method_invocation_return_value(inv,
            g_variant_new("(as)", &builder));

    } else if (strcmp(method, "GetServerInformation") == 0) {
        g_dbus_method_invocation_return_value(inv,
            g_variant_new("(ssss)", "obwl-notify", "obwl", OBWL_VERSION, "1.2"));

    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "Unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable notify_vtable = { .method_call = handle_notify_method };

static void emit_dnd_changed(GDBusConnection *conn) {
    if (!conn) return;
    g_dbus_connection_emit_signal(conn,
        NULL, "/org/obwl/Notify", "org.obwl.Notify",
        "DoNotDisturbChanged", g_variant_new("(b)", g_dnd), NULL);
}

static void handle_obwl_notify_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "SetDoNotDisturb") == 0) {
        gboolean val;
        g_variant_get(params, "(b)", &val);
        g_dnd = (bool)val;
        emit_dnd_changed(conn);
        log_info("do not disturb: %s", g_dnd ? "on" : "off");
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "GetDoNotDisturb") == 0) {
        g_dbus_method_invocation_return_value(inv, g_variant_new("(b)", g_dnd));
    } else if (strcmp(method, "SetFont") == 0) {
        const char *nm = NULL;
        g_variant_get(params, "(&s)", &nm);
        if (nm) g_object_set(gtk_settings_get_default(), "gtk-font-name", nm, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetTheme") == 0) {
        const char *nm = NULL;
        g_variant_get(params, "(&s)", &nm);
        if (nm) g_object_set(gtk_settings_get_default(), "gtk-theme-name", nm, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *nm = NULL;
        g_variant_get(params, "(&s)", &nm);
        if (nm) g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", nm, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable obwl_notify_vtable = {
    .method_call = handle_obwl_notify_method
};

static void on_name_acquired(GDBusConnection *conn, const char *name, gpointer data) {
    (void)name; (void)data;
    g_bus = conn;

    static const char iface_xml[] =
        "<node>"
        "  <interface name='org.freedesktop.Notifications'>"
        "    <method name='Notify'>"
        "      <arg type='s'  name='app_name'    direction='in'/>"
        "      <arg type='u'  name='replaces_id' direction='in'/>"
        "      <arg type='s'  name='app_icon'    direction='in'/>"
        "      <arg type='s'  name='summary'     direction='in'/>"
        "      <arg type='s'  name='body'        direction='in'/>"
        "      <arg type='as' name='actions'     direction='in'/>"
        "      <arg type='a{sv}' name='hints'    direction='in'/>"
        "      <arg type='i'  name='expire_timeout' direction='in'/>"
        "      <arg type='u'  name='id'          direction='out'/>"
        "    </method>"
        "    <method name='CloseNotification'>"
        "      <arg type='u'  name='id'          direction='in'/>"
        "    </method>"
        "    <method name='GetCapabilities'>"
        "      <arg type='as' name='capabilities' direction='out'/>"
        "    </method>"
        "    <method name='GetServerInformation'>"
        "      <arg type='s'  name='name'        direction='out'/>"
        "      <arg type='s'  name='vendor'      direction='out'/>"
        "      <arg type='s'  name='version'     direction='out'/>"
        "      <arg type='s'  name='spec_version' direction='out'/>"
        "    </method>"
        "    <signal name='NotificationClosed'>"
        "      <arg type='u'  name='id'/>"
        "      <arg type='u'  name='reason'/>"
        "    </signal>"
        "    <signal name='ActionInvoked'>"
        "      <arg type='u'  name='id'/>"
        "      <arg type='s'  name='action_key'/>"
        "    </signal>"
        "  </interface>"
        "</node>";

    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, "/org/freedesktop/Notifications",
        node->interfaces[0], &notify_vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("register: %s", err->message); g_error_free(err); err = NULL; }

    static const char obwl_iface_xml[] =
        "<node>"
        "  <interface name='org.obwl.Notify'>"
        "    <method name='SetDoNotDisturb'><arg type='b' direction='in'/></method>"
        "    <method name='GetDoNotDisturb'><arg type='b' direction='out'/></method>"
        "    <method name='SetTheme'><arg type='s' direction='in'/></method>"
        "    <method name='SetIconTheme'><arg type='s' direction='in'/></method>"
        "    <method name='SetFont'><arg type='s' direction='in'/></method>"
        "    <signal name='DoNotDisturbChanged'><arg type='b' name='enabled'/></signal>"
        "  </interface>"
        "</node>";
    GDBusNodeInfo *obwl_node = g_dbus_node_info_new_for_xml(obwl_iface_xml, NULL);
    g_dbus_connection_register_object(conn, "/org/obwl/Notify",
        obwl_node->interfaces[0], &obwl_notify_vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(obwl_node);
    if (err) { log_error("obwl register: %s", err->message); g_error_free(err); }

    log_info("notification daemon ready");
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    static bool activated = false;
    if (activated)
        return;
    activated = true;

    g_bus_own_name(G_BUS_TYPE_SESSION,
        "org.freedesktop.Notifications",
        G_BUS_NAME_OWNER_FLAGS_REPLACE,  // replace dbus-daemon's fallback
        NULL, on_name_acquired, NULL,
        NULL, NULL);

    g_application_hold(G_APPLICATION(app));
}

#ifdef OBWL_SHELL
// hosted by obwl-shell
void obwl_notify_start(GtkApplication *app) { app_activate(app, NULL); }
#else
static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("notify", LOG_INFO);

    GtkApplication *app = gtk_application_new("org.obwl.Notify",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);

    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
#endif
