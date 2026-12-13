#include "../module.h"
#include "../panel-window.h"
#include "../../common/config.h"
#include "../../common/log.h"
#include "../../common/ipc.h"

extern void obwl_panel_set_focused_title(const char *title);

#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include <gdk/wayland/gdkwayland.h>
#include <gio/gdesktopappinfo.h>
#include <string.h>

/* taskbar: pinned apps plus the live window list. uses
 * wlr-foreign-toplevel-management because the ext list-only protocol has no
 * activate request. see the fd GSource below for how dispatch works */

#define TASKBAR_ICON_SIZE_DEFAULT 24
#define MAX_PINNED 16

typedef struct TaskbarData TaskbarData;

typedef struct {
    char  *app_id;
    char  *title;
    bool   active;
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    TaskbarData *d;  // backref so click handlers can reach the seat
} TopLevel;

struct TaskbarData {
    GtkWidget      *box;
    GtkOrientation  orient;
    int             icon_size;
    GList          *toplevels;

    char           *pinned[MAX_PINNED];
    int             n_pinned;

    struct wl_display                        *display;
    struct wl_registry                       *registry;
    struct zwlr_foreign_toplevel_manager_v1  *manager;
    struct wl_seat                           *seat;
    GSource        *wl_src;  // fd-watching GSource, replaces poll timer
    bool            needs_rebuild;
};

/* watches the Wayland fd at DEFAULT+1 so we drain the default queue right
 * after GTK4's own source at DEFAULT (0) routes our events into it */
typedef struct {
    GSource      base;
    TaskbarData *d;
    gpointer     fd_tag;
} WlSource;

static gboolean wl_source_prepare(GSource *s, gint *timeout) {
    (void)s;
    *timeout = -1;
    return FALSE;
}

static gboolean wl_source_check(GSource *s) {
    WlSource *ws = (WlSource*)s;
    GIOCondition cond = g_source_query_unix_fd(s, ws->fd_tag);
    return (cond & (G_IO_IN | G_IO_ERR)) != 0;
}

static void rebuild_taskbar(TaskbarData *d);  // defined after protocol callbacks

static gboolean wl_source_dispatch(GSource *s, GSourceFunc cb, gpointer data) {
    (void)cb; (void)data;
    WlSource *ws = (WlSource*)s;
    // GTK4 already read the bytes so just drain the queue
    wl_display_dispatch_pending(ws->d->display);
    wl_display_flush(ws->d->display);
    if (ws->d->needs_rebuild)
        rebuild_taskbar(ws->d);
    return G_SOURCE_CONTINUE;
}

static GSourceFuncs wl_source_funcs = {
    .prepare  = wl_source_prepare,
    .check    = wl_source_check,
    .dispatch = wl_source_dispatch,
};

static GDesktopAppInfo *find_app_info(const char *app_id) {
    if (!app_id || !*app_id) return NULL;

    /* match the common id patterns directly. g_app_info_get_all() crashes on
     * malformed .desktop files like wine extension entries with a bad Exec */
    GDesktopAppInfo *info = NULL;

    char *id = g_strdup_printf("%s.desktop", app_id);
    info = g_desktop_app_info_new(id);
    g_free(id);
    if (info) return info;

    const char *dot = strrchr(app_id, '.');
    if (dot && dot[1]) {
        char *short_id = g_strdup_printf("%s.desktop", dot + 1);
        info = g_desktop_app_info_new(short_id);
        g_free(short_id);
        if (info) return info;
    }

    char *lower = g_ascii_strdown(app_id, -1);
    char *lower_id = g_strdup_printf("%s.desktop", lower);
    info = g_desktop_app_info_new(lower_id);
    g_free(lower_id);
    g_free(lower);

    return info;
}

static void on_app_menu(GtkGestureClick *g, int n, double x, double y, gpointer data);

