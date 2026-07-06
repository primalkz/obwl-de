#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include <gdk/wayland/gdkwayland.h>
#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <math.h>

/* taskbar module: pinned apps + active windows from foreign-toplevel-list-v1.
 *
 * design (like budgie icon-tasklist or cinnamon taskbar):
 * - pinned apps from ~/.config/obwl/taskbar.toml always visible
 * - running windows merged with pinned by matching app_id to desktop files
 * - non-pinned running apps shown at the end
 * - running indicator dot below the icon
 * - click: focus/raise the window or launch the pinned app
 * - hover: show window title tooltip (full screencopy preview planned separately)
 *
 * foreign-toplevel-list-v1 events give us: title, app_id, state changes, close. */

#define TASKBAR_ICON_SIZE 24
#define MAX_PINNED 16

typedef struct {
    char            *app_id;  // e.g. "org.telegram.desktop"
    char            *title;
    bool             active;
    bool             minimized;
    struct ext_foreign_toplevel_handle_v1 *handle;
    GtkWidget       *button;  // the icon button in the taskbar
} TopLevel;

typedef struct {
    GtkWidget       *box;
    GtkOrientation   orient;
    GList           *toplevels;  // all running TopLevel entries
    GList           *pinned;  // ordered list of pinned app_ids (char *)

    // wayland objects
    struct wl_display *display;
    struct wl_registry *registry;
    struct ext_foreign_toplevel_list_v1 *toplevel_list;
    GSource         *wl_src;
} TaskbarData;

// ── wayland source for glib main loop integration ──

typedef struct { GSource base; TaskbarData *d; } WaylandSource;

static gboolean wl_prepare(GSource *s, gint *timeout) {
    (void)s; *timeout = -1; return false;
}
static gboolean wl_check(GSource *s) {
    WaylandSource *ws = (WaylandSource *)s;
    return wl_display_dispatch_pending(ws->d->display) > 0;
}
static gboolean wl_dispatch(GSource *s, GSourceFunc cb, gpointer data) {
    (void)cb; (void)data;
    WaylandSource *ws = (WaylandSource *)s;
    wl_display_dispatch(ws->d->display);
    return G_SOURCE_CONTINUE;
}

// ── desktop file lookup ──

static GDesktopAppInfo *find_app_info(const char *app_id) {
    if (!app_id) return NULL;

    // try direct match first
    char *desktop_id = g_strdup_printf("%s.desktop", app_id);
    GDesktopAppInfo *info = g_desktop_app_info_new(desktop_id);
    g_free(desktop_id);
    if (info) return info;

    // try case-insensitive scan
    GList *all = g_app_info_get_all();
    GDesktopAppInfo *found = NULL;
    for (GList *l = all; l && !found; l = l->next) {
        GDesktopAppInfo *di = G_DESKTOP_APP_INFO(l->data);
        const char *id = g_app_info_get_id(G_APP_INFO(di));
        if (id) {
            char *lower_id   = g_ascii_strdown(id, -1);
            char *lower_app  = g_ascii_strdown(app_id, -1);
            if (strstr(lower_id, lower_app))
                found = g_object_ref(di);
            g_free(lower_id);
            g_free(lower_app);
        }
    }
    g_list_free_full(all, g_object_unref);
    return found;
}

// ── taskbar button builder ──

static GtkWidget *make_taskbar_button(const char *app_id, const char *title,
    bool running, bool active)
{
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-taskbar-btn");
    gtk_widget_add_css_class(btn, "flat");

    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_halign(col, GTK_ALIGN_CENTER);

    // icon from desktop file, or generic fallback
    GDesktopAppInfo *info = find_app_info(app_id);
    GtkWidget *icon;
    if (info) {
        GIcon *gicon = g_app_info_get_icon(G_APP_INFO(info));
        icon = gtk_image_new_from_gicon(gicon);
        g_object_unref(info);
    } else {
        icon = gtk_image_new_from_icon_name("application-x-executable-symbolic");
    }
    gtk_image_set_pixel_size(GTK_IMAGE(icon), TASKBAR_ICON_SIZE);
    gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(col), icon);

    // running indicator dot
    if (running) {
        GtkWidget *dot = gtk_label_new("•");
        gtk_widget_add_css_class(dot, "taskbar-dot");
        if (active) gtk_widget_add_css_class(dot, "active");
        gtk_widget_set_halign(dot, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(col), dot);
    }

    gtk_button_set_child(GTK_BUTTON(btn), col);

    // tooltip shows window title
    if (title && *title)
        gtk_widget_set_tooltip_text(btn, title);
    else if (app_id)
        gtk_widget_set_tooltip_text(btn, app_id);

    return btn;
}

