#include "../module.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* system tray: StatusNotifierItem as used by Discord, Telegram and Blueman.
 * subscribes to PropertiesChanged, NewIcon and NewStatus per item. reload
 * enumerates RegisteredStatusNotifierItems so a restart isn't empty */

#define SNI_IFACE    "org.kde.StatusNotifierItem"
#define DBUS_PROP    "org.freedesktop.DBus.Properties"
#define WATCHER_BUS  "org.kde.StatusNotifierWatcher"
#define WATCHER_PATH "/StatusNotifierWatcher"
#define WATCHER_IFACE "org.kde.StatusNotifierWatcher"

typedef struct {
    char            *service;  // DBus bus name
    char            *sni_path;  // object path, default /StatusNotifierItem
    GtkWidget       *button;
    GtkWidget       *icon_img;
    GDBusConnection *bus;
    guint            prop_sub;
    guint            new_icon_sub;
    guint            new_status_sub;
    GCancellable    *cancel;  // cancelled before free to stop in-flight icon fetches
} TrayItem;

typedef struct {
    GtkWidget       *box;
    GList           *items;
    GtkOrientation   orient;
    GDBusConnection *bus;
    guint            reg_sub;
    guint            unreg_sub;
} TrayData;

// split "bus_name" or "bus_name/obj/path" into separate bus + path strings
static void parse_sni_id(const char *id, char **out_bus, char **out_path) {
    const char *slash = strchr(id, '/');
    if (slash) {
        *out_bus  = g_strndup(id, slash - id);
        *out_path = g_strdup(slash);
    } else {
        *out_bus  = g_strdup(id);
        *out_path = g_strdup("/StatusNotifierItem");
    }
}

static gboolean tray_item_do_free(gpointer p) {
    TrayItem *item = p;
    g_free(item->service);
    g_free(item->sni_path);
    g_free(item);
    return G_SOURCE_REMOVE;
}

static void tray_item_free(TrayItem *item) {
    // cancel signals first so no new callbacks are dispatched
    if (item->cancel) {
        g_cancellable_cancel(item->cancel);
        g_object_unref(item->cancel);
        item->cancel = NULL;  // callbacks check this; NULL = we are torn down
    }
    if (item->bus) {
        if (item->prop_sub)       g_dbus_connection_signal_unsubscribe(item->bus, item->prop_sub);
        if (item->new_icon_sub)   g_dbus_connection_signal_unsubscribe(item->bus, item->new_icon_sub);
        if (item->new_status_sub) g_dbus_connection_signal_unsubscribe(item->bus, item->new_status_sub);
    }
    /* free at LOW so in-flight callbacks at DEFAULT run first and see the
     * cancelled state */
    g_idle_add_full(G_PRIORITY_LOW, tray_item_do_free, item, NULL);
}

// convert ARGB network-byte-order pixmap data to a GdkPixbuf
static void pixbuf_destroy_notify(guchar *pixels, gpointer data) {
    (void)data;
    g_free(pixels);
}

static GdkPixbuf *pixmap_to_pixbuf(GVariant *pixmaps) {
    if (!pixmaps || !g_variant_is_of_type(pixmaps, G_VARIANT_TYPE("a(iiay)")))
        return NULL;

    GVariantIter iter;
    g_variant_iter_init(&iter, pixmaps);
    int w, h;
    GVariant *bytes_v;
    GdkPixbuf *best = NULL;
    int best_size = 0;

    while (g_variant_iter_next(&iter, "(ii@ay)", &w, &h, &bytes_v)) {
        // g_malloc aborts on a zero-area or absurd size
        if (w <= 0 || h <= 0 || w > 512 || h > 512) {
            g_variant_unref(bytes_v);
            continue;
        }

        int size = MIN(w, h);
        if (!best || abs(size - 22) < abs(best_size - 22)) {
            if (best) g_object_unref(best);
            best_size = size;

            gsize data_len;
            const guint8 *data = g_variant_get_fixed_array(bytes_v, &data_len, 1);

            if (data_len < (gsize)(w * h * 4)) {
                g_variant_unref(bytes_v);
                best = NULL;
                best_size = 0;
                continue;
            }

            // SNI sends ARGB big-endian; convert to GdkPixbuf's RGBA
            guchar *rgba = g_malloc((gsize)w * h * 4);
            for (int i = 0; i < w * h; i++) {
                guint32 argb = 0;
                if (i * 4 + 3 < (int)data_len) {
                    argb = ((guint32)data[i*4]   << 24) |
                           ((guint32)data[i*4+1] << 16) |
                           ((guint32)data[i*4+2] <<  8) |
                            (guint32)data[i*4+3];
                }
                rgba[i*4+0] = (argb >> 16) & 0xff;
                rgba[i*4+1] = (argb >>  8) & 0xff;
                rgba[i*4+2] =  argb        & 0xff;
                rgba[i*4+3] = (argb >> 24) & 0xff;
            }

            best = gdk_pixbuf_new_from_data(rgba, GDK_COLORSPACE_RGB,
                true, 8, w, h, w * 4,
                pixbuf_destroy_notify, NULL);
        }
        g_variant_unref(bytes_v);
    }
    return best;
}

