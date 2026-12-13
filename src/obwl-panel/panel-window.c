#include "panel-window.h"
#include "module.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/ipc.h"

#include <gdk/wayland/gdkwayland.h>
#include "ext-workspace-v1-client-protocol.h"
#include <string.h>

struct PanelWindow {
    GtkApplication *app;
    GtkWindow      *win;
    GdkMonitor     *monitor;  // output this window is pinned to, NULL if unpinned

    GtkWidget *box_start;
    GtkWidget *box_center;
    GtkWidget *box_end;
    GtkWidget *box_main;

    ObwlEdge edge;
    int      size;
    bool     dock_mode;  // floating dock island vs full-width panel
    bool     autohide;  // slide off-screen, reveal on pointer at edge
    bool     hidden;
    bool     hovered;
    int      cur_margin;
    int      anim_from;
    int      anim_to;
    gint64   anim_start_us;
    guint    anim_tick_id;
    char     preset[32];
    int      panel_idx;

    guint    resize_idle_id;
    guint    hide_timer;
};

// panel.css lives in ~/.config/obwl, this is the fallback when it is missing
static const char PANEL_CSS_FALLBACK[] =
    "window.panel {"
    "  background-color: @theme_bg_color;"
    "  border-bottom: 1px solid alpha(@theme_fg_color, 0.10);"
    "  font-size: 13px;"
    "  color: @theme_fg_color;"
    "}"
    "window.panel.bottom { border-bottom: none; border-top: 1px solid alpha(@theme_fg_color, 0.10); }"
    "window.panel.left { border-bottom: none; border-right: 1px solid alpha(@theme_fg_color, 0.10); }"
    "window.panel.right { border-bottom: none; border-left: 1px solid alpha(@theme_fg_color, 0.10); }"
    "window.panel.dock, window.panel.dock.background, window.panel.dock.csd {"
    "  background: none; border: none; box-shadow: none;"
    "}"
    "window.panel.dock > .panel-main {"
    "  background-color: alpha(@theme_bg_color, 0.90);"
    "  border-radius: 18px;"
    "  border: 1px solid alpha(@theme_fg_color, 0.10);"
    "  box-shadow: 0 2px 8px rgba(0, 0, 0, 0.28);"
    "  margin: 4px;"
    "}"
    ".panel-box { padding: 0 4px; }"
    ".panel-module button {"
    "  background: none;"
    "  border: none;"
    "  border-radius: 6px;"
    "  padding: 3px 7px;"
    "  color: @theme_fg_color;"
    "  min-height: 0;"
    "  min-width: 0;"
    "}"
    ".panel-module button:hover { background-color: alpha(@theme_fg_color, 0.10); }"
    ".panel-module button:active { background-color: alpha(@theme_fg_color, 0.18); }"
    ".panel-clock { font-size: 13px; font-weight: 500; padding: 0 8px; }"
    ".panel-active-app { font-size: 13px; font-weight: 600; padding: 0 4px; }"
    ".panel-network, .panel-battery, .panel-volume { padding: 0 4px; border-radius: 6px; }"
    ".panel-network:hover, .panel-battery:hover, .panel-volume:hover {"
    "  background-color: alpha(@theme_fg_color, 0.10);"
    "}"
    ".panel-network label, .panel-battery label, .panel-volume label { font-size: 12px; }"
    ".battery-warning image { color: @warning_color; }"
    ".battery-critical image { color: @error_color; }"
    ".panel-workspaces { padding: 0 2px; }"
    ".panel-workspace-button {"
    "  border-radius: 4px; padding: 2px 7px; font-size: 12px;"
    "  min-height: 0; min-width: 0; opacity: 0.55;"
    "}"
    ".panel-workspace-button.active {"
    "  background-color: alpha(@theme_selected_bg_color, 0.22);"
    "  opacity: 1; font-weight: 600;"
    "}"
    ".panel-workspace-button:hover { background-color: alpha(@theme_fg_color, 0.08); opacity: 0.85; }"
    ".panel-window-list { padding: 0 2px; }"
    ".panel-window-button { border-radius: 6px; padding: 2px 10px; font-size: 12px; min-height: 0; }"
    ".panel-window-button.active { background-color: alpha(@theme_selected_bg_color, 0.18); font-weight: 500; }"
    "window.panel.dock .panel-taskbar-btn { border-radius: 12px; padding: 4px 6px; min-width: 0; }"
    "window.panel button.flat.panel-taskbar-btn.active { background-color: alpha(@theme_fg_color, 0.10); }"
    "window.panel button.flat.panel-taskbar-btn.running {"
    "  background-repeat: no-repeat; background-position: center bottom;"
    "  background-image: linear-gradient(alpha(@theme_fg_color, 0.55), alpha(@theme_fg_color, 0.55));"
    "  background-size: 8px 3px;"
    "}"
    "window.panel button.flat.panel-taskbar-btn.running.active {"
    "  background-image: linear-gradient(@theme_selected_bg_color, @theme_selected_bg_color);"
    "  background-size: 18px 3px;"
    "}"
    "window.panel.dock button.flat.panel-taskbar-btn.running,"
    "window.panel.dock button.flat.panel-taskbar-btn.running.active {"
    "  background-image: radial-gradient(circle, alpha(@theme_fg_color, 0.75) 2px, transparent 2.6px);"
    "  background-size: 6px 6px;"
    "}"
    "window.panel popover.background { background: none; border: none; box-shadow: none; }"
    "window.panel popover.background > contents,"
    "window.panel popover.background > arrow {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  border: 1px solid alpha(@theme_fg_color, 0.12);"
    "  box-shadow: none;"
    "}"
    ".panel-qs-btn { border-radius: 6px; padding: 3px 7px; }"
    ".panel-qs-btn:hover { background-color: alpha(@theme_fg_color, 0.10); }"

    ".panel-tray { padding: 0 2px; }"
    ".panel-tray-item { border-radius: 5px; padding: 2px 4px; }"
    ".panel-tray-item:hover { background-color: alpha(@theme_fg_color, 0.10); }"
    ".panel-tray-item image { color: @theme_fg_color; -gtk-icon-style: symbolic; }"
    ;

typedef struct {
    char      *mod_name;
    void     (*props_fn)(GtkWindow *, const char *);
    GtkWindow *parent_win;
    GtkWidget *popover;
} ModMenuCtx;