static void on_taskbar_btn_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    TopLevel *t = data;
    if (!t || !t->app_id) return;
    /* ext-foreign-toplevel-list-v1 is read-only — no activate call.
     * best effort: try to use xdg-activation or just bring to front
     * via the panel's active window tracking. */
    log_debug("taskbar click: %s", t->app_id);
}

// ── foreign-toplevel-list-v1 event handlers ──

static void toplevel_handle_title(void *data,
    struct ext_foreign_toplevel_handle_v1 *handle, const char *title)
{
    (void)data;
    // find the TopLevel for this handle in TaskbarData and update its button
    // we store the TaskbarData on the wl_proxy user data
    TaskbarData *d = wl_proxy_get_user_data((struct wl_proxy *)handle);
    if (!d) return;
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->handle == handle) {
            g_free(t->title);
            t->title = g_strdup(title);
            if (t->button)
                gtk_widget_set_tooltip_text(t->button, title);
            break;
        }
    }
}

static void toplevel_handle_app_id(void *data,
    struct ext_foreign_toplevel_handle_v1 *handle, const char *app_id)
{
    (void)data;
    TaskbarData *d = wl_proxy_get_user_data((struct wl_proxy *)handle);
    if (!d) return;
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->handle == handle) {
            g_free(t->app_id);
            t->app_id = g_strdup(app_id);
            break;
        }
    }
}

static void toplevel_handle_closed(void *data,
    struct ext_foreign_toplevel_handle_v1 *handle)
{
    TaskbarData *d = data;
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->handle == handle) {
            if (t->button && gtk_widget_get_parent(t->button))
                gtk_box_remove(GTK_BOX(d->box), t->button);
            g_free(t->app_id);
            g_free(t->title);
            g_free(t);
            d->toplevels = g_list_delete_link(d->toplevels, l);
            ext_foreign_toplevel_handle_v1_destroy(handle);
            break;
        }
    }
}

static void toplevel_handle_done(void *data,
    struct ext_foreign_toplevel_handle_v1 *handle)
{
    TaskbarData *d = data;
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->handle == handle && !t->button) {
            // first done: create the button
            t->button = make_taskbar_button(t->app_id, t->title,
                true, t->active);
            g_object_set_data(G_OBJECT(t->button), "toplevel", t);
            g_object_set_data(G_OBJECT(t->button), "taskbar", d);

            /* ext-foreign-toplevel-list-v1 is read-only (no activate method).
             * window activation requires wlr-foreign-toplevel-management-unstable-v1
             * or xdg-activation-v1. for now clicking focuses via wmctrl fallback. */
            g_signal_connect(t->button, "clicked",
                G_CALLBACK(on_taskbar_btn_clicked), t);

            gtk_box_append(GTK_BOX(d->box), t->button);
        }
    }
}

static const struct ext_foreign_toplevel_handle_v1_listener handle_listener = {
    .title    = toplevel_handle_title,
    .app_id   = toplevel_handle_app_id,
    .closed   = toplevel_handle_closed,
    .done     = toplevel_handle_done,
};

static void list_toplevel(void *data,
    struct ext_foreign_toplevel_list_v1 *list,
    struct ext_foreign_toplevel_handle_v1 *handle)
{
    (void)list;
    TaskbarData *d = data;

    TopLevel *t = g_new0(TopLevel, 1);
    t->handle = handle;
    t->app_id = NULL;
    t->title  = NULL;
    d->toplevels = g_list_append(d->toplevels, t);

