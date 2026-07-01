#include "../module.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* system tray: StatusNotifierItem spec (KDE/freedesktop).
 * apps like Discord, Telegram, Blueman, steam use this protocol.
 *
 * what was missing before (from spec research):
 * - click handlers: Activate() left-click, ContextMenu() right-click
 * - NewIcon/NewStatus signals so icons update when apps change state
 * - IconPixmap fallback for apps that provide raw ARGB data not icon names
 * - proper bus ref counted per item so we don't leak the shared connection */

#define SNI_IFACE    "org.kde.StatusNotifierItem"
#define SNI_PATH     "/StatusNotifierItem"
#define DBUS_PROP    "org.freedesktop.DBus.Properties"
#define WATCHER_BUS  "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define WATCHER_IFACE "org.kde.StatusNotifierWatcher"

typedef struct {
    char           *service;
    GtkWidget      *button;
    GtkWidget      *icon_img;
    GDBusConnection *bus;  // shared session bus (not owned)
    guint           prop_sub;  // propertiesChanged subscription
} TrayItem;

typedef struct {
    GtkWidget      *box;
    GList          *items;
    GtkOrientation  orient;
    GDBusConnection *bus;
    guint           reg_sub;
    guint           unreg_sub;
} TrayData;

static void tray_item_free(TrayItem *item) {
    if (item->bus && item->prop_sub)
        g_dbus_connection_signal_unsubscribe(item->bus, item->prop_sub);
    g_free(item->service);
    g_free(item);
}

// try to load an icon: name first, then pixmap data fallback
static void pixbuf_destroy_notify(guchar *pixels, gpointer data) {
    (void)data;
    g_free(pixels);
}

static GdkPixbuf *pixmap_to_pixbuf(GVariant *pixmaps) {
    // pixmap format: a(iiay) = array of (width, height, argb-bytes)
    if (!pixmaps || !g_variant_is_of_type(pixmaps, G_VARIANT_TYPE("a(iiay)")))
        return NULL;

    GVariantIter iter;
    g_variant_iter_init(&iter, pixmaps);
    int w, h;
    GVariant *bytes_v;
    GdkPixbuf *best = NULL;
    int best_size = 0;

    while (g_variant_iter_next(&iter, "(ii@ay)", &w, &h, &bytes_v)) {
        if (w * h <= 0) { g_variant_unref(bytes_v); continue; }

        // pick the image closest to 22px for a panel tray icon
        int size = MIN(w, h);
        if (!best || abs(size - 22) < abs(best_size - 22)) {
            if (best) g_object_unref(best);
            best_size = size;

            gsize data_len;
            const guint8 *data = g_variant_get_fixed_array(bytes_v, &data_len, 1);

            // bluez sends ARGB network byte order - convert to RGBA
            guchar *rgba = g_malloc(w * h * 4);
            for (int i = 0; i < w * h; i++) {
                guint32 argb = 0;
                if (i * 4 + 3 < (int)data_len) {
                    argb = ((guint32)data[i*4]   << 24) |
                           ((guint32)data[i*4+1] << 16) |
                           ((guint32)data[i*4+2] <<  8) |
                            (guint32)data[i*4+3];
                }
                rgba[i*4+0] = (argb >> 16) & 0xff;  // r
                rgba[i*4+1] = (argb >>  8) & 0xff;  // g
                rgba[i*4+2] =  argb        & 0xff;  // b
                rgba[i*4+3] = (argb >> 24) & 0xff;  // a
            }

            best = gdk_pixbuf_new_from_data(rgba, GDK_COLORSPACE_RGB,
                true, 8, w, h, w * 4,
                pixbuf_destroy_notify, NULL);
        }
        g_variant_unref(bytes_v);
    }
    return best;
}

