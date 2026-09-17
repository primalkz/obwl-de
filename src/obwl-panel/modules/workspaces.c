#include "../module.h"
#include "../panel-window.h"
#include "../../common/log.h"

#include "ext-workspace-v1-client-protocol.h"
#include <gdk/wayland/gdkwayland.h>
#include <string.h>

/* workspace buttons via ext-workspace-v1 (labwc 0.9.6+). click activates
 * and commits. same default-queue drain as taskbar.c */

typedef struct WorkspacesData WorkspacesData;

typedef struct {
    struct ext_workspace_handle_v1 *handle;
    char *name;
    bool  active;
    WorkspacesData *d;
} Workspace;

struct WorkspacesData {
    GtkWidget      *box;
    GtkOrientation  orient;
    GList          *workspaces;

    struct wl_display              *display;
    struct wl_registry             *registry;
    struct ext_workspace_manager_v1 *mgr;
    GSource *wl_src;
    bool     dirty;
};

typedef struct {
    GSource base;
    WorkspacesData *d;
    gpointer fd_tag;
} WsSource;

static void rebuild_buttons(WorkspacesData *d);

static gboolean ws_src_prepare(GSource *s, gint *timeout) {
    (void)s;
    *timeout = -1;
    return FALSE;
}

static gboolean ws_src_check(GSource *s) {
    WsSource *ws = (WsSource*)s;
    return (g_source_query_unix_fd(s, ws->fd_tag) & (G_IO_IN | G_IO_ERR)) != 0;
}

static gboolean ws_src_dispatch(GSource *s, GSourceFunc cb, gpointer data) {
    (void)cb; (void)data;
    WsSource *ws = (WsSource*)s;
    wl_display_dispatch_pending(ws->d->display);
    wl_display_flush(ws->d->display);
    if (ws->d->dirty)
        rebuild_buttons(ws->d);
    return G_SOURCE_CONTINUE;
}

static GSourceFuncs ws_src_funcs = {
    .prepare  = ws_src_prepare,
    .check    = ws_src_check,
    .dispatch = ws_src_dispatch,
};

static void on_ws_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    Workspace *w = data;
    if (w->active) return;
    ext_workspace_handle_v1_activate(w->handle);
    ext_workspace_manager_v1_commit(w->d->mgr);
    wl_display_flush(w->d->display);
}

static int ws_name_cmp(gconstpointer a, gconstpointer b) {
    const Workspace *wa = a, *wb = b;
    // labwc names workspaces 1..n, numeric compare keeps 10 after 9
    return atoi(wa->name ? wa->name : "0") - atoi(wb->name ? wb->name : "0");
}

static void rebuild_buttons(WorkspacesData *d) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(d->box)) != NULL)
        gtk_box_remove(GTK_BOX(d->box), child);

    d->workspaces = g_list_sort(d->workspaces, ws_name_cmp);

    for (GList *l = d->workspaces; l; l = l->next) {
        Workspace *w = l->data;
        GtkWidget *btn = gtk_button_new_with_label(w->name ? w->name : "?");
        gtk_widget_add_css_class(btn, "panel-workspace-button");
        gtk_widget_add_css_class(btn, "flat");
        if (w->active)
            gtk_widget_add_css_class(btn, "active");
        g_signal_connect(btn, "clicked", G_CALLBACK(on_ws_clicked), w);
        gtk_box_append(GTK_BOX(d->box), btn);
    }
    d->dirty = false;
    panel_window_queue_content_resize(d->box);
}

// workspace handle events

static void ws_handle_id(void *data, struct ext_workspace_handle_v1 *h,
    const char *id)
{
    (void)data; (void)h; (void)id;
}

static void ws_handle_name(void *data, struct ext_workspace_handle_v1 *h,
    const char *name)
{
    Workspace *w = data;
    (void)h;
    g_free(w->name);
    w->name = g_strdup(name);
    w->d->dirty = true;
}

static void ws_handle_coordinates(void *data, struct ext_workspace_handle_v1 *h,
    struct wl_array *coords)
{
    (void)data; (void)h; (void)coords;
}

static void ws_handle_state(void *data, struct ext_workspace_handle_v1 *h,
    uint32_t state)
{
    Workspace *w = data;
    (void)h;
    bool active = state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE;
    if (active != w->active) {
        w->active = active;
        w->d->dirty = true;
    }
}

static void ws_handle_capabilities(void *data,
    struct ext_workspace_handle_v1 *h, uint32_t caps)
{
    (void)data; (void)h; (void)caps;
}

static void ws_handle_removed(void *data, struct ext_workspace_handle_v1 *h) {
    Workspace *w = data;
    WorkspacesData *d = w->d;
    d->workspaces = g_list_remove(d->workspaces, w);
    ext_workspace_handle_v1_destroy(h);
    g_free(w->name);
    g_free(w);
    d->dirty = true;
}

// a NULL slot aborts on the first such event
static const struct ext_workspace_handle_v1_listener ws_listener = {
    .id           = ws_handle_id,
    .name         = ws_handle_name,
    .coordinates  = ws_handle_coordinates,
    .state        = ws_handle_state,
    .capabilities = ws_handle_capabilities,
    .removed      = ws_handle_removed,
};

// groups aren't shown but the proxy still has to be handled