static void on_icon_pixmap_ready(GObject *src, GAsyncResult *res, gpointer data) {
    TrayItem *item = data;
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err) { g_error_free(err); return; }
    if (!r) return;
    if (!item->cancel || g_cancellable_is_cancelled(item->cancel)) {
        g_variant_unref(r);
        return;
    }
    GVariant *inner = NULL;
    g_variant_get(r, "(v)", &inner);
    if (inner) {
        GdkPixbuf *pb = pixmap_to_pixbuf(inner);
        if (pb) {
            GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pb, 16, 16,
                GDK_INTERP_BILINEAR);
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            gtk_image_set_from_pixbuf(GTK_IMAGE(item->icon_img), scaled);
            G_GNUC_END_IGNORE_DEPRECATIONS
            g_object_unref(scaled);
            g_object_unref(pb);
        }
        g_variant_unref(inner);
    }
    g_variant_unref(r);
}

static void on_icon_name_ready(GObject *src, GAsyncResult *res, gpointer data) {
    TrayItem *item = data;
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err) { g_error_free(err); return; }
    if (!item->cancel || g_cancellable_is_cancelled(item->cancel)) {
        if (r) g_variant_unref(r);
        return;
    }
    if (r) {
        GVariant *inner = NULL;
        g_variant_get(r, "(v)", &inner);
        if (inner && g_variant_is_of_type(inner, G_VARIANT_TYPE_STRING)) {
            const char *name = g_variant_get_string(inner, NULL);
            if (name && *name) {
                gtk_image_set_from_icon_name(GTK_IMAGE(item->icon_img), name);
                gtk_image_set_pixel_size(GTK_IMAGE(item->icon_img), 16);
                g_variant_unref(inner);
                g_variant_unref(r);
                return;
            }
        }
        if (inner) g_variant_unref(inner);
        g_variant_unref(r);
    }

    // no name so fall back to IconPixmap
    if (!g_cancellable_is_cancelled(item->cancel))
        g_dbus_connection_call(item->bus,
            item->service, item->sni_path, DBUS_PROP, "Get",
            g_variant_new("(ss)", SNI_IFACE, "IconPixmap"),
            G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, item->cancel,
            on_icon_pixmap_ready, item);
}

static void refresh_icon(TrayItem *item) {
    if (!item->cancel || g_cancellable_is_cancelled(item->cancel)) return;
    g_dbus_connection_call(item->bus,
        item->service, item->sni_path, DBUS_PROP, "Get",
        g_variant_new("(ss)", SNI_IFACE, "IconName"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, item->cancel,
        on_icon_name_ready, item);
}

static void on_new_icon_signal(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal; (void)params;
    refresh_icon(data);
}

static void on_new_status_signal(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    TrayItem *item = data;
    const char *status = NULL;
    g_variant_get(params, "(&s)", &status);
    (void)status;
    refresh_icon(item);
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
        if (g_variant_lookup_value(props, "IconName", NULL) ||
            g_variant_lookup_value(props, "IconPixmap", NULL) ||
            g_variant_lookup_value(props, "Status", NULL))
            refresh_icon(item);
    }
    if (props) g_variant_unref(props);
}

static void on_left_click(GtkGestureClick *gesture, int n, double x, double y, gpointer data) {
    (void)n;
    TrayItem *item = data;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    double sx = 0, sy = 0;
    if (widget) {
        GtkRoot *root = gtk_widget_get_root(widget);
        if (root) {
            double wx, wy;
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            gtk_widget_translate_coordinates(widget, GTK_WIDGET(root), x, y, &wx, &wy);
            G_GNUC_END_IGNORE_DEPRECATIONS
            sx = wx; sy = wy;
        }
    }
    g_dbus_connection_call(item->bus,
        item->service, item->sni_path, SNI_IFACE, "Activate",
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
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            gtk_widget_translate_coordinates(widget, GTK_WIDGET(root), x, y, &wx, &wy);
            G_GNUC_END_IGNORE_DEPRECATIONS
            sx = wx; sy = wy;
        }
    }
    g_dbus_connection_call(item->bus,
        item->service, item->sni_path, SNI_IFACE, "ContextMenu",
        g_variant_new("(ii)", (int)sx, (int)sy),
        NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
}

