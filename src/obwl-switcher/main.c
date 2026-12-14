#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gdk/wayland/gdkwayland.h>
#include <glib-unix.h>
#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <stdlib.h>

#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "ext-workspace-v1-client-protocol.h"
#include "../common/log.h"
#include "../common/ipc.h"

/* obwl-switcher: alt+tab overlay on wlr-foreign-toplevel-management.
 * labwc binds A-Tab to obwl-switcher-toggle which calls Toggle() here */

#define ICON_SIZE 48
#define CARD_GAP  4

typedef struct {
    char    *title;
    char    *app_id;
    bool     active;
    bool     minimized;
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char    *pending_title;
    char    *pending_app_id;
    bool     pending_active;
    bool     pending_minimized;
    GtkWidget *card;
    GtkWidget *icon_img;
    GtkWidget *title_lbl;
    char      *ws;  // workspace it was last focused on or NULL until then
} WinEntry;

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    GtkWidget      *cards_box;  // horizontal row of window cards
    GtkWidget      *title_lbl;  // selected window title shown below cards
    bool            visible;
    int             selected;

    struct wl_display                       *display;
    struct wl_registry                      *registry;
    struct zwlr_foreign_toplevel_manager_v1 *mgr;
    struct wl_seat                          *seat;

    GPtrArray *windows;
    bool needs_rebuild;
} SwitcherState;

static SwitcherState *g_sw = NULL;


static void win_entry_free(gpointer p) {
    WinEntry *e = p;
    g_free(e->title);
    g_free(e->app_id);
    g_free(e->pending_title);
    g_free(e->pending_app_id);
    g_free(e->ws);
    if (e->handle)
        zwlr_foreign_toplevel_handle_v1_destroy(e->handle);
    g_free(e);
}


static const char SWITCHER_CSS[] =
    // some themes frame every window but these are bare canvases
    "window.obwl-switcher, window.obwl-switcher.background, window.obwl-switcher.csd {"
    "  background: none; border: none; box-shadow: none; outline: none;"
    "}"
    // room for the shadow inside the layer surface
    ".switcher-panel {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  border: 1px solid alpha(@theme_fg_color, 0.08);"
    "  border-radius: 16px;"
    "  box-shadow: 0 16px 40px -8px rgba(0, 0, 0, 0.45), 0 2px 6px rgba(0, 0, 0, 0.20);"
    "  padding: 6px;"
    "  margin: 48px;"
    "}"
    ".switcher-card {"
    "  border-radius: 10px;"
    "  padding: 16px;"
    "  transition: background-color 100ms ease;"
    "}"
    ".switcher-card.selected {"
    "  background-color: alpha(@theme_fg_color, 0.10);"
    "}"
    ".switcher-card.minimized image {"
    "  opacity: 0.4;"
    "}"
    ".switcher-title {"
    "  font-size: 0.93rem;"
    "  font-weight: 500;"
    "  margin: 6px 12px 4px 12px;"
    "}"
    ".ws-card {"
    "  border-radius: 10px;"
    "  padding: 10px 14px 12px 14px;"
    "  min-width: 56px;"
    "}"
    ".ws-card.current {"
    "  background-color: @theme_fg_color;"
    "  color: @theme_bg_color;"
    "}"
    ".ws-name {"
    "  font-size: 0.86rem;"
    "  font-weight: 600;"
    "  opacity: 0.6;"
    "}"
    ".ws-card.current .ws-name { opacity: 1; }"
    ".ws-empty {"
    "  min-width: 28px;"
    "  min-height: 28px;"
    "  border: 1px dashed alpha(@theme_fg_color, 0.30);"
    "  border-radius: 8px;"
    "}"
    ".ws-card.current .ws-empty { border-color: alpha(@theme_bg_color, 0.40); }"
    ;


static GtkWidget *app_icon(const char *app_id, int size) {
    GDesktopAppInfo *info = NULL;
    if (app_id && *app_id) {
        char *desktop_id = g_strdup_printf("%s.desktop", app_id);
        info = g_desktop_app_info_new(desktop_id);
        g_free(desktop_id);
    }
    GtkWidget *icon = info
        ? gtk_image_new_from_gicon(g_app_info_get_icon(G_APP_INFO(info)))
        : gtk_image_new_from_icon_name("application-x-executable-symbolic");
    if (info) g_object_unref(info);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), size);
    return icon;
}