static void mod_menu_ctx_free(gpointer p) {
    ModMenuCtx *ctx = p;
    g_free(ctx->mod_name);
    g_free(ctx);
}

static void on_mod_props_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ModMenuCtx *ctx = data;
    // popdown can fire closed synchronously and free ctx under us
    void     (*fn)(GtkWindow *, const char *) = ctx->props_fn;
    char      *name = g_strdup(ctx->mod_name);
    GtkWindow *win  = ctx->parent_win;
    gtk_popover_popdown(GTK_POPOVER(ctx->popover));
    if (fn) fn(win, name);
    g_free(name);
}

static void on_module_right_click(GtkGestureClick *g, int n,
    double x, double y, gpointer user_data)
{
    (void)n; (void)user_data;
    GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    const char *mod_name = g_object_get_data(G_OBJECT(g), "mod-name");
    void (*props_fn)(GtkWindow *, const char *) =
        g_object_get_data(G_OBJECT(g), "mod-props");
    PanelWindow *p = g_object_get_data(G_OBJECT(g), "panel-win");
    if (!props_fn) return;
    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);

    ModMenuCtx *ctx = g_new0(ModMenuCtx, 1);
    ctx->mod_name   = g_strdup(mod_name);
    ctx->props_fn   = props_fn;
    ctx->parent_win = p->win;

    GtkWidget *popover = gtk_popover_new();
    ctx->popover = popover;
    g_object_set_data_full(G_OBJECT(popover), "ctx", ctx, mod_menu_ctx_free);
    g_signal_connect(popover, "closed", G_CALLBACK(gtk_widget_unparent), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(box, "module-context-menu");

    GtkWidget *btn = gtk_button_new_with_label("Properties...");
    gtk_widget_add_css_class(btn, "flat");
    g_signal_connect(btn, "clicked", G_CALLBACK(on_mod_props_clicked), ctx);
    gtk_box_append(GTK_BOX(box), btn);

    gtk_popover_set_child(GTK_POPOVER(popover), box);
    gtk_widget_set_parent(popover, widget);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover),
        &(GdkRectangle){(int)x, (int)y, 1, 1});
    gtk_popover_popup(GTK_POPOVER(popover));
}

// mod->destroy wants one arg but the destroy signal passes two
static void call_module_destroy(GtkWidget *widget, gpointer data) {
    void (*fn)(GtkWidget *) = data;
    fn(widget);
}

static void on_panel_rclick(GtkGestureClick *g, int n,
    double x, double y, gpointer d)
{
    (void)g; (void)n; (void)x; (void)y; (void)d;
    g_spawn_command_line_async("obwl-settings", NULL);
}

/* a negative margin pushes the surface past the screen edge so a strip stays
 * visible as the hot zone. revealing just restores the normal margin */
#define AUTOHIDE_PEEK_PX   1
#define AUTOHIDE_DELAY_MS  400
#define AUTOHIDE_NEAR_PX   10
#define AUTOHIDE_ANIM_US   180000

typedef struct {
    struct ext_workspace_handle_v1 *handle;
    char *name;
    bool  active;
} DockWs;

static GList                          *g_autohide_panels;
static GFileMonitor                   *g_views_mon;
static struct wl_display              *g_ws_disp;
static struct wl_registry             *g_ws_reg;
static struct ext_workspace_manager_v1 *g_ws_mgr;
static GSource                        *g_ws_src;
static GList                          *g_ws_list;
static char                            g_active_ws[128];

static void dock_update_autohide(PanelWindow *p);

static GtkLayerShellEdge layer_edge_for(ObwlEdge e) {
    switch (e) {
    case OBWL_EDGE_TOP:    return GTK_LAYER_SHELL_EDGE_TOP;
    case OBWL_EDGE_BOTTOM: return GTK_LAYER_SHELL_EDGE_BOTTOM;
    case OBWL_EDGE_LEFT:   return GTK_LAYER_SHELL_EDGE_LEFT;
    default:               return GTK_LAYER_SHELL_EDGE_RIGHT;
    }
}

static bool has_visible_popover(GtkWidget *w) {
    if (!w) return false;
    if (GTK_IS_POPOVER(w) && gtk_widget_get_visible(w)) return true;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c))
        if (has_visible_popover(c)) return true;
    return false;
}