static GtkWidget *make_icon_button(const char *app_id, const char *tooltip,
    bool running, bool active, int icon_size)
{
    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-taskbar-btn");
    gtk_widget_add_css_class(btn, "flat");
    if (active) gtk_widget_add_css_class(btn, "active");
    // css draws the running dot so it never shifts the icon off center
    if (running) gtk_widget_add_css_class(btn, "running");

    GDesktopAppInfo *info = find_app_info(app_id);
    GtkWidget *icon;
    if (info) {
        GIcon *gicon = g_app_info_get_icon(G_APP_INFO(info));
        icon = gtk_image_new_from_gicon(gicon);
        g_object_unref(info);
    } else {
        icon = gtk_image_new_from_icon_name("application-x-executable-symbolic");
    }
    gtk_image_set_pixel_size(GTK_IMAGE(icon), icon_size > 0 ? icon_size : TASKBAR_ICON_SIZE_DEFAULT);
    gtk_button_set_child(GTK_BUTTON(btn), icon);

    char *id = g_strdup(app_id);
    g_object_set_data_full(G_OBJECT(btn), "app-id", id, g_free);
    GtkGesture *rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(rc, "pressed", G_CALLBACK(on_app_menu), id);
    gtk_widget_add_controller(btn, GTK_EVENT_CONTROLLER(rc));
    if (tooltip && *tooltip)
        gtk_widget_set_tooltip_text(btn, tooltip);
    else if (app_id && *app_id)
        gtk_widget_set_tooltip_text(btn, app_id);

    return btn;
}

static void on_pinned_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    const char *app_id = data;
    GDesktopAppInfo *info = find_app_info(app_id);
    if (info) {
        g_app_info_launch(G_APP_INFO(info), NULL, NULL, NULL);
        g_object_unref(info);
    }
}

static void menu_done(GtkWidget *item) {
    GtkWidget *pop = gtk_widget_get_ancestor(item, GTK_TYPE_POPOVER);
    gtk_popover_popdown(GTK_POPOVER(pop));
}

static void on_menu_new(GtkButton *b, gpointer app_id) {
    menu_done(GTK_WIDGET(b));
    on_pinned_clicked(NULL, app_id);
}

static void on_menu_close(GtkButton *b, gpointer data) {
    TopLevel *t = data;
    menu_done(GTK_WIDGET(b));
    zwlr_foreign_toplevel_handle_v1_close(t->handle);
    wl_display_flush(t->d->display);
}

// rewrite only the pinned list so comments in taskbar.toml survive
static void save_pinned(TaskbarData *d) {
    GString *list = g_string_new("pinned = [\n");
    for (int i = 0; i < d->n_pinned; i++)
        g_string_append_printf(list, "    \"%s\",\n", d->pinned[i]);
    g_string_append(list, "]");

    const char *path = config_path("taskbar.toml");
    char *old = NULL;
    g_file_get_contents(path, &old, NULL, NULL);
    GString *out = g_string_new(old ? old : "");
    char *start = old ? strstr(old, "pinned =") : NULL;
    char *end = start ? strchr(start, ']') : NULL;
    if (end) {
        g_string_erase(out, start - old, end - start + 1);
        g_string_insert(out, start - old, list->str);
    } else {
        g_string_append_printf(out, "\n%s\n", list->str);
    }
    g_file_set_contents(path, out->str, -1, NULL);
    g_string_free(out, true);
    g_string_free(list, true);
    g_free(old);
    // every panel with a taskbar rebuilds from the file
    ipc_call("org.obwl.Panel", "/org/obwl/Panel", "org.obwl.Panel", "Reload", NULL);
}

static int pinned_index(TaskbarData *d, const char *app_id) {
    for (int i = 0; i < d->n_pinned; i++)
        if (strcmp(d->pinned[i], app_id) == 0) return i;
    return -1;
}

static void on_menu_pin(GtkButton *b, gpointer data) {
    GtkWidget *owner = gtk_widget_get_parent(gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER));
    TaskbarData *d = g_object_get_data(G_OBJECT(owner), "taskbar");
    const char *app_id = data;
    menu_done(GTK_WIDGET(b));
    int i = pinned_index(d, app_id);
    if (i >= 0) {
        g_free(d->pinned[i]);
        memmove(&d->pinned[i], &d->pinned[i + 1], (d->n_pinned - i - 1) * sizeof(char *));
        d->n_pinned--;
    } else if (d->n_pinned < MAX_PINNED) {
        d->pinned[d->n_pinned++] = g_strdup(app_id);
    }
    save_pinned(d);
}