// labwc wont say which workspace a window is on so use the last focus
typedef struct {
    struct ext_workspace_handle_v1 *handle;
    char *name;
    bool  active;
} WsEntry;

static GPtrArray *g_ws;
static char      *g_ws_current;
static GtkWindow *g_ws_win;
static GtkWidget *g_ws_row;
static guint      g_ws_timer;

static void ws_entry_free(gpointer p) {
    WsEntry *w = p;
    g_free(w->name);
    g_free(w);
}

static gboolean ws_osd_hide(gpointer data) {
    gtk_widget_set_visible(GTK_WIDGET(g_ws_win), false);
    g_ws_timer = 0;
    return G_SOURCE_REMOVE;
}

static void ws_osd_show(void) {
    if (!g_ws_win) {
        g_ws_win = GTK_WINDOW(gtk_application_window_new(g_sw->app));
        gtk_widget_add_css_class(GTK_WIDGET(g_ws_win), "obwl-switcher");
        gtk_layer_init_for_window(g_ws_win);
        gtk_layer_set_layer(g_ws_win, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_namespace(g_ws_win, "obwl-workspaces");
        gtk_layer_set_keyboard_mode(g_ws_win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        g_ws_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, CARD_GAP);
        gtk_box_set_homogeneous(GTK_BOX(g_ws_row), true);
        gtk_widget_add_css_class(g_ws_row, "switcher-panel");
        gtk_window_set_child(g_ws_win, g_ws_row);
    }
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(g_ws_row)))
        gtk_box_remove(GTK_BOX(g_ws_row), child);

    for (guint i = 0; i < g_ws->len; i++) {
        WsEntry *w = g_ptr_array_index(g_ws, i);
        GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
        gtk_widget_add_css_class(card, "ws-card");
        if (w->active) gtk_widget_add_css_class(card, "current");
        GtkWidget *name = gtk_label_new(w->name ? w->name : "?");
        gtk_widget_add_css_class(name, "ws-name");
        gtk_box_append(GTK_BOX(card), name);

        GtkWidget *apps = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_halign(apps, GTK_ALIGN_CENTER);
        int shown = 0;
        for (guint j = 0; j < g_sw->windows->len && shown < 3; j++) {
            WinEntry *e = g_ptr_array_index(g_sw->windows, j);
            if (e->ws && w->name && strcmp(e->ws, w->name) == 0) {
                gtk_box_append(GTK_BOX(apps), app_icon(e->app_id, 32));
                shown++;
            }
        }
        if (!shown) {
            GtkWidget *slot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
            gtk_widget_add_css_class(slot, "ws-empty");
            gtk_widget_set_valign(slot, GTK_ALIGN_CENTER);
            gtk_box_append(GTK_BOX(apps), slot);
        }
        gtk_widget_set_size_request(apps, -1, 32);
        gtk_box_append(GTK_BOX(card), apps);
        gtk_box_append(GTK_BOX(g_ws_row), card);
    }
    gtk_window_present(g_ws_win);
    cairo_region_t *none = cairo_region_create();
    gdk_surface_set_input_region(gtk_native_get_surface(GTK_NATIVE(g_ws_win)), none);
    cairo_region_destroy(none);
    if (g_ws_timer) g_source_remove(g_ws_timer);
    g_ws_timer = g_timeout_add(900, ws_osd_hide, NULL);
}

static void ws_name(void *data, struct ext_workspace_handle_v1 *h, const char *name) {
    WsEntry *w = data;
    g_free(w->name);
    w->name = g_strdup(name);
}

static void ws_state(void *data, struct ext_workspace_handle_v1 *h, uint32_t state) {
    ((WsEntry *)data)->active = state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE;
}

static void ws_removed(void *data, struct ext_workspace_handle_v1 *h) {
    g_ptr_array_remove(g_ws, data);
    ext_workspace_handle_v1_destroy(h);
}

static void ws_ignore_str(void *data, struct ext_workspace_handle_v1 *h, const char *s) {}
static void ws_ignore_arr(void *data, struct ext_workspace_handle_v1 *h, struct wl_array *a) {}
static void ws_ignore_u32(void *data, struct ext_workspace_handle_v1 *h, uint32_t v) {}

// a NULL slot aborts on the first such event
static const struct ext_workspace_handle_v1_listener ws_listener = {
    .id = ws_ignore_str, .name = ws_name, .coordinates = ws_ignore_arr,
    .state = ws_state, .capabilities = ws_ignore_u32, .removed = ws_removed,
};