static gboolean dock_anim_tick(GtkWidget *w, GdkFrameClock *clk, gpointer data) {
    (void)w;
    PanelWindow *p = data;
    gint64 now = gdk_frame_clock_get_frame_time(clk);
    if (!p->anim_start_us) p->anim_start_us = now;

    double t = (double)(now - p->anim_start_us) / AUTOHIDE_ANIM_US;
    if (t >= 1.0) t = 1.0;
    double inv = 1.0 - t;
    double ease = 1.0 - inv * inv * inv;
    double val = p->anim_from + (p->anim_to - p->anim_from) * ease;
    int m = (int)(val + (p->anim_to >= p->anim_from ? 0.5 : -0.5));
    if (m != p->cur_margin) {
        p->cur_margin = m;
        gtk_layer_set_margin(p->win, layer_edge_for(p->edge), m);
    }
    if (t >= 1.0) {
        p->anim_tick_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void dock_set_hidden(PanelWindow *p, bool hidden, bool animate) {
    if (p->hidden == hidden) return;
    p->hidden = hidden;

    // height for top/bottom panels and width for sides
    int extent = (p->edge == OBWL_EDGE_TOP || p->edge == OBWL_EDGE_BOTTOM)
        ? gtk_widget_get_height(GTK_WIDGET(p->win))
        : gtk_widget_get_width(GTK_WIDGET(p->win));
    if (extent <= 0) extent = p->size;

    int target = hidden ? -(extent - AUTOHIDE_PEEK_PX) : (p->dock_mode ? 4 : 0);
    if (p->anim_tick_id) {
        gtk_widget_remove_tick_callback(GTK_WIDGET(p->win), p->anim_tick_id);
        p->anim_tick_id = 0;
    }
    if (!animate || !gtk_widget_get_mapped(GTK_WIDGET(p->win)) || p->cur_margin == target) {
        p->cur_margin = target;
        gtk_layer_set_margin(p->win, layer_edge_for(p->edge), target);
        return;
    }
    p->anim_from = p->cur_margin;
    p->anim_to = target;
    p->anim_start_us = 0;
    p->anim_tick_id = gtk_widget_add_tick_callback(GTK_WIDGET(p->win), dock_anim_tick, p, NULL);
}

static bool dock_is_obstructed(PanelWindow *p) {
    GdkDisplay *disp = gtk_widget_get_display(GTK_WIDGET(p->win));
    GdkMonitor *mon = p->monitor;
    GdkMonitor *unref_mon = NULL;
    if (!mon) {
        GtkNative *nat = gtk_widget_get_native(GTK_WIDGET(p->win));
        GdkSurface *surf = nat ? gtk_native_get_surface(nat) : NULL;
        if (surf) mon = gdk_display_get_monitor_at_surface(disp, surf);
    }
    if (!mon) {
        GListModel *mons = gdk_display_get_monitors(disp);
        if (mons && g_list_model_get_n_items(mons) > 0)
            mon = unref_mon = g_list_model_get_item(mons, 0);
    }
    if (!mon) return false;

    GdkRectangle mg;
    gdk_monitor_get_geometry(mon, &mg);
    const char *mon_name = gdk_monitor_get_connector(mon);

    int ww = gtk_widget_get_width(GTK_WIDGET(p->win));
    int wh = gtk_widget_get_height(GTK_WIDGET(p->win));
    if (ww <= 0) ww = p->dock_mode ? mg.width / 2 : mg.width;
    if (wh <= 0) wh = p->size;

    int gap = p->dock_mode ? 4 : 0;
    int rx, ry, rw, rh;
    if (p->edge == OBWL_EDGE_BOTTOM || p->edge == OBWL_EDGE_TOP) {
        rx = p->dock_mode ? mg.x + (mg.width - ww) / 2 : mg.x;
        rw = p->dock_mode ? ww : mg.width;
        ry = (p->edge == OBWL_EDGE_BOTTOM) ? mg.y + mg.height - wh - gap : mg.y;
        rh = wh + gap;
    } else {
        ry = p->dock_mode ? mg.y + (mg.height - wh) / 2 : mg.y;
        rh = p->dock_mode ? wh : mg.height;
        rx = (p->edge == OBWL_EDGE_RIGHT) ? mg.x + mg.width - ww - gap : mg.x;
        rw = ww + gap;
    }
    rx -= AUTOHIDE_NEAR_PX;
    ry -= AUTOHIDE_NEAR_PX;
    rw += 2 * AUTOHIDE_NEAR_PX;
    rh += 2 * AUTOHIDE_NEAR_PX;

    char *path = g_build_filename(g_get_user_runtime_dir(), "obwl-views", NULL);
    char *txt = NULL;
    bool hit = false;
    if (g_file_get_contents(path, &txt, NULL, NULL)) {
        char **lines = g_strsplit(txt, "\n", -1);
        for (int i = 0; lines[i]; i++) {
            int vx, vy, vw, vh, vmax;
            char vout[64] = "", vws[128] = "";
            if (sscanf(lines[i], "%d %d %d %d %d %63s\t%127[^\n]",
                    &vx, &vy, &vw, &vh, &vmax, vout, vws) >= 6) {
                if (g_active_ws[0] && vws[0] && strcmp(vws, "*") != 0
                        && strcmp(vws, g_active_ws) != 0)
                    continue;
                if (vmax && (!mon_name || strcmp(vout, "-") == 0 || strcmp(vout, mon_name) == 0)) {
                    hit = true;
                    break;
                }
                if (vx < rx + rw && vx + vw > rx && vy < ry + rh && vy + vh > ry) {
                    hit = true;
                    break;
                }
            }
        }
        g_strfreev(lines);
        g_free(txt);
    }
    g_free(path);
    if (unref_mon) g_object_unref(unref_mon);
    return hit;
}

static gboolean dock_hide_timeout(gpointer data) {
    PanelWindow *p = data;
    p->hide_timer = 0;
    if (!p->autohide || p->hovered || !dock_is_obstructed(p)) return G_SOURCE_REMOVE;
    if (has_visible_popover(p->box_main)) {
        p->hide_timer = g_timeout_add(AUTOHIDE_DELAY_MS, dock_hide_timeout, p);
        return G_SOURCE_REMOVE;
    }
    dock_set_hidden(p, true, true);
    return G_SOURCE_REMOVE;
}

static void dock_update_autohide(PanelWindow *p) {
    if (!p->autohide) return;
    if (p->hovered || !dock_is_obstructed(p)) {
        if (p->hide_timer) { g_source_remove(p->hide_timer); p->hide_timer = 0; }
        dock_set_hidden(p, false, true);
    } else if (!p->hidden && !p->hide_timer) {
        p->hide_timer = g_timeout_add(AUTOHIDE_DELAY_MS, dock_hide_timeout, p);
    }
}

static void dock_refresh_all(void) {
    for (GList *l = g_autohide_panels; l; l = l->next)
        dock_update_autohide(l->data);
}

static void on_views_changed(GFileMonitor *m, GFile *f, GFile *other,
    GFileMonitorEvent ev, gpointer data)
{
    (void)m; (void)f; (void)other; (void)ev; (void)data;
    dock_refresh_all();
}

static void dws_id(void *d, struct ext_workspace_handle_v1 *h, const char *s) { (void)d;(void)h;(void)s; }
static void dws_coords(void *d, struct ext_workspace_handle_v1 *h, struct wl_array *a) { (void)d;(void)h;(void)a; }
static void dws_caps(void *d, struct ext_workspace_handle_v1 *h, uint32_t c) { (void)d;(void)h;(void)c; }

static void dws_name(void *d, struct ext_workspace_handle_v1 *h, const char *s) {
    (void)h;
    DockWs *w = d;
    g_free(w->name);
    w->name = g_strdup(s);
}

static void dws_state(void *d, struct ext_workspace_handle_v1 *h, uint32_t state) {
    (void)h;
    ((DockWs*)d)->active = (state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0;
}

static void dws_removed(void *d, struct ext_workspace_handle_v1 *h) {
    DockWs *w = d;
    g_ws_list = g_list_remove(g_ws_list, w);
    ext_workspace_handle_v1_destroy(h);
    g_free(w->name);
    g_free(w);
}

static const struct ext_workspace_handle_v1_listener dws_listener = {
    .id = dws_id, .name = dws_name, .coordinates = dws_coords,
    .state = dws_state, .capabilities = dws_caps, .removed = dws_removed,
};

static void dws_grp_caps(void *d, struct ext_workspace_group_handle_v1 *g, uint32_t c) { (void)d;(void)g;(void)c; }
static void dws_grp_out(void *d, struct ext_workspace_group_handle_v1 *g, struct wl_output *o) { (void)d;(void)g;(void)o; }
static void dws_grp_ws(void *d, struct ext_workspace_group_handle_v1 *g, struct ext_workspace_handle_v1 *w) { (void)d;(void)g;(void)w; }
static void dws_grp_removed(void *d, struct ext_workspace_group_handle_v1 *g) {
    (void)d;
    ext_workspace_group_handle_v1_destroy(g);
}

static const struct ext_workspace_group_handle_v1_listener dws_grp_listener = {
    .capabilities = dws_grp_caps, .output_enter = dws_grp_out, .output_leave = dws_grp_out,
    .workspace_enter = dws_grp_ws, .workspace_leave = dws_grp_ws, .removed = dws_grp_removed,
};

static void dws_mgr_group(void *d, struct ext_workspace_manager_v1 *m, struct ext_workspace_group_handle_v1 *g) {
    (void)d; (void)m;
    ext_workspace_group_handle_v1_add_listener(g, &dws_grp_listener, NULL);
}

static void dws_mgr_ws(void *d, struct ext_workspace_manager_v1 *m, struct ext_workspace_handle_v1 *h) {
    (void)d; (void)m;
    DockWs *w = g_new0(DockWs, 1);
    w->handle = h;
    g_ws_list = g_list_append(g_ws_list, w);
    ext_workspace_handle_v1_add_listener(h, &dws_listener, w);
}

static void dws_mgr_done(void *d, struct ext_workspace_manager_v1 *m) {
    (void)d; (void)m;
    const char *act = "";
    for (GList *l = g_ws_list; l; l = l->next) {
        DockWs *w = l->data;
        if (w->active && w->name) { act = w->name; break; }
    }
    if (strcmp(g_active_ws, act) != 0) {
        snprintf(g_active_ws, sizeof(g_active_ws), "%s", act);
        dock_refresh_all();
    }
}

static void dws_mgr_finished(void *d, struct ext_workspace_manager_v1 *m) { (void)d;(void)m; }

static const struct ext_workspace_manager_v1_listener dws_mgr_listener = {
    .workspace_group = dws_mgr_group, .workspace = dws_mgr_ws,
    .done = dws_mgr_done, .finished = dws_mgr_finished,
};

static void dws_reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)d;
    if (strcmp(iface, ext_workspace_manager_v1_interface.name) == 0 && !g_ws_mgr) {
        g_ws_mgr = wl_registry_bind(r, name, &ext_workspace_manager_v1_interface, MIN(ver, 1u));
        ext_workspace_manager_v1_add_listener(g_ws_mgr, &dws_mgr_listener, NULL);
    }
}

static void dws_reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d;(void)r;(void)name; }
static const struct wl_registry_listener dws_reg_listener = { .global = dws_reg_global, .global_remove = dws_reg_remove };