static void refresh_icon(TrayItem *item) {
    // try icon name first (cheap)
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_sync(item->bus,
        item->service, SNI_PATH, DBUS_PROP, "Get",
        g_variant_new("(ss)", SNI_IFACE, "IconName"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, NULL, &err);

    if (!err && r) {
        GVariant *inner = NULL;
        g_variant_get(r, "(v)", &inner);
        if (inner && g_variant_is_of_type(inner, G_VARIANT_TYPE_STRING)) {
            const char *name = g_variant_get_string(inner, NULL);
            if (name && *name) {
                gtk_image_set_from_icon_name(GTK_IMAGE(item->icon_img), name);
                gtk_image_set_pixel_size(GTK_IMAGE(item->icon_img), 16);
                if (inner) g_variant_unref(inner);
                g_variant_unref(r);
                return;
            }
        }
        if (inner) g_variant_unref(inner);
        g_variant_unref(r);
    }
    if (err) { g_error_free(err); err = NULL; }

    // fallback: IconPixmap — ARGB data provided by app
    r = g_dbus_connection_call_sync(item->bus,
        item->service, SNI_PATH, DBUS_PROP, "Get",
        g_variant_new("(ss)", SNI_IFACE, "IconPixmap"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, NULL, &err);

    if (!err && r) {
        GVariant *inner = NULL;
        g_variant_get(r, "(v)", &inner);
        if (inner) {
            GdkPixbuf *pb = pixmap_to_pixbuf(inner);
            if (pb) {
                GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pb, 16, 16,
                    GDK_INTERP_BILINEAR);
                gtk_image_set_from_pixbuf(GTK_IMAGE(item->icon_img), scaled);
                g_object_unref(scaled);
                g_object_unref(pb);
            }
            g_variant_unref(inner);
        }
        g_variant_unref(r);
    }
    if (err) g_error_free(err);
}

static void on_props_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    TrayItem *item = data;

    const char *changed_iface;
    GVariant *props;
    g_variant_get(params, "(&s@a{sv}as)", &changed_iface, &props, NULL);

    if (strcmp(changed_iface, SNI_IFACE) == 0) {
        // re-read icon if IconName or IconPixmap changed
        if (g_variant_lookup_value(props, "IconName", NULL) ||
            g_variant_lookup_value(props, "IconPixmap", NULL))
            refresh_icon(item);
    }
    if (props) g_variant_unref(props);
}

static void on_left_click(GtkGestureClick *gesture, int n, double x, double y, gpointer data) {
    (void)n;
    TrayItem *item = data;
    // screen coordinates for the Activate call
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    double sx = 0, sy = 0;
    if (widget) {
        GtkRoot *root = gtk_widget_get_root(widget);
        if (root) {
            double wx, wy;
            gtk_widget_translate_coordinates(widget, GTK_WIDGET(root), x, y, &wx, &wy);
            sx = wx; sy = wy;
        }
    }
    g_dbus_connection_call(item->bus,
        item->service, SNI_PATH, SNI_IFACE, "Activate",
        g_variant_new("(ii)", (int)sx, (int)sy),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

static void on_right_click(GtkGestureClick *gesture, int n, double x, double y, gpointer data) {
    (void)n;
    TrayItem *item = data;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    double sx = 0, sy = 0;
    if (widget) {
        GtkRoot *root = gtk_widget_get_root(widget);
        if (root) {
            double wx, wy;
            gtk_widget_translate_coordinates(widget, GTK_WIDGET(root), x, y, &wx, &wy);
            sx = wx; sy = wy;
        }
    }
    g_dbus_connection_call(item->bus,
        item->service, SNI_PATH, SNI_IFACE, "ContextMenu",
        g_variant_new("(ii)", (int)sx, (int)sy),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

static void on_new_item(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)path; (void)iface; (void)signal;
    TrayData *d = user_data;

    const char *service_name;
    g_variant_get(params, "(&s)", &service_name);

    for (GList *l = d->items; l; l = l->next) {
        if (strcmp(((TrayItem *)l->data)->service, service_name) == 0) return;
    }

    TrayItem *item = g_new0(TrayItem, 1);
    item->service = g_strdup(service_name);
    item->bus     = d->bus;  // shared, not ref-counted here

    // button with no default GTK styling
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-tray-item");
    gtk_widget_add_css_class(btn, "flat");

    item->icon_img = gtk_image_new_from_icon_name("system-run-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(item->icon_img), 16);
    gtk_button_set_child(GTK_BUTTON(btn), item->icon_img);
    item->button = btn;

    // left-click: Activate, right-click: ContextMenu
    GtkGesture *lc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lc), GDK_BUTTON_PRIMARY);
    g_signal_connect(lc, "pressed", G_CALLBACK(on_left_click), item);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(lc));

    GtkGesture *rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(rc, "pressed", G_CALLBACK(on_right_click), item);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(rc));

    // subscribe to PropertiesChanged on this item for icon/status updates
    item->prop_sub = g_dbus_connection_signal_subscribe(d->bus,
        service_name, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        SNI_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_props_changed, item, NULL);

    gtk_box_append(GTK_BOX(d->box), btn);
    d->items = g_list_append(d->items, item);

    // load initial icon — name or pixmap fallback
    refresh_icon(item);

    // sender is the DBus name of the registering app (not always same as service)
    log_debug("tray item added: %s (from %s)", service_name, sender ?: "?");
}