static void grp_u32(void *d, struct ext_workspace_group_handle_v1 *g, uint32_t v) {}
static void grp_out(void *d, struct ext_workspace_group_handle_v1 *g, struct wl_output *o) {}
static void grp_ws(void *d, struct ext_workspace_group_handle_v1 *g, struct ext_workspace_handle_v1 *w) {}
static void grp_removed(void *d, struct ext_workspace_group_handle_v1 *g) {
    ext_workspace_group_handle_v1_destroy(g);
}

static const struct ext_workspace_group_handle_v1_listener grp_listener = {
    .capabilities = grp_u32, .output_enter = grp_out, .output_leave = grp_out,
    .workspace_enter = grp_ws, .workspace_leave = grp_ws, .removed = grp_removed,
};

static void wsm_group(void *data, struct ext_workspace_manager_v1 *m, struct ext_workspace_group_handle_v1 *g) {
    ext_workspace_group_handle_v1_add_listener(g, &grp_listener, NULL);
}

static void wsm_workspace(void *data, struct ext_workspace_manager_v1 *m, struct ext_workspace_handle_v1 *h) {
    WsEntry *w = g_new0(WsEntry, 1);
    w->handle = h;
    g_ptr_array_add(g_ws, w);
    ext_workspace_handle_v1_add_listener(h, &ws_listener, w);
}

// a changed active workspace after the first batch is a switch worth showing
static void wsm_done(void *data, struct ext_workspace_manager_v1 *m) {
    for (guint i = 0; i < g_ws->len; i++) {
        WsEntry *w = g_ptr_array_index(g_ws, i);
        if (!w->active || !w->name || g_strcmp0(w->name, g_ws_current) == 0) continue;
        bool first = g_ws_current == NULL;
        g_free(g_ws_current);
        g_ws_current = g_strdup(w->name);
        if (!first) ws_osd_show();
        break;
    }
}

static void wsm_finished(void *data, struct ext_workspace_manager_v1 *m) {}

static const struct ext_workspace_manager_v1_listener wsm_listener = {
    .workspace_group = wsm_group, .workspace = wsm_workspace,
    .done = wsm_done, .finished = wsm_finished,
};

static GtkWidget *make_card(WinEntry *e) {
    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(card, "switcher-card");
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    if (e->minimized) gtk_widget_add_css_class(card, "minimized");

    GtkWidget *icon = app_icon(e->app_id, ICON_SIZE);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(card), icon);
    e->icon_img = icon;
    e->card = card;

    return card;
}

static void set_title_label(int idx) {
    if (!g_sw->title_lbl) return;
    if (idx < 0 || idx >= (int)g_sw->windows->len) {
        gtk_label_set_text(GTK_LABEL(g_sw->title_lbl), "");
        return;
    }
    WinEntry *e = g_ptr_array_index(g_sw->windows, idx);
    const char *title = (e->title && *e->title) ? e->title
                      : (e->app_id && *e->app_id) ? e->app_id : "";
    gtk_label_set_text(GTK_LABEL(g_sw->title_lbl), title);
}

static void rebuild_switcher_ui(void) {
    if (!g_sw || !g_sw->cards_box) return;

    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(g_sw->cards_box)))
        gtk_box_remove(GTK_BOX(g_sw->cards_box), child);

    for (guint i = 0; i < g_sw->windows->len; i++) {
        WinEntry *e = g_ptr_array_index(g_sw->windows, i);
        GtkWidget *card = make_card(e);
        if ((int)i == g_sw->selected)
            gtk_widget_add_css_class(card, "selected");
        gtk_box_append(GTK_BOX(g_sw->cards_box), card);
    }
    set_title_label(g_sw->selected);
    g_sw->needs_rebuild = false;
}

static void update_selection(int new_sel) {
    if (!g_sw->windows->len) return;
    if (g_sw->selected >= 0 && g_sw->selected < (int)g_sw->windows->len) {
        WinEntry *old = g_ptr_array_index(g_sw->windows, g_sw->selected);
        if (old->card)
            gtk_widget_remove_css_class(old->card, "selected");
    }
    g_sw->selected = ((new_sel % (int)g_sw->windows->len) +
                       (int)g_sw->windows->len) % (int)g_sw->windows->len;
    WinEntry *cur = g_ptr_array_index(g_sw->windows, g_sw->selected);
    if (cur->card)
        gtk_widget_add_css_class(cur->card, "selected");
    set_title_label(g_sw->selected);
}