typedef struct { GSource base; gpointer fd_tag; } DockWlSrc;
static gboolean dock_wl_prep(GSource *s, gint *to) { (void)s; *to = -1; return FALSE; }
static gboolean dock_wl_check(GSource *s) {
    return (g_source_query_unix_fd(s, ((DockWlSrc*)s)->fd_tag) & (G_IO_IN | G_IO_ERR)) != 0;
}
static gboolean dock_wl_disp(GSource *s, GSourceFunc cb, gpointer d) {
    (void)s; (void)cb; (void)d;
    if (g_ws_disp) { wl_display_dispatch_pending(g_ws_disp); wl_display_flush(g_ws_disp); }
    return G_SOURCE_CONTINUE;
}
static GSourceFuncs dock_wl_funcs = { .prepare = dock_wl_prep, .check = dock_wl_check, .dispatch = dock_wl_disp };

static void dock_watchers_start(void) {
    if (!g_views_mon) {
        char *path = g_build_filename(g_get_user_runtime_dir(), "obwl-views", NULL);
        GFile *f = g_file_new_for_path(path);
        g_views_mon = g_file_monitor_file(f, G_FILE_MONITOR_NONE, NULL, NULL);
        if (g_views_mon)
            g_signal_connect(g_views_mon, "changed", G_CALLBACK(on_views_changed), NULL);
        g_object_unref(f);
        g_free(path);
    }
    if (!g_ws_src) {
        GdkDisplay *gd = gdk_display_get_default();
        if (gd && GDK_IS_WAYLAND_DISPLAY(gd)) {
            g_ws_disp = gdk_wayland_display_get_wl_display(gd);
            g_ws_reg = wl_display_get_registry(g_ws_disp);
            wl_registry_add_listener(g_ws_reg, &dws_reg_listener, NULL);
            wl_display_flush(g_ws_disp);
            DockWlSrc *src = (DockWlSrc*)g_source_new(&dock_wl_funcs, sizeof(DockWlSrc));
            src->fd_tag = g_source_add_unix_fd(&src->base, wl_display_get_fd(g_ws_disp), G_IO_IN | G_IO_ERR);
            g_source_set_priority(&src->base, G_PRIORITY_DEFAULT);
            g_source_attach(&src->base, NULL);
            g_ws_src = &src->base;
        }
    }
}

static void dock_watchers_stop(void) {
    if (g_views_mon) { g_object_unref(g_views_mon); g_views_mon = NULL; }
    if (g_ws_src) { g_source_destroy(g_ws_src); g_source_unref(g_ws_src); g_ws_src = NULL; }
    if (g_ws_mgr) { ext_workspace_manager_v1_stop(g_ws_mgr); g_ws_mgr = NULL; }
    if (g_ws_reg) { wl_registry_destroy(g_ws_reg); g_ws_reg = NULL; }
    for (GList *l = g_ws_list; l; l = l->next) {
        DockWs *w = l->data;
        ext_workspace_handle_v1_destroy(w->handle);
        g_free(w->name);
        g_free(w);
    }
    g_list_free(g_ws_list);
    g_ws_list = NULL;
    g_active_ws[0] = '\0';
}