static void add_tray_item(TrayData *d, const char *sni_id) {
    char *bus_name, *obj_path;
    parse_sni_id(sni_id, &bus_name, &obj_path);

    for (GList *l = d->items; l; l = l->next) {
        TrayItem *t = l->data;
        if (strcmp(t->service, bus_name) == 0) {
            g_free(bus_name);
            g_free(obj_path);
            return;
        }
    }

    TrayItem *item    = g_new0(TrayItem, 1);
    item->service     = bus_name;
    item->sni_path    = obj_path;
    item->bus         = d->bus;
    item->cancel      = g_cancellable_new();

    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-tray-item");
    gtk_widget_add_css_class(btn, "flat");

    item->icon_img = gtk_image_new_from_icon_name("system-run-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(item->icon_img), 16);
    gtk_button_set_child(GTK_BUTTON(btn), item->icon_img);
    item->button = btn;

    GtkGesture *lc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(lc), GDK_BUTTON_PRIMARY);
    g_signal_connect(lc, "pressed", G_CALLBACK(on_left_click), item);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(lc));

    GtkGesture *rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(rc, "pressed", G_CALLBACK(on_right_click), item);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(rc));

    item->prop_sub = g_dbus_connection_signal_subscribe(d->bus,
        item->service, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        item->sni_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_props_changed, item, NULL);

    item->new_icon_sub = g_dbus_connection_signal_subscribe(d->bus,
        item->service, SNI_IFACE, "NewIcon",
        item->sni_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_new_icon_signal, item, NULL);

    item->new_status_sub = g_dbus_connection_signal_subscribe(d->bus,
        item->service, SNI_IFACE, "NewStatus",
        item->sni_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_new_status_signal, item, NULL);

    gtk_box_append(GTK_BOX(d->box), btn);
    d->items = g_list_append(d->items, item);

    refresh_icon(item);
    log_debug("tray: added %s at %s", item->service, item->sni_path);
}

static void on_new_item(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    TrayData *d = user_data;
    const char *sni_id;
    g_variant_get(params, "(&s)", &sni_id);
    add_tray_item(d, sni_id);
}

static void on_item_removed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    TrayData *d = user_data;
    const char *sni_id;
    g_variant_get(params, "(&s)", &sni_id);

    char *bus_name, *obj_path;
    parse_sni_id(sni_id, &bus_name, &obj_path);
    g_free(obj_path);

    for (GList *l = d->items; l; l = l->next) {
        TrayItem *item = l->data;
        if (strcmp(item->service, bus_name) == 0) {
            gtk_box_remove(GTK_BOX(d->box), item->button);
            d->items = g_list_delete_link(d->items, l);
            tray_item_free(item);
            log_debug("tray: removed %s", bus_name);
            break;
        }
    }
    g_free(bus_name);
}

// pick up items that registered before we started
static void on_registered_items_ready(GObject *src, GAsyncResult *res, gpointer data) {
    TrayData *d = data;
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !r) { if (err) g_error_free(err); return; }
    GVariant *inner = NULL;
    g_variant_get(r, "(v)", &inner);
    if (inner && g_variant_is_of_type(inner, G_VARIANT_TYPE_STRING_ARRAY)) {
        gsize n;
        const char **ids = g_variant_get_strv(inner, &n);
        for (gsize i = 0; i < n; i++)
            add_tray_item(d, ids[i]);
        g_free(ids);
    }
    if (inner) g_variant_unref(inner);
    g_variant_unref(r);
}

static void enumerate_existing_items(TrayData *d) {
    g_dbus_connection_call(d->bus,
        WATCHER_BUS, WATCHER_PATH, DBUS_PROP, "Get",
        g_variant_new("(ss)", WATCHER_IFACE, "RegisteredStatusNotifierItems"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL,
        on_registered_items_ready, d);
}

static void tray_data_free(gpointer p) {
    TrayData *d = p;
    if (d->bus) {
        if (d->reg_sub)   g_dbus_connection_signal_unsubscribe(d->bus, d->reg_sub);
        if (d->unreg_sub) g_dbus_connection_signal_unsubscribe(d->bus, d->unreg_sub);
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

    enumerate_existing_items(d);

    g_object_set_data_full(G_OBJECT(d->box), "tray-data", d, tray_data_free);
    return d->box;
}

const ObwlModule module_tray = {
    .name  = "tray",
    .build = tray_build,
};