static void switcher_activate_selected(void) {
    if (!g_sw->windows->len) return;
    if (g_sw->selected < 0 || g_sw->selected >= (int)g_sw->windows->len) return;
    WinEntry *e = g_ptr_array_index(g_sw->windows, g_sw->selected);
    if (e->handle && g_sw->seat)
        zwlr_foreign_toplevel_handle_v1_activate(e->handle, g_sw->seat);
    if (g_sw->display) wl_display_flush(g_sw->display);
}

static void switcher_hide(void) {
    if (!g_sw || !g_sw->visible) return;
    g_sw->visible = false;
    gtk_widget_set_visible(GTK_WIDGET(g_sw->win), false);
}

static void switcher_show(void) {
    if (!g_sw || g_sw->visible) return;
    // start on the first window that isn't the focused one
    if (g_sw->windows->len == 0) return;

    int start = 0;
    for (guint i = 0; i < g_sw->windows->len; i++) {
        WinEntry *e = g_ptr_array_index(g_sw->windows, i);
        if (e->active) { start = ((int)i + 1) % (int)g_sw->windows->len; break; }
    }
    g_sw->selected = start;
    rebuild_switcher_ui();

    g_sw->visible = true;
    gtk_widget_set_visible(GTK_WIDGET(g_sw->win), true);
    gtk_window_present(g_sw->win);
}

static void switcher_toggle(void) {
    if (g_sw && g_sw->visible) {
        switcher_activate_selected();
        switcher_hide();
    } else {
        switcher_show();
    }
}


static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
    guint keycode, GdkModifierType state, gpointer data)
{
    (void)ctrl; (void)keycode; (void)data;
    if (!g_sw || !g_sw->visible) return false;

    if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab) {
        bool back = (state & GDK_SHIFT_MASK) != 0;
        update_selection(g_sw->selected + (back ? -1 : 1));
        return true;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        switcher_activate_selected();
        switcher_hide();
        return true;
    }
    if (keyval == GDK_KEY_Escape) {
        switcher_hide();
        return true;
    }
    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_KP_Left) {
        update_selection(g_sw->selected - 1);
        return true;
    }
    if (keyval == GDK_KEY_Right || keyval == GDK_KEY_KP_Right) {
        update_selection(g_sw->selected + 1);
        return true;
    }
    return false;
}

static gboolean on_key_released(GtkEventControllerKey *ctrl, guint keyval,
    guint keycode, GdkModifierType state, gpointer data)
{
    (void)ctrl; (void)keycode; (void)state; (void)data;
    if (!g_sw || !g_sw->visible) return false;
    if (keyval == GDK_KEY_Alt_L || keyval == GDK_KEY_Alt_R ||
        keyval == GDK_KEY_Meta_L || keyval == GDK_KEY_Meta_R) {
        switcher_activate_selected();
        switcher_hide();
        return true;
    }
    return false;
}


static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)params; (void)data;
    if      (strcmp(method, "Toggle")   == 0) switcher_toggle();
    else if (strcmp(method, "Show")     == 0) switcher_show();
    else if (strcmp(method, "Hide")     == 0) switcher_hide();
    else if (strcmp(method, "Next")     == 0) {
        if (g_sw && g_sw->visible) update_selection(g_sw->selected + 1);
    } else if (strcmp(method, "Prev")   == 0) {
        if (g_sw && g_sw->visible) update_selection(g_sw->selected - 1);
    } else if (strcmp(method, "SetTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-theme-name", name, NULL);
    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
    } else if (strcmp(method, "SetFont") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-font-name", name, NULL);
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "unknown method: %s", method);
        return;
    }
    g_dbus_method_invocation_return_value(inv, NULL);
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Switcher'>"
    "    <method name='Toggle'/>"
    "    <method name='Show'/>"
    "    <method name='Hide'/>"
    "    <method name='Next'/>"
    "    <method name='Prev'/>"
    "    <method name='SetTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetIconTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetFont'><arg type='s' direction='in'/></method>"
    "  </interface>"
    "</node>";


static void handle_title(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title)
{
    (void)handle;
    WinEntry *e = data;
    g_free(e->pending_title);
    e->pending_title = g_strdup(title);
}

static void handle_app_id(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app_id)
{
    (void)handle;
    WinEntry *e = data;
    g_free(e->pending_app_id);
    e->pending_app_id = g_strdup(app_id);
}