static void menu_add(GtkWidget *box, const char *label, GCallback cb, gpointer data) {
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "flat");
    g_signal_connect(b, "clicked", cb, data);
    gtk_box_append(GTK_BOX(box), b);
}

// a button handler can still be running when closed fires so unparent on idle
static void unparent_later(GtkWidget *pop) {
    g_idle_add_once((GSourceOnceFunc)gtk_widget_unparent, pop);
}

// claiming the click keeps the module menu and the settings shortcut quiet
static void on_app_menu(GtkGestureClick *g, int n, double x, double y, gpointer data) {
    GtkWidget *btn = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    TopLevel *t = g_object_get_data(G_OBJECT(btn), "toplevel");
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    TaskbarData *d = g_object_get_data(G_OBJECT(btn), "taskbar");
    menu_add(box, pinned_index(d, data) >= 0 ? "Unpin from taskbar" : "Pin to taskbar",
        G_CALLBACK(on_menu_pin), data);
    menu_add(box, "New Window", G_CALLBACK(on_menu_new), data);
    if (t) menu_add(box, "Close", G_CALLBACK(on_menu_close), t);

    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    g_signal_connect(pop, "closed", G_CALLBACK(unparent_later), NULL);
    gtk_widget_set_parent(pop, btn);
    gtk_popover_popup(GTK_POPOVER(pop));
}

static void on_window_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    TopLevel *t = data;
    if (!t->d->seat) return;
    // clicking the focused window minimizes it, anything else gets focus
    if (t->active)
        zwlr_foreign_toplevel_handle_v1_set_minimized(t->handle);
    else
        zwlr_foreign_toplevel_handle_v1_activate(t->handle, t->d->seat);
    wl_display_flush(t->d->display);
}

static void free_app_id(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}

// rebuild every button from the current toplevels and the pinned list
static void rebuild_taskbar(TaskbarData *d) {
    int icon_size = panel_icon_size(d->box, d->icon_size);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(d->box)) != NULL)
        gtk_box_remove(GTK_BOX(d->box), child);

    GHashTable *running = g_hash_table_new(g_str_hash, g_str_equal);
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->app_id && *t->app_id)
            g_hash_table_insert(running, t->app_id, t);
    }

    // pinned first; a pinned app with a live window focuses it, else launch
    for (int i = 0; i < d->n_pinned; i++) {
        TopLevel *t = g_hash_table_lookup(running, d->pinned[i]);
        GtkWidget *btn = make_icon_button(d->pinned[i],
            t ? (t->title ? t->title : d->pinned[i]) : NULL,
            t != NULL, t && t->active, icon_size);
        if (t)
            g_signal_connect(btn, "clicked",
                G_CALLBACK(on_window_clicked), t);
        else
            g_signal_connect_data(btn, "clicked",
                G_CALLBACK(on_pinned_clicked), g_strdup(d->pinned[i]),
                free_app_id, 0);
        g_object_set_data(G_OBJECT(btn), "toplevel", t);
        g_object_set_data(G_OBJECT(btn), "taskbar", d);
        if (t) g_hash_table_remove(running, d->pinned[i]);
        gtk_box_append(GTK_BOX(d->box), btn);
    }

    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (!t->app_id || !g_hash_table_contains(running, t->app_id))
            continue;
        GtkWidget *btn = make_icon_button(t->app_id,
            t->title ? t->title : t->app_id, true, t->active, icon_size);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_window_clicked), t);
        g_object_set_data(G_OBJECT(btn), "toplevel", t);
        g_object_set_data(G_OBJECT(btn), "taskbar", d);
        gtk_box_append(GTK_BOX(d->box), btn);
    }

    g_hash_table_destroy(running);
    d->needs_rebuild = false;

    TopLevel *active = NULL;
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->active) { active = t; break; }
    }
    if (active) {
        GDesktopAppInfo *info = find_app_info(active->app_id);
        const char *name = info ? g_app_info_get_name(G_APP_INFO(info)) : NULL;
        obwl_panel_set_focused_title(name ? name : (active->title ? active->title : active->app_id));
        if (info) g_object_unref(info);
    } else {
        obwl_panel_set_focused_title("");
    }

    gtk_widget_queue_resize(d->box);
    panel_window_queue_content_resize(d->box);
}