static void on_dock_pointer_enter(GtkEventControllerMotion *ctrl,
    double x, double y, gpointer data)
{
    (void)ctrl; (void)x; (void)y;
    PanelWindow *p = data;
    p->hovered = true;
    dock_update_autohide(p);
}

static void on_dock_pointer_leave(GtkEventControllerMotion *ctrl, gpointer data) {
    (void)ctrl;
    PanelWindow *p = data;
    p->hovered = false;
    dock_update_autohide(p);
}

static void apply_layer_geometry(PanelWindow *p) {
    // tall bars scale their status icons up in panel.css
    if (p->size >= 44 && !p->dock_mode) gtk_widget_add_css_class(GTK_WIDGET(p->win), "tall");
    else gtk_widget_remove_css_class(GTK_WIDGET(p->win), "tall");
    layer_window_set_edge(p->win, p->edge, p->size);

    if (!p->dock_mode) {
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_TOP, 0);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_LEFT, 0);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_RIGHT, 0);
        return;
    }

    switch (p->edge) {
    case OBWL_EDGE_TOP:
    case OBWL_EDGE_BOTTOM:
        gtk_layer_set_anchor(p->win, GTK_LAYER_SHELL_EDGE_LEFT,  false);
        gtk_layer_set_anchor(p->win, GTK_LAYER_SHELL_EDGE_RIGHT, false);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_TOP,    4);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_BOTTOM, 4);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_LEFT,  32);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_RIGHT, 32);
        break;
    case OBWL_EDGE_LEFT:
    case OBWL_EDGE_RIGHT:
        gtk_layer_set_anchor(p->win, GTK_LAYER_SHELL_EDGE_TOP,    false);
        gtk_layer_set_anchor(p->win, GTK_LAYER_SHELL_EDGE_BOTTOM, false);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_LEFT,   4);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_RIGHT,  4);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_TOP,   32);
        gtk_layer_set_margin(p->win, GTK_LAYER_SHELL_EDGE_BOTTOM, 32);
        break;
    }
}

static void load_css(GtkWindow *win) {
    GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(win));

    const char *css_path = config_path("panel.css");
    GtkCssProvider *css = gtk_css_provider_new();

    if (g_file_test(css_path, G_FILE_TEST_EXISTS)) {
        GFile *f = g_file_new_for_path(css_path);
        gtk_css_provider_load_from_file(css, f);
        g_object_unref(f);
    } else {
        log_debug("panel.css missing, using fallback");
        gtk_css_provider_load_from_string(css, PANEL_CSS_FALLBACK);
    }

    // app-level vars resolve because the GTK theme loads at THEME priority
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

/* panel.css hardcodes px on each child class so a parent font-size never
 * cascades. this re-declares them at APPLICATION+1 so font_size wins. kept
 * file-scope so reload updates it in place instead of stacking providers */
static void apply_font_size(GtkWindow *win, int font_size) {
    static GtkCssProvider *font_override = NULL;

    if (font_size < 8)  font_size = 8;   // clamp to a sane range so a bad
    if (font_size > 28) font_size = 28;  // config value cannot break the panel

    GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(win));

    if (!font_override) {
        font_override = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(display,
            GTK_STYLE_PROVIDER(font_override),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    }

    // panel.css keeps secondary classes 1px under the main size
    int sub = font_size - 1;
    char *css = g_strdup_printf(
        "window.panel { font-size: %dpx; }"
        ".panel-clock, .panel-active-app,"
        ".panel-network label, .panel-battery label, .panel-volume label { font-size: %dpx; }"
        ".panel-window-button, .panel-workspace-button { font-size: %dpx; }",
        font_size, font_size, sub);
    gtk_css_provider_load_from_string(font_override, css);
    g_free(css);
}

static void populate_section(PanelWindow *p, GtkWidget *box,
    toml_array_t *module_names, toml_table_t *modules_cfg,
    GtkOrientation orient)
{
    if (!module_names) return;

    int n = toml_array_nelem(module_names);
    for (int i = 0; i < n; i++) {
        toml_datum_t d = toml_string_at(module_names, i);
        if (!d.ok) {
            toml_array_t *sub = toml_array_at(module_names, i);
            if (!sub) continue;
            GtkWidget *group = gtk_box_new(orient, 0);
            gtk_widget_add_css_class(group, "panel-group");
            gtk_widget_set_valign(group, GTK_ALIGN_CENTER);
            populate_section(p, group, sub, modules_cfg, orient);
            gtk_box_append(GTK_BOX(box), group);
            continue;
        }

        const ObwlModule *mod = module_find(d.u.s);
        if (!mod) {
            log_warn("unknown panel module: %s", d.u.s);
            free(d.u.s);
            continue;
        }

        toml_table_t *opts = modules_cfg
            ? toml_table_in(modules_cfg, d.u.s)
            : NULL;

        GtkWidget *widget = mod->build(orient, opts);
        if (widget) {
            gtk_widget_add_css_class(widget, "panel-module");
            if (orient == GTK_ORIENTATION_HORIZONTAL)
                gtk_widget_set_valign(widget, GTK_ALIGN_CENTER);
            else
                gtk_widget_set_halign(widget, GTK_ALIGN_CENTER);

            if (mod->destroy)
                g_signal_connect(widget, "destroy",
                    G_CALLBACK(call_module_destroy),
                    (gpointer)mod->destroy);

            GtkGesture *rc = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rc),
                GDK_BUTTON_SECONDARY);
            g_object_set_data_full(G_OBJECT(rc), "mod-name",
                g_strdup(d.u.s), g_free);
            g_object_set_data(G_OBJECT(rc), "mod-props",
                (gpointer)(mod->properties));
            g_object_set_data(G_OBJECT(rc), "panel-win", p);
            g_signal_connect(rc, "pressed",
                G_CALLBACK(on_module_right_click), NULL);
            gtk_widget_add_controller(widget, GTK_EVENT_CONTROLLER(rc));

            gtk_box_append(GTK_BOX(box), widget);
        }

        free(d.u.s);
    }
}

static void clear_box(GtkWidget *box) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box)) != NULL) {
        gtk_box_remove(GTK_BOX(box), child);
    }
}