static void grp_capabilities(void *data,
    struct ext_workspace_group_handle_v1 *g, uint32_t caps)
{
    (void)data; (void)g; (void)caps;
}

static void grp_output_enter(void *data,
    struct ext_workspace_group_handle_v1 *g, struct wl_output *o)
{
    (void)data; (void)g; (void)o;
}

static void grp_output_leave(void *data,
    struct ext_workspace_group_handle_v1 *g, struct wl_output *o)
{
    (void)data; (void)g; (void)o;
}

static void grp_workspace_enter(void *data,
    struct ext_workspace_group_handle_v1 *g, struct ext_workspace_handle_v1 *w)
{
    (void)data; (void)g; (void)w;
}

static void grp_workspace_leave(void *data,
    struct ext_workspace_group_handle_v1 *g, struct ext_workspace_handle_v1 *w)
{
    (void)data; (void)g; (void)w;
}

static void grp_removed(void *data, struct ext_workspace_group_handle_v1 *g) {
    (void)data;
    ext_workspace_group_handle_v1_destroy(g);
}

static const struct ext_workspace_group_handle_v1_listener grp_listener = {
    .capabilities    = grp_capabilities,
    .output_enter    = grp_output_enter,
    .output_leave    = grp_output_leave,
    .workspace_enter = grp_workspace_enter,
    .workspace_leave = grp_workspace_leave,
    .removed         = grp_removed,
};

// manager events

static void mgr_workspace_group(void *data,
    struct ext_workspace_manager_v1 *mgr,
    struct ext_workspace_group_handle_v1 *group)
{
    (void)data; (void)mgr;
    ext_workspace_group_handle_v1_add_listener(group, &grp_listener, NULL);
}

static void mgr_workspace(void *data, struct ext_workspace_manager_v1 *mgr,
    struct ext_workspace_handle_v1 *handle)
{
    (void)mgr;
    WorkspacesData *d = data;
    Workspace *w = g_new0(Workspace, 1);
    w->handle = handle;
    w->d = d;
    d->workspaces = g_list_append(d->workspaces, w);
    ext_workspace_handle_v1_add_listener(handle, &ws_listener, w);
}

static void mgr_done(void *data, struct ext_workspace_manager_v1 *mgr) {
    (void)mgr;
    WorkspacesData *d = data;
    // done closes each atomic batch so redraw here since the fd source can miss it
    rebuild_buttons(d);
}

static void mgr_finished(void *data, struct ext_workspace_manager_v1 *mgr) {
    (void)data; (void)mgr;
}

static const struct ext_workspace_manager_v1_listener mgr_listener = {
    .workspace_group = mgr_workspace_group,
    .workspace       = mgr_workspace,
    .done            = mgr_done,
    .finished        = mgr_finished,
};

static void on_registry_global(void *data, struct wl_registry *reg,
    uint32_t name, const char *interface, uint32_t version)
{
    WorkspacesData *d = data;
    if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0) {
        d->mgr = wl_registry_bind(reg, name,
            &ext_workspace_manager_v1_interface, MIN(version, 1u));
        ext_workspace_manager_v1_add_listener(d->mgr, &mgr_listener, d);
    }
}

static void on_registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global        = on_registry_global,
    .global_remove = on_registry_remove,
};

static void workspaces_free(gpointer p) {
    WorkspacesData *d = p;
    if (d->wl_src) {
        g_source_destroy(d->wl_src);
        g_source_unref(d->wl_src);
    }
    // see the taskbar.c teardown note
    if (d->mgr) ext_workspace_manager_v1_stop(d->mgr);
    for (GList *l = d->workspaces; l; l = l->next) {
        Workspace *w = l->data;
        ext_workspace_handle_v1_destroy(w->handle);
        g_free(w->name);
        g_free(w);
    }
    g_list_free(d->workspaces);
    g_free(d);
}

static GtkWidget *workspaces_build(GtkOrientation orient, toml_table_t *opts) {
    (void)opts;
    WorkspacesData *d = g_new0(WorkspacesData, 1);
    d->orient = orient;
    d->box = gtk_box_new(orient, 2);
    gtk_widget_add_css_class(d->box, "panel-workspaces");
    g_object_set_data_full(G_OBJECT(d->box), "ws-data", d, workspaces_free);

    GdkDisplay *gdk_display = gdk_display_get_default();
    if (!GDK_IS_WAYLAND_DISPLAY(gdk_display)) {
        log_warn("workspaces: not a wayland display");
        return d->box;
    }
    d->display = gdk_wayland_display_get_wl_display(gdk_display);

    d->registry = wl_display_get_registry(d->display);
    wl_registry_add_listener(d->registry, &registry_listener, d);
    // no roundtrip, GTK4 owns the fd
    wl_display_flush(d->display);

    WsSource *src = (WsSource*)g_source_new(&ws_src_funcs, sizeof(WsSource));
    src->d = d;
    src->fd_tag = g_source_add_unix_fd(&src->base,
        wl_display_get_fd(d->display), G_IO_IN | G_IO_ERR);
    g_source_set_priority(&src->base, G_PRIORITY_DEFAULT);
    g_source_attach(&src->base, NULL);
    d->wl_src = &src->base;

    return d->box;
}

const ObwlModule module_workspaces = {
    .name  = "workspaces",
    .build = workspaces_build,
};