// wlr-foreign-toplevel callbacks

static TopLevel *find_toplevel(TaskbarData *d,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->handle == handle) return t;
    }
    return NULL;
}

static void toplevel_handle_title(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title)
{
    TopLevel *t = find_toplevel(data, handle);
    if (t) {
        g_free(t->title);
        t->title = g_strdup(title);
    }
}

static void toplevel_handle_app_id(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app_id)
{
    TopLevel *t = find_toplevel(data, handle);
    if (t) {
        g_free(t->app_id);
        t->app_id = g_strdup(app_id);
    }
}

static void toplevel_handle_state(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *state)
{
    TopLevel *t = find_toplevel(data, handle);
    if (!t) return;
    bool was = t->active;
    t->active = false;
    uint32_t *s;
    wl_array_for_each(s, state) {
        if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED)
            t->active = true;
    }
    if (t->active != was)
        t->d->needs_rebuild = true;
}

static void toplevel_handle_closed(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    TaskbarData *d = data;
    TopLevel *t = find_toplevel(d, handle);
    if (t) {
        d->toplevels = g_list_remove(d->toplevels, t);
        g_free(t->app_id);
        g_free(t->title);
        g_free(t);
        zwlr_foreign_toplevel_handle_v1_destroy(handle);
        d->needs_rebuild = true;
    }
}

static void toplevel_handle_done(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    TaskbarData *d = data;
    (void)handle;
    d->needs_rebuild = true;
}

static void toplevel_handle_output_enter(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
    (void)data; (void)handle; (void)output;
}

static void toplevel_handle_output_leave(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
    (void)data; (void)handle; (void)output;
}

static void toplevel_handle_parent(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct zwlr_foreign_toplevel_handle_v1 *parent)
{
    (void)data; (void)handle; (void)parent;
}

// a NULL slot aborts on the first such event
static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
    .title        = toplevel_handle_title,
    .app_id       = toplevel_handle_app_id,
    .output_enter = toplevel_handle_output_enter,
    .output_leave = toplevel_handle_output_leave,
    .state        = toplevel_handle_state,
    .done         = toplevel_handle_done,
    .closed       = toplevel_handle_closed,
    .parent       = toplevel_handle_parent,
};

static void on_manager_toplevel(void *data,
    struct zwlr_foreign_toplevel_manager_v1 *mgr,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)mgr;
    TaskbarData *d = data;
    TopLevel *t = g_new0(TopLevel, 1);
    t->handle = handle;
    t->d = d;
    d->toplevels = g_list_append(d->toplevels, t);
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &handle_listener, d);
}

static void on_manager_finished(void *data,
    struct zwlr_foreign_toplevel_manager_v1 *mgr)
{
    (void)data; (void)mgr;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = {
    .toplevel = on_manager_toplevel,
    .finished = on_manager_finished,
};

static void on_registry_global(void *data, struct wl_registry *reg,
    uint32_t name, const char *interface, uint32_t version)
{
    TaskbarData *d = data;
    if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        d->manager = wl_registry_bind(reg, name,
            &zwlr_foreign_toplevel_manager_v1_interface, MIN(version, 3u));
        zwlr_foreign_toplevel_manager_v1_add_listener(d->manager,
            &manager_listener, d);
    } else if (strcmp(interface, "wl_seat") == 0 && !d->seat) {
        d->seat = wl_registry_bind(reg, name, &wl_seat_interface,
            MIN(version, 4u));
    }
}