static gboolean apply_content_resize(gpointer data) {
    PanelWindow *p = data;
    p->resize_idle_id = 0;

    if (!p->dock_mode)
        return G_SOURCE_REMOVE;

    if (!p->box_main || !gtk_widget_get_mapped(GTK_WIDGET(p->win)))
        return G_SOURCE_REMOVE;

    /* GtkWindow resolves the final size as MAX(size_request, default) so a
     * smaller request alone can never shrink the dock. clear the default */
    gtk_window_set_default_size(p->win, -1, -1);

    int min = 0, nat = 0;
    if (p->edge == OBWL_EDGE_TOP || p->edge == OBWL_EDGE_BOTTOM) {
        gtk_widget_measure(p->box_main, GTK_ORIENTATION_HORIZONTAL, p->size,
            &min, &nat, NULL, NULL);
        gtk_widget_set_size_request(GTK_WIDGET(p->win), MAX(min, nat), p->size);
    } else {
        gtk_widget_measure(p->box_main, GTK_ORIENTATION_VERTICAL, p->size,
            &min, &nat, NULL, NULL);
        gtk_widget_set_size_request(GTK_WIDGET(p->win), p->size, MAX(min, nat));
    }

    gtk_widget_queue_resize(GTK_WIDGET(p->win));
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(p->win));
    if (surf)
        gdk_surface_request_layout(surf);
    dock_update_autohide(p);

    return G_SOURCE_REMOVE;
}

// 0 until the child sits inside a panel
int panel_window_thickness(GtkWidget *child) {
    GtkWidget *win = gtk_widget_get_ancestor(child, GTK_TYPE_WINDOW);
    PanelWindow *p = win ? g_object_get_data(G_OBJECT(win), "panel-window") : NULL;
    return p ? p->size - (p->dock_mode ? 8 : 0) : 0;
}

// largest standard icon size that fits the panel minus padding
int panel_icon_size(GtkWidget *child, int want) {
    static const int sizes[] = {48, 32, 24, 22, 16};
    GtkWidget *win = gtk_widget_get_ancestor(child, GTK_TYPE_WINDOW);
    PanelWindow *p = win ? g_object_get_data(G_OBJECT(win), "panel-window") : NULL;
    int fit = panel_window_thickness(child) - (p && p->dock_mode ? 10 : 16);
    if (fit <= 0) return sizes[4];
    for (int i = 0; want > fit && i < 5; i++)
        want = sizes[i];
    return want;
}

static void on_icon_map(GtkWidget *image) {
    gtk_image_set_pixel_size(GTK_IMAGE(image), panel_icon_size(image, 48));
}

// size a module icon to match the taskbar once it sits in a panel
void panel_icon_fit(GtkWidget *image) {
    g_signal_connect(image, "map", G_CALLBACK(on_icon_map), NULL);
}

// asks org.obwl.<name> to open next to the clicked widget on this panel edge
void panel_popup_toggle(GtkWidget *from, const char *name, bool centered) {
    static const char *edges[] = {"top", "bottom", "left", "right"};
    GtkWidget *win = gtk_widget_get_ancestor(from, GTK_TYPE_WINDOW);
    PanelWindow *p = win ? g_object_get_data(G_OBJECT(win), "panel-window") : NULL;
    if (!p) return;

    int pos = -1;
    graphene_point_t pt;
    bool horiz = p->edge == OBWL_EDGE_TOP || p->edge == OBWL_EDGE_BOTTOM;
    if (centered && gtk_widget_compute_point(from, win, &GRAPHENE_POINT_INIT(
            gtk_widget_get_width(from) / 2.0f, gtk_widget_get_height(from) / 2.0f), &pt))
        pos = (int)(horiz ? pt.x : pt.y);

    char *dest = g_strdup_printf("org.obwl.%s", name);
    char *path = g_strdup_printf("/org/obwl/%s", name);
    ipc_call(dest, path, dest, "ToggleAt", g_variant_new("(si)", edges[p->edge], pos));
    g_free(dest);
    g_free(path);
}

void panel_window_queue_content_resize(GtkWidget *child) {
    GtkWidget *win = gtk_widget_get_ancestor(child, GTK_TYPE_WINDOW);
    if (!win)
        return;

    PanelWindow *p = g_object_get_data(G_OBJECT(win), "panel-window");
    if (!p || !p->dock_mode)
        return;

    /* HIGH_IDLE runs before the frame clock so the resize lands in the same
     * frame. plain g_idle_add runs after and waits for the next wakeup */
    if (!p->resize_idle_id)
        p->resize_idle_id = g_idle_add_full(G_PRIORITY_HIGH_IDLE,
            apply_content_resize, p, NULL);
}

static void build_layout(PanelWindow *p, toml_table_t *cfg, toml_table_t *panel_cfg) {
    clear_box(p->box_start);
    clear_box(p->box_center);
    clear_box(p->box_end);

    GtkOrientation orient = (p->edge == OBWL_EDGE_LEFT || p->edge == OBWL_EDGE_RIGHT)
        ? GTK_ORIENTATION_VERTICAL
        : GTK_ORIENTATION_HORIZONTAL;

    // per-panel custom lists take precedence over shared [layout.custom]
    toml_table_t *layouts = config_table(cfg, "layout");
    toml_table_t *layout = NULL;
    if (strcmp(p->preset, "custom") == 0 && panel_cfg
            && (toml_array_in(panel_cfg, "start") || toml_array_in(panel_cfg, "center")
                || toml_array_in(panel_cfg, "end")))
        layout = panel_cfg;
    else
        layout = layouts ? toml_table_in(layouts, p->preset) : NULL;

    if (!layout) {
        log_warn("preset '%s' not found in panel.toml, falling back to mac", p->preset);
        layout = layouts ? toml_table_in(layouts, "mac") : NULL;
    }

    toml_table_t *modules_cfg = config_table(cfg, "modules");

    if (layout) {
        populate_section(p, p->box_start,  toml_array_in(layout, "start"),  modules_cfg, orient);
        populate_section(p, p->box_center, toml_array_in(layout, "center"), modules_cfg, orient);
        populate_section(p, p->box_end,    toml_array_in(layout, "end"),    modules_cfg, orient);
    }
    // an empty section still pads which leaves a dock lopsided or too wide
    GtkWidget *boxes[] = {p->box_start, p->box_center, p->box_end};
    for (int i = 0; i < 3; i++)
        gtk_widget_set_visible(boxes[i], gtk_widget_get_first_child(boxes[i]) != NULL);
}