static void on_item_removed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    TrayData *d = user_data;

    const char *service_name;
    g_variant_get(params, "(&s)", &service_name);

    for (GList *l = d->items; l; l = l->next) {
        TrayItem *item = l->data;
        if (strcmp(item->service, service_name) == 0) {
            gtk_box_remove(GTK_BOX(d->box), item->button);
            d->items = g_list_delete_link(d->items, l);
            tray_item_free(item);
            log_debug("tray item removed: %s", service_name);
            return;
        }
    }
}

static void tray_data_free(gpointer p) {
    TrayData *d = p;
    if (d->bus) {
        if (d->reg_sub)   g_dbus_connection_signal_unsubscribe(d->bus, d->reg_sub);
        if (d->unreg_sub) g_dbus_connection_signal_unsubscribe(d->bus, d->unreg_sub);
        // unref shared bus connection
        g_object_unref(d->bus);
    }
    for (GList *l = d->items; l; l = l->next) tray_item_free(l->data);
    g_list_free(d->items);
    g_free(d);
}

static GtkWidget *tray_build(GtkOrientation orient, toml_table_t *opts) {
    (void)opts;

    TrayData *d = g_new0(TrayData, 1);
    d->orient = orient;
    d->box = gtk_box_new(orient, 2);
    gtk_widget_add_css_class(d->box, "panel-tray");

    GError *err = NULL;
    d->bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (err || !d->bus) {
        log_warn("tray: no session bus: %s", err ? err->message : "unknown");
        if (err) g_error_free(err);
        g_object_set_data_full(G_OBJECT(d->box), "tray-data", d, tray_data_free);
        return d->box;
    }

    // register as a StatusNotifierHost
    g_dbus_connection_call(d->bus,
        WATCHER_BUS, WATCHER_PATH, WATCHER_IFACE, "RegisterStatusNotifierHost",
        g_variant_new("(s)", ":obwl-panel"),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);

    d->reg_sub = g_dbus_connection_signal_subscribe(d->bus,
        WATCHER_BUS, WATCHER_IFACE, "StatusNotifierItemRegistered",
        WATCHER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_new_item, d, NULL);

    d->unreg_sub = g_dbus_connection_signal_subscribe(d->bus,
        WATCHER_BUS, WATCHER_IFACE, "StatusNotifierItemUnregistered",
        WATCHER_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_item_removed, d, NULL);

    g_object_set_data_full(G_OBJECT(d->box), "tray-data", d, tray_data_free);
    return d->box;
}

const ObwlModule module_tray = {
    .name  = "tray",
    .build = tray_build,
};