static void handle_output_enter(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
    (void)data; (void)handle; (void)output;
}

static void handle_output_leave(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_output *output)
{
    (void)data; (void)handle; (void)output;
}

static void handle_state(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *states)
{
    (void)handle;
    WinEntry *e = data;
    e->pending_active    = false;
    e->pending_minimized = false;
    uint32_t *state;
    wl_array_for_each(state, states) {
        if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED)
            e->pending_active = true;
        if (*state == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED)
            e->pending_minimized = true;
    }
}

static void handle_done(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)handle;
    WinEntry *e = data;
    if (e->pending_title) {
        g_free(e->title);
        e->title = e->pending_title;
        e->pending_title = NULL;
    }
    if (e->pending_app_id) {
        g_free(e->app_id);
        e->app_id = e->pending_app_id;
        e->pending_app_id = NULL;
    }
    e->active    = e->pending_active;
    e->minimized = e->pending_minimized;
    if (e->active && g_ws_current) {
        g_free(e->ws);
        e->ws = g_strdup(g_ws_current);
    }
    g_sw->needs_rebuild = true;
    if (g_sw->visible) rebuild_switcher_ui();
}

static void handle_closed(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)handle;
    WinEntry *e = data;
    for (guint i = 0; i < g_sw->windows->len; i++) {
        if (g_ptr_array_index(g_sw->windows, i) == e) {
            e->handle = NULL;  // prevent double-destroy in win_entry_free
            zwlr_foreign_toplevel_handle_v1_destroy(handle);
            g_ptr_array_remove_index(g_sw->windows, i);
            g_sw->needs_rebuild = true;
            if (g_sw->visible) rebuild_switcher_ui();
            return;
        }
    }
}