PanelWindow *panel_window_new(GtkApplication *app, int panel_idx, GdkMonitor *monitor) {
    PanelWindow *p = g_new0(PanelWindow, 1);
    p->app = app;
    p->monitor = monitor;

    const char *cfg_file = config_path("panel.toml");
    toml_table_t *cfg = config_load(cfg_file);

    // [[panels]] array wins, legacy [panel] is the fallback
    toml_table_t *panel_cfg = NULL;
    toml_array_t *panels_arr = config_array(cfg, "panels");
    if (panels_arr && panel_idx >= 0 && panel_idx < toml_array_nelem(panels_arr)) {
        panel_cfg = toml_table_at(panels_arr, panel_idx);
    } else {
        panel_cfg = config_table(cfg, "panel");
    }

    p->panel_idx = panel_idx;
    p->edge      = layer_edge_from_str(config_str(panel_cfg, "edge", "top"));
    p->size      = (int)config_int(panel_cfg, "size", 32);
    p->dock_mode = strcmp(config_str(panel_cfg, "mode", "panel"), "dock") == 0;
    p->autohide  = config_bool(panel_cfg, "autohide", false);
    snprintf(p->preset, sizeof(p->preset), "%s",
        config_str(panel_cfg, "preset", "mac"));

    p->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(p->win, "obwl-panel");
    g_object_set_data(G_OBJECT(p->win), "panel-window", p);
    gtk_widget_add_css_class(GTK_WIDGET(p->win), "panel");

    const char *edge_class[] = {"top", "bottom", "left", "right"};
    gtk_widget_add_css_class(GTK_WIDGET(p->win), edge_class[p->edge]);
    if (p->dock_mode)
        gtk_widget_add_css_class(GTK_WIDGET(p->win), "dock");

    load_css(p->win);
    apply_font_size(p->win, (int)config_int(cfg, "font_size", 13));

    gtk_layer_init_for_window(p->win);
    gtk_layer_set_layer(p->win, GTK_LAYER_SHELL_LAYER_TOP);
    gtk_layer_set_namespace(p->win, "obwl-panel");
    // pin before present, layer-shell wants the monitor set pre-map
    if (monitor)
        gtk_layer_set_monitor(p->win, monitor);
    if (p->autohide)
        gtk_layer_set_exclusive_zone(p->win, 0);
    else
        gtk_layer_auto_exclusive_zone_enable(p->win);
    apply_layer_geometry(p);
    p->cur_margin = p->dock_mode ? 4 : 0;
    gtk_layer_set_keyboard_mode(p->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);

    // controller stays attached so reload can toggle autohide in place
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_dock_pointer_enter), p);
    g_signal_connect(motion, "leave", G_CALLBACK(on_dock_pointer_leave), p);
    gtk_widget_add_controller(GTK_WIDGET(p->win), motion);

    // center box defaults to horizontal so sides need it set explicitly
    GtkOrientation orient = (p->edge == OBWL_EDGE_LEFT || p->edge == OBWL_EDGE_RIGHT)
        ? GTK_ORIENTATION_VERTICAL
        : GTK_ORIENTATION_HORIZONTAL;

    p->box_main = gtk_center_box_new();
    gtk_widget_add_css_class(p->box_main, "panel-main");
    gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_main), orient);
    p->box_start  = gtk_box_new(orient, 4);
    p->box_center = gtk_box_new(orient, 4);
    p->box_end    = gtk_box_new(orient, 4);

    gtk_widget_add_css_class(p->box_start,  "panel-box");
    gtk_widget_add_css_class(p->box_center, "panel-box");
    gtk_widget_add_css_class(p->box_end,    "panel-box");

    gtk_center_box_set_start_widget( GTK_CENTER_BOX(p->box_main), p->box_start);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(p->box_main), p->box_center);
    gtk_center_box_set_end_widget(   GTK_CENTER_BOX(p->box_main), p->box_end);

    gtk_window_set_child(p->win, p->box_main);

    // right click opens settings
    GtkGesture *rclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclick), GDK_BUTTON_SECONDARY);
    g_signal_connect(rclick, "pressed", G_CALLBACK(on_panel_rclick), NULL);
    gtk_widget_add_controller(GTK_WIDGET(p->win), GTK_EVENT_CONTROLLER(rclick));

    build_layout(p, cfg, panel_cfg);
    config_free(cfg);

    gtk_window_present(p->win);
    panel_window_queue_content_resize(GTK_WIDGET(p->win));

    if (p->autohide) {
        g_autohide_panels = g_list_append(g_autohide_panels, p);
        dock_watchers_start();
        dock_update_autohide(p);
    }

    log_info("panel started on edge=%d size=%d preset=%s%s",
        p->edge, p->size, p->preset, p->autohide ? " autohide" : "");

    return p;
}