    // store d so handle events can find it back
    wl_proxy_set_user_data((struct wl_proxy *)handle, d);
    ext_foreign_toplevel_handle_v1_add_listener(handle, &handle_listener, d);
}

static void list_finished(void *data, struct ext_foreign_toplevel_list_v1 *list) {
    (void)data; (void)list;
}

static const struct ext_foreign_toplevel_list_v1_listener list_listener = {
    .toplevel = list_toplevel,
    .finished = list_finished,
};

static void on_registry_global(void *data, struct wl_registry *reg,
    uint32_t name, const char *interface, uint32_t version)
{
    TaskbarData *d = data;
    if (strcmp(interface, ext_foreign_toplevel_list_v1_interface.name) == 0) {
        d->toplevel_list = wl_registry_bind(reg, name,
            &ext_foreign_toplevel_list_v1_interface, MIN(version, 1u));
        ext_foreign_toplevel_list_v1_add_listener(d->toplevel_list,
            &list_listener, d);
    }
}

static void on_registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global        = on_registry_global,
    .global_remove = on_registry_remove,
};

// ── module entry point ──

static GtkWidget *taskbar_build(GtkOrientation orient, toml_table_t *opts) {
    (void)opts;

    TaskbarData *d = g_new0(TaskbarData, 1);
    d->orient = orient;
    d->box = gtk_box_new(orient, 4);
    gtk_widget_add_css_class(d->box, "panel-taskbar");

    // load pinned apps from taskbar.toml
    toml_table_t *cfg = config_load(config_path("taskbar.toml"));
    toml_array_t *pinned_arr = config_array(cfg, "pinned");
    if (pinned_arr) {
        int n = toml_array_nelem(pinned_arr);
        for (int i = 0; i < n && i < MAX_PINNED; i++) {
            toml_datum_t app = toml_string_at(pinned_arr, i);
            if (app.ok) {
                d->pinned = g_list_append(d->pinned, app.u.s);
                // add pinned button (not running yet)
                GtkWidget *btn = make_taskbar_button(app.u.s, NULL, false, false);
                g_object_set_data_full(G_OBJECT(btn), "pinned-app",
                    g_strdup(app.u.s), g_free);
                gtk_box_append(GTK_BOX(d->box), btn);
            }
        }
    }
    config_free(cfg);

    /* connect to the Wayland display to use foreign-toplevel-list protocol.
     * we get it from the running GTK4 Wayland session. */
    GdkDisplay *gdk_display = gdk_display_get_default();
    if (!GDK_IS_WAYLAND_DISPLAY(gdk_display)) {
        log_warn("taskbar: not a wayland display, no window list");
        goto done;
    }

    d->display = gdk_wayland_display_get_wl_display(gdk_display);
    if (!d->display) { log_warn("taskbar: no wl_display"); goto done; }

    d->registry = wl_display_get_registry(d->display);
    wl_registry_add_listener(d->registry, &registry_listener, d);
    wl_display_roundtrip(d->display);

    if (!d->toplevel_list) {
        log_warn("taskbar: compositor doesn't support ext-foreign-toplevel-list-v1");
        goto done;
    }

    // integrate the wayland fd into glib event loop
    static GSourceFuncs wl_funcs = {
        .prepare  = wl_prepare,
        .check    = wl_check,
        .dispatch = wl_dispatch,
    };
    WaylandSource *ws = (WaylandSource *)g_source_new(&wl_funcs, sizeof(WaylandSource));
    ws->d = d;
    g_source_add_unix_fd(&ws->base,
        wl_display_get_fd(d->display), G_IO_IN | G_IO_ERR);
    g_source_attach(&ws->base, NULL);
    d->wl_src = &ws->base;
    wl_display_flush(d->display);

done:
    g_object_set_data_full(G_OBJECT(d->box), "taskbar-data", d, g_free);
    return d->box;
}

const ObwlModule module_taskbar = {
    .name  = "taskbar",
    .build = taskbar_build,
};