static void on_registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global        = on_registry_global,
    .global_remove = on_registry_remove,
};

static void taskbar_data_free(TaskbarData *d) {
    if (d->wl_src) {
        g_source_destroy(d->wl_src);
        g_source_unref(d->wl_src);
    }
    // destroying these mid-session races the server into a fatal error
    if (d->manager)  zwlr_foreign_toplevel_manager_v1_stop(d->manager);
    for (GList *l = d->toplevels; l; l = l->next) {
        TopLevel *t = l->data;
        if (t->handle) zwlr_foreign_toplevel_handle_v1_destroy(t->handle);
        g_free(t->app_id);
        g_free(t->title);
        g_free(t);
    }
    g_list_free(d->toplevels);
    for (int i = 0; i < d->n_pinned; i++)
        g_free(d->pinned[i]);
    g_free(d);
}

static void taskbar_destroy(GtkWidget *widget) {
    TaskbarData *d = g_object_get_data(G_OBJECT(widget), "taskbar-data");
    if (d) taskbar_data_free(d);
}

static GtkWidget *taskbar_build(GtkOrientation orient, toml_table_t *opts) {
    TaskbarData *d = g_new0(TaskbarData, 1);
    d->orient    = orient;
    d->icon_size = (int)config_int(opts, "icon_size", TASKBAR_ICON_SIZE_DEFAULT);
    d->box = gtk_box_new(orient, d->icon_size > 32 ? 8 : 4);
    gtk_widget_add_css_class(d->box, "panel-taskbar");

    toml_table_t *cfg = config_load(config_path("taskbar.toml"));
    toml_array_t *pinned_arr = config_array(cfg, "pinned");
    if (pinned_arr) {
        int n = toml_array_nelem(pinned_arr);
        for (int i = 0; i < n && i < MAX_PINNED; i++) {
            toml_datum_t app = toml_string_at(pinned_arr, i);
            if (app.ok) d->pinned[d->n_pinned++] = app.u.s;
        }
    }
    config_free(cfg);

    g_object_set_data(G_OBJECT(d->box), "taskbar-data", d);

    GdkDisplay *gdk_display = gdk_display_get_default();
    if (!GDK_IS_WAYLAND_DISPLAY(gdk_display)) {
        log_warn("taskbar: not a wayland display");
        goto show_pinned;
    }

    d->display = gdk_wayland_display_get_wl_display(gdk_display);
    if (!d->display) { log_warn("taskbar: no wl_display"); goto show_pinned; }

    d->registry = wl_display_get_registry(d->display);
    wl_registry_add_listener(d->registry, &registry_listener, d);
    /* flush and let GTK4's source read the reply. never roundtrip here, it
     * reads the fd GTK4 also manages and corrupts the heap (SIGABRT) when two
     * panel windows init at once */
    wl_display_flush(d->display);

    /* DEFAULT+1 so GTK4 reads the fd first and we drain what it routed.
     * fires the moment the compositor sends anything, no poll interval */
    WlSource *wsrc = (WlSource*)g_source_new(&wl_source_funcs, sizeof(WlSource));
    wsrc->d = d;
    wsrc->fd_tag = g_source_add_unix_fd(&wsrc->base,
        wl_display_get_fd(d->display),
        G_IO_IN | G_IO_ERR);
    /* must stay at DEFAULT: GTK4 registers first and routes to the default
     * queue, we dispatch second and drain it. at DEFAULT+1 GLib drops the fd
     * from the poll once GTK4's source is ready so it would never fire */
    g_source_set_priority(&wsrc->base, G_PRIORITY_DEFAULT);
    g_source_attach(&wsrc->base, NULL);
    d->wl_src = &wsrc->base;

show_pinned:
    rebuild_taskbar(d);
    // panel thickness is only known once we sit in the window
    g_signal_connect_swapped(d->box, "map", G_CALLBACK(rebuild_taskbar), d);
    return d->box;
}

const ObwlModule module_taskbar = {
    .name    = "taskbar",
    .build   = taskbar_build,
    .destroy = taskbar_destroy,
};