void panel_window_reload(PanelWindow *p) {
    const char *cfg_file = config_path("panel.toml");
    toml_table_t *cfg = config_load(cfg_file);

    toml_table_t *panel_cfg = NULL;
    toml_array_t *panels_arr = config_array(cfg, "panels");
    if (panels_arr && p->panel_idx >= 0 && p->panel_idx < toml_array_nelem(panels_arr))
        panel_cfg = toml_table_at(panels_arr, p->panel_idx);
    else
        panel_cfg = config_table(cfg, "panel");

    ObwlEdge new_edge    = layer_edge_from_str(config_str(panel_cfg, "edge", "top"));
    int      new_size    = (int)config_int(panel_cfg, "size", 32);
    bool     new_dock    = strcmp(config_str(panel_cfg, "mode", "panel"), "dock") == 0;
    bool     new_autohide = config_bool(panel_cfg, "autohide", false);
    const char *new_preset = config_str(panel_cfg, "preset", "mac");

    if (new_autohide != p->autohide) {
        p->autohide = new_autohide;
        if (p->autohide) {
            gtk_layer_set_exclusive_zone(p->win, 0);
            if (!g_list_find(g_autohide_panels, p))
                g_autohide_panels = g_list_append(g_autohide_panels, p);
            dock_watchers_start();
            dock_update_autohide(p);
        } else {
            g_autohide_panels = g_list_remove(g_autohide_panels, p);
            if (!g_autohide_panels) dock_watchers_stop();
            if (p->hide_timer) { g_source_remove(p->hide_timer); p->hide_timer = 0; }
            dock_set_hidden(p, false, true);
            gtk_layer_auto_exclusive_zone_enable(p->win);
        }
    }

    if (new_edge != p->edge || new_size != p->size || new_dock != p->dock_mode) {
        p->edge      = new_edge;
        p->size      = new_size;
        p->dock_mode = new_dock;
        if (p->anim_tick_id) {
            gtk_widget_remove_tick_callback(GTK_WIDGET(p->win), p->anim_tick_id);
            p->anim_tick_id = 0;
        }
        p->hidden = false;
        apply_layer_geometry(p);
        p->cur_margin = p->dock_mode ? 4 : 0;

        // inner boxes flip horizontal to vertical on side panels
        GtkOrientation new_orient =
            (p->edge == OBWL_EDGE_LEFT || p->edge == OBWL_EDGE_RIGHT)
                ? GTK_ORIENTATION_VERTICAL
                : GTK_ORIENTATION_HORIZONTAL;

        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_main),   new_orient);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_start),  new_orient);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_center), new_orient);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_end),    new_orient);

        const char *edge_classes[] = {"top", "bottom", "left", "right"};
        for (int i = 0; i < 4; i++)
            gtk_widget_remove_css_class(GTK_WIDGET(p->win), edge_classes[i]);
        gtk_widget_add_css_class(GTK_WIDGET(p->win), edge_classes[p->edge]);

        if (p->dock_mode)
            gtk_widget_add_css_class(GTK_WIDGET(p->win), "dock");
        else
            gtk_widget_remove_css_class(GTK_WIDGET(p->win), "dock");
    }

    snprintf(p->preset, sizeof(p->preset), "%s", new_preset);

    apply_font_size(p->win, (int)config_int(cfg, "font_size", 13));

    build_layout(p, cfg, panel_cfg);
    config_free(cfg);
    panel_window_queue_content_resize(GTK_WIDGET(p->win));
    dock_update_autohide(p);

    log_info("panel reloaded");
}

void panel_window_free(PanelWindow *p) {
    g_autohide_panels = g_list_remove(g_autohide_panels, p);
    if (!g_autohide_panels) dock_watchers_stop();
    if (p->anim_tick_id)
        gtk_widget_remove_tick_callback(GTK_WIDGET(p->win), p->anim_tick_id);
    if (p->resize_idle_id)
        g_source_remove(p->resize_idle_id);
    if (p->hide_timer)
        g_source_remove(p->hide_timer);
    gtk_window_destroy(p->win);
    g_free(p);
}

/* the items-changed callback mutates the array main.c owns so keep a
 * file-scope pointer. one primary instance means one panel set */
static GtkApplication *g_panel_app = NULL;
static GPtrArray      *g_panel_arr = NULL;

// idx -1 encodes the single legacy panel
static int panels_configured_count(void) {
    const char *cfg_file = config_path("panel.toml");
    toml_table_t *cfg = config_load(cfg_file);
    toml_array_t *panels_arr = config_array(cfg, "panels");
    int n = panels_arr ? toml_array_nelem(panels_arr) : 0;
    config_free(cfg);
    return n;
}

static void panels_create_for_monitor(GtkApplication *app, GdkMonitor *monitor) {
    int n = panels_configured_count();
    if (n > 0) {
        for (int i = 0; i < n; i++)
            g_ptr_array_add(g_panel_arr, panel_window_new(app, i, monitor));
    } else {
        g_ptr_array_add(g_panel_arr, panel_window_new(app, -1, monitor));
    }
}

// GTK4 4.12+ dropped monitor-added/removed so watch items-changed instead
static void on_monitors_changed(GListModel *monitors,
    guint pos, guint removed, guint added, gpointer data)
{
    (void)pos; (void)data;

    if (removed > 0) {
        guint i = 0;
        while (i < g_panel_arr->len) {
            PanelWindow *p = g_ptr_array_index(g_panel_arr, i);
            bool still_here = false;
            guint nm = g_list_model_get_n_items(monitors);
            for (guint j = 0; j < nm; j++) {
                GdkMonitor *m = GDK_MONITOR(g_list_model_get_item(monitors, j));
                if (m == p->monitor) still_here = true;
                g_object_unref(m);
            }
            if (!still_here) {
                panel_window_free(p);
                g_ptr_array_remove_index(g_panel_arr, i);  // does not advance i
            } else {
                i++;
            }
        }
    }

    for (guint i = pos; i < pos + added; i++) {
        GdkMonitor *mon = GDK_MONITOR(g_list_model_get_item(monitors, i));
        panels_create_for_monitor(g_panel_app, mon);
        g_object_unref(mon);
    }
}

// build the [[panels]] set on every monitor
GPtrArray *panels_create_all(GtkApplication *app) {
    g_panel_app = app;
    g_panel_arr = g_ptr_array_new();

    GdkDisplay *display = gdk_display_get_default();
    GListModel *monitors = gdk_display_get_monitors(display);

    guint n = g_list_model_get_n_items(monitors);
    for (guint i = 0; i < n; i++) {
        GdkMonitor *mon = GDK_MONITOR(g_list_model_get_item(monitors, i));
        panels_create_for_monitor(app, mon);
        g_object_unref(mon);
    }

    g_signal_connect(monitors, "items-changed", G_CALLBACK(on_monitors_changed), NULL);

    log_info("created %u panel(s) across %u monitor(s)", g_panel_arr->len, n);
    return g_panel_arr;
}

void panels_reload_all(GPtrArray *panels) {
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    guint n_mon = g_list_model_get_n_items(monitors);
    if ((guint)MAX(panels_configured_count(), 1) * n_mon != panels->len) {
        for (guint i = 0; i < panels->len; i++)
            panel_window_free(g_ptr_array_index(panels, i));
        g_ptr_array_set_size(panels, 0);
        for (guint i = 0; i < n_mon; i++) {
            GdkMonitor *mon = g_list_model_get_item(monitors, i);
            panels_create_for_monitor(g_panel_app, mon);
            g_object_unref(mon);
        }
        return;
    }
    for (guint i = 0; i < panels->len; i++)
        panel_window_reload(g_ptr_array_index(panels, i));
}