static void handle_parent(void *data,
    struct zwlr_foreign_toplevel_handle_v1 *handle,
    struct zwlr_foreign_toplevel_handle_v1 *parent)
{
    (void)data; (void)handle; (void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener handle_listener = {
    .title        = handle_title,
    .app_id       = handle_app_id,
    .output_enter = handle_output_enter,
    .output_leave = handle_output_leave,
    .state        = handle_state,
    .done         = handle_done,
    .closed       = handle_closed,
    .parent       = handle_parent,
};

static void on_manager_toplevel(void *data,
    struct zwlr_foreign_toplevel_manager_v1 *mgr,
    struct zwlr_foreign_toplevel_handle_v1 *handle)
{
    (void)mgr;
    SwitcherState *sw = data;
    WinEntry *e = g_new0(WinEntry, 1);
    e->handle = handle;
    g_ptr_array_add(sw->windows, e);
    zwlr_foreign_toplevel_handle_v1_add_listener(handle, &handle_listener, e);
}

static void on_manager_finished(void *data,
    struct zwlr_foreign_toplevel_manager_v1 *mgr)
{
    (void)data; (void)mgr;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener mgr_listener = {
    .toplevel = on_manager_toplevel,
    .finished = on_manager_finished,
};


static void on_global(void *data, struct wl_registry *reg, uint32_t name,
    const char *interface, uint32_t version)
{
    SwitcherState *sw = data;
    if (strcmp(interface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        sw->mgr = wl_registry_bind(reg, name,
            &zwlr_foreign_toplevel_manager_v1_interface, MIN(version, 3u));
        zwlr_foreign_toplevel_manager_v1_add_listener(sw->mgr, &mgr_listener, sw);
    } else if (strcmp(interface, ext_workspace_manager_v1_interface.name) == 0) {
        struct ext_workspace_manager_v1 *wsm = wl_registry_bind(reg, name,
            &ext_workspace_manager_v1_interface, MIN(version, 1u));
        ext_workspace_manager_v1_add_listener(wsm, &wsm_listener, NULL);
    } else if (strcmp(interface, "wl_seat") == 0 && !sw->seat) {
        sw->seat = wl_registry_bind(reg, name, &wl_seat_interface, MIN(version, 4u));
    }
}

static void on_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global        = on_global,
    .global_remove = on_global_remove,
};


static void build_window(GtkApplication *app) {
    g_sw->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_decorated(g_sw->win, false);
    gtk_widget_add_css_class(GTK_WIDGET(g_sw->win), "obwl-switcher");

    gtk_layer_init_for_window(g_sw->win);
    gtk_layer_set_layer(g_sw->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_sw->win, "obwl-switcher");
    gtk_layer_set_exclusive_zone(g_sw->win, -1);
    gtk_layer_set_anchor(g_sw->win, GTK_LAYER_SHELL_EDGE_TOP,    true);
    gtk_layer_set_anchor(g_sw->win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_anchor(g_sw->win, GTK_LAYER_SHELL_EDGE_LEFT,   true);
    gtk_layer_set_anchor(g_sw->win, GTK_LAYER_SHELL_EDGE_RIGHT,  true);
    gtk_layer_set_keyboard_mode(g_sw->win,
        GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, SWITCHER_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_sw->win)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign(outer, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(outer, GTK_ALIGN_CENTER);

    GtkWidget *backdrop = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(backdrop, "switcher-panel");
    gtk_box_append(GTK_BOX(outer), backdrop);

    g_sw->cards_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, CARD_GAP);
    gtk_widget_set_halign(g_sw->cards_box, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(backdrop), g_sw->cards_box);

    g_sw->title_lbl = gtk_label_new("");
    gtk_widget_add_css_class(g_sw->title_lbl, "switcher-title");
    gtk_widget_set_halign(g_sw->title_lbl, GTK_ALIGN_CENTER);
    gtk_label_set_ellipsize(GTK_LABEL(g_sw->title_lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(g_sw->title_lbl), 60);
    gtk_box_append(GTK_BOX(backdrop), g_sw->title_lbl);

    gtk_window_set_child(g_sw->win, outer);

    GtkEventController *kp = gtk_event_controller_key_new();
    g_signal_connect(kp, "key-pressed",  G_CALLBACK(on_key_pressed),  NULL);
    g_signal_connect(kp, "key-released", G_CALLBACK(on_key_released), NULL);
    gtk_widget_add_controller(GTK_WIDGET(g_sw->win), kp);

    gtk_widget_set_visible(GTK_WIDGET(g_sw->win), false);
}

static void on_name_acquired(GDBusConnection *conn, const char *name, gpointer data) {
    (void)name; (void)data;
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, "/org/obwl/Switcher",
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("dbus register: %s", err->message); g_error_free(err); }
    log_info("obwl-switcher ready");
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;
    if (g_sw)
        return;
    g_sw = g_new0(SwitcherState, 1);
    g_sw->app     = app;
    g_sw->windows = g_ptr_array_new_with_free_func(win_entry_free);
    g_ws = g_ptr_array_new_with_free_func(ws_entry_free);
    g_sw->selected = 0;

    build_window(app);

    // no roundtrip since reading the fd gtk4 also manages corrupts libwayland
    GdkDisplay *gdk_dpy = gdk_display_get_default();
    if (GDK_IS_WAYLAND_DISPLAY(gdk_dpy)) {
        g_sw->display  = gdk_wayland_display_get_wl_display(gdk_dpy);
        g_sw->registry = wl_display_get_registry(g_sw->display);
        wl_registry_add_listener(g_sw->registry, &registry_listener, g_sw);
        wl_display_flush(g_sw->display);
    } else {
        log_warn("switcher: not a wayland display");
    }

    // own the name here since NON_UNIQUE skips bus registration
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.obwl.Switcher",
        G_BUS_NAME_OWNER_FLAGS_REPLACE | G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT,
        NULL, on_name_acquired, NULL, NULL, NULL);

    g_application_hold(G_APPLICATION(app));
}

#ifdef OBWL_SHELL
// obwl-shell hosts this component next to the other popups
void obwl_switcher_start(GtkApplication *app) { app_activate(app, NULL); }
#else
static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("switcher", LOG_INFO);

    if (argc >= 1 && strstr(argv[0], "toggle")) {
        GError *err = NULL;
        GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
        if (bus) {
            g_dbus_connection_call_sync(bus,
                "org.obwl.Switcher", "/org/obwl/Switcher", "org.obwl.Switcher",
                "Toggle", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
            g_object_unref(bus);
        }
        if (err) g_error_free(err);
        return 0;
    }

    GtkApplication *app = gtk_application_new("org.obwl.Switcher",
        G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    if (g_sw) {
        if (g_sw->mgr)      zwlr_foreign_toplevel_manager_v1_stop(g_sw->mgr);
        if (g_sw->registry) wl_registry_destroy(g_sw->registry);
        g_ptr_array_free(g_sw->windows, true);
        g_free(g_sw);
    }
    g_object_unref(app);
    return status;
}
#endif
