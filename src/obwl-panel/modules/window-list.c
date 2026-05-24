#include "../module.h"
#include "../../common/log.h"
#include "../../common/config.h"

#include <gio/gio.h>
#include <string.h>
#include <stdlib.h>

// forward declared in active-app.c
extern void obwl_panel_set_focused_title(const char *title);

/* window list using wlr-foreign-toplevel-management.
 * we subscribe via DBus to org.obwl.ToplevelWatcher which the panel's
 * main.c sets up from the raw wayland protocol.
 *
 * for now we have a simpler version that uses the GtkWindow list from GDK
 * and the wlr protocol is handled in a separate watcher thread.
 * the button list updates when we get a DBus signal. */

typedef struct {
    char     *app_id;
    char     *title;
    bool      active;
    GtkWidget *button;
} ToplevelEntry;

typedef struct {
    GtkWidget *box;
    GList     *toplevels;
    int        max_title;
    bool       show_icons;
    GtkOrientation orient;
} WindowListData;

static void entry_free(ToplevelEntry *e) {
    free(e->app_id);
    free(e->title);
    g_free(e);
}

static void update_button(ToplevelEntry *e, WindowListData *d) {
    (void)d;
    if (!e->button) return;

    // bold if focused
    char markup[512];
    if (e->active) {
        snprintf(markup, sizeof(markup), "<b>%s</b>", e->title ?: e->app_id ?: "?");
    } else {
        snprintf(markup, sizeof(markup), "%s", e->title ?: e->app_id ?: "?");
    }
    GtkWidget *label = gtk_button_get_child(GTK_BUTTON(e->button));
    if (GTK_IS_LABEL(label)) {
        gtk_label_set_markup(GTK_LABEL(label), markup);
    }

    if (e->active)
        gtk_widget_add_css_class(e->button, "active");
    else
        gtk_widget_remove_css_class(e->button, "active");
}

// DBus signal handler from the watcher
static void on_toplevel_signal(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)path; (void)iface;
    WindowListData *d = user_data;

    if (strcmp(signal, "Opened") == 0) {
        const char *app_id, *title;
        guint32 handle;
        g_variant_get(params, "(uss)", &handle, &app_id, &title);

        ToplevelEntry *e = g_new0(ToplevelEntry, 1);
        e->app_id = strdup(app_id);
        e->title  = strdup(title);

        // create a button for this window
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "panel-window-button");
        gtk_widget_add_css_class(btn, "flat");

        GtkWidget *label = gtk_label_new(title);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(label), d->max_title);
        gtk_button_set_child(GTK_BUTTON(btn), label);

        e->button = btn;
        g_object_set_data(G_OBJECT(btn), "handle", GUINT_TO_POINTER(handle));

        gtk_box_append(GTK_BOX(d->box), btn);
        d->toplevels = g_list_append(d->toplevels, e);
        update_button(e, d);

    } else if (strcmp(signal, "Closed") == 0) {
        guint32 handle;
        g_variant_get(params, "(u)", &handle);

        for (GList *l = d->toplevels; l; l = l->next) {
            ToplevelEntry *e = l->data;
            if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(e->button), "handle")) == handle) {
                gtk_box_remove(GTK_BOX(d->box), e->button);
                d->toplevels = g_list_delete_link(d->toplevels, l);
                entry_free(e);
                break;
            }
        }

    } else if (strcmp(signal, "StateChanged") == 0) {
        guint32 handle;
        const char *title;
        gboolean active;
        g_variant_get(params, "(usb)", &handle, &title, &active);

        for (GList *l = d->toplevels; l; l = l->next) {
            ToplevelEntry *e = l->data;
            if (GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(e->button), "handle")) == handle) {
                free(e->title);
                e->title  = strdup(title);
                e->active = active;
                update_button(e, d);
                if (active)
                    obwl_panel_set_focused_title(title);
                break;
            }
        }
    }
}

static GtkWidget *window_list_build(GtkOrientation orient, toml_table_t *opts) {
    WindowListData *d = g_new0(WindowListData, 1);
    d->orient     = orient;
    d->max_title  = (int)config_int(opts, "max_title_len", 24);
    d->show_icons = config_bool(opts, "show_icons", true);
    d->box        = gtk_box_new(orient, 2);

    gtk_widget_add_css_class(d->box, "panel-window-list");

    // subscribe to the toplevel watcher
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        g_dbus_connection_signal_subscribe(bus,
            "org.obwl.ToplevelWatcher",
            "org.obwl.ToplevelWatcher",
            NULL,  // all signals
            "/org/obwl/ToplevelWatcher",
            NULL,
            G_DBUS_SIGNAL_FLAGS_NONE,
            on_toplevel_signal,
            d, NULL);
    }

    g_object_set_data_full(G_OBJECT(d->box), "wl-data", d, g_free);

    return d->box;
}

const ObwlModule module_window_list = {
    .name  = "window-list",
    .build = window_list_build,
};
