#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <glib-unix.h>
#include <math.h>
#include <string.h>
#include "../common/style.h"
#include "../common/config.h"
#include "../common/log.h"
#include "../common/layer.h"
#include "desktop-menu.h"

// desktop icons drawn over the wallpaper in one window

#define ICON_SIZE     52
#define CELL_WIDTH   100
#define CELL_HEIGHT   88

static const char DESKTOP_CSS_STATIC[] =
    "window.obwl-desktop { background: alpha(black, 0.01); border: none; box-shadow: none; }"
    ".desktop-icon {"
    "  border-radius: 8px;"
    "  padding: 8px 6px 6px 6px;"
    "  min-width: 80px;"
    "}"
    ".desktop-icon:focus, .desktop-icon:focus-visible { outline: none; }"
    ".desktop-icon:hover {"
    "  background-color: alpha(@theme_fg_color, 0.12);"
    "}"
    ".desktop-icon.selected {"
    "  background-color: alpha(@theme_selected_bg_color, 0.55);"
    "}"
    ".desktop-icon.selected:hover {"
    "  background-color: alpha(@theme_selected_bg_color, 0.65);"
    "}"
    // direct child only so the file menu keeps its colors
    ".desktop-icon > label {"
    "  font-size: 0.9em;"
    "  color: white;"
    // text-shadow so labels stay readable over any wallpaper
    "  text-shadow: 0 1px 3px rgba(0,0,0,0.90),"
    "               0 0px 6px rgba(0,0,0,0.60);"
    "}"
    // kill any outer popup surface so only the theme card shows
    "popover, popover.background, popover.menu {"
    "  background: none;"
    "  border: none;"
    "  box-shadow: none;"
    "}"
    // the theme cannot know the icon gap here
    "popover.menu image { margin-right: 10px; min-width: 16px; min-height: 16px; }"
    ;

static char *build_desktop_css(void) {
    return g_strdup(DESKTOP_CSS_STATIC);
}

typedef struct {
    char      *uri;
    char      *display_name;
    GtkWidget *box;
    bool       selected;
    bool       is_dir;
    bool       is_desktop_file;
} DesktopItem;

static DesktopState *g_desk = NULL;

static void item_free(DesktopItem *item) {
    g_free(item->uri);
    g_free(item->display_name);
    g_free(item);
}

static void deselect_all(void) {
    for (GList *l = g_desk->items; l; l = l->next) {
        DesktopItem *it = l->data;
        it->selected = false;
        gtk_widget_remove_css_class(it->box, "selected");
    }
}

static void open_item(DesktopItem *item) {
    GError *err = NULL;
    if (item->is_desktop_file) {
        GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(
            g_uri_parse_scheme(item->uri) ? g_filename_from_uri(item->uri, NULL, NULL) : item->uri);
        if (info) {
            g_app_info_launch(G_APP_INFO(info), NULL, NULL, &err);
            g_object_unref(info);
        }
    } else {
        g_app_info_launch_default_for_uri(item->uri, NULL, &err);
    }
    if (err) g_error_free(err);
}

static void show_context_menu(DesktopItem *item, GtkWidget *parent,
    double x, double y)
{
    // GMenu so it picks up the same glass css as the background menu
    GMenu *menu = g_menu_new();
    GMenuItem *mi;

    mi = g_menu_item_new("Open", NULL);
    GIcon *icon_open = g_themed_icon_new("document-open-symbolic");
    g_menu_item_set_icon(mi, icon_open);
    g_object_unref(icon_open);
    g_menu_item_set_action_and_target(mi, "desk.open", "s", item->uri);
    g_menu_append_item(menu, mi); g_object_unref(mi);

    mi = g_menu_item_new("Copy Path", NULL);
    GIcon *icon_copy = g_themed_icon_new("edit-copy-symbolic");
    g_menu_item_set_icon(mi, icon_copy);
    g_object_unref(icon_copy);
    g_menu_item_set_action_and_target(mi, "desk.copypath", "s", item->uri);
    g_menu_append_item(menu, mi); g_object_unref(mi);

    mi = g_menu_item_new("Move to Trash", NULL);
    GIcon *icon_trash = g_themed_icon_new("user-trash-symbolic");
    g_menu_item_set_icon(mi, icon_trash);
    g_object_unref(icon_trash);
    g_menu_item_set_action_and_target(mi, "desk.trash", "s", item->uri);
    g_menu_append_item(menu, mi); g_object_unref(mi);

    GtkWidget *pop = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(menu);  // popover holds its own ref

    gtk_popover_set_has_arrow(GTK_POPOVER(pop), false);
    g_signal_connect(pop, "closed", G_CALLBACK(desktop_menu_unparent_later), NULL);
    gtk_widget_set_parent(pop, parent);
    gtk_popover_set_pointing_to(GTK_POPOVER(pop),
        &(GdkRectangle){(int)x, (int)y, 1, 1});
    gtk_popover_popup(GTK_POPOVER(pop));
    desktop_menu_reveal_icons(pop);
}

static void on_click(GtkGestureClick *g, int n_press, double x, double y,
    gpointer data)
{
    DesktopItem *item = data;
    guint btn = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));

    if (btn == GDK_BUTTON_SECONDARY) {
        GtkWidget *widget = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
        gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
        deselect_all();
        item->selected = true;
        gtk_widget_add_css_class(item->box, "selected");
        show_context_menu(item, widget, x, y);
        return;
    }

    if (btn != GDK_BUTTON_PRIMARY) return;

    gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
    if (n_press == 1) {
        deselect_all();
        item->selected = true;
        gtk_widget_add_css_class(item->box, "selected");
    } else if (n_press == 2) {
        open_item(item);
    }
}

static void on_bg_click(GtkGestureClick *g, int n, double x, double y,
    gpointer data)
{
    (void)g; (void)n; (void)x; (void)y; (void)data;
    deselect_all();
}

static void on_bg_secondary_click(GtkGestureClick *g, int n,
    double x, double y, gpointer data)
{
    (void)n; (void)data;
    deselect_all();
    desktop_menu_show(g_desk, x, y);
}

static GdkContentProvider *on_drag_prepare(GtkDragSource *src,
    double x, double y, gpointer data)
{
    (void)src; (void)x; (void)y;
    DesktopItem *item = data;
    GFile *file = g_file_new_for_uri(item->uri);
    GdkFileList *list = gdk_file_list_new_from_array(&file, 1);
    GdkContentProvider *prov = gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, list);
    g_boxed_free(GDK_TYPE_FILE_LIST, list);
    g_object_unref(file);
    return prov;
}

static void on_drag_begin(GtkDragSource *src, GdkDrag *drag, gpointer data) {
    DesktopItem *item = data;
    GdkPaintable *paint = gtk_widget_paintable_new(item->box);
    gtk_drag_source_set_icon(src, paint, 0, 0);
    g_object_unref(paint);
}

static GtkWidget *make_icon_widget(DesktopItem *item) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class(box, "desktop-icon");
    gtk_widget_set_focusable(box, true);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    item->box = box;

    GFile *f = g_file_new_for_uri(item->uri);
    GtkWidget *icon_img = NULL;

    // a .desktop file's own icon is the generic gear so go through the entry
    if (item->is_desktop_file) {
        char *path = g_file_get_path(f);
        GDesktopAppInfo *dinfo = path
            ? g_desktop_app_info_new_from_filename(path) : NULL;
        if (dinfo) {
            GIcon *gicon = g_app_info_get_icon(G_APP_INFO(dinfo));
            if (gicon) {
                icon_img = gtk_image_new_from_gicon(gicon);
                gtk_image_set_pixel_size(GTK_IMAGE(icon_img), ICON_SIZE);
            }
            g_object_unref(dinfo);
        }
        g_free(path);
    }

    if (!icon_img) {
        GFileInfo *info = g_file_query_info(f,
            G_FILE_ATTRIBUTE_STANDARD_ICON,
            G_FILE_QUERY_INFO_NONE, NULL, NULL);
        if (info) {
            GIcon *gicon = g_file_info_get_icon(info);
            if (gicon) {
                icon_img = gtk_image_new_from_gicon(gicon);
                gtk_image_set_pixel_size(GTK_IMAGE(icon_img), ICON_SIZE);
            }
            g_object_unref(info);
        }
    }
    if (!icon_img) {
        icon_img = gtk_image_new_from_icon_name(
            item->is_dir ? "folder-symbolic" : "text-x-generic-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon_img), ICON_SIZE);
    }
    gtk_widget_set_halign(icon_img, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), icon_img);
    g_object_unref(f);

    GtkWidget *lbl = gtk_label_new(item->display_name);
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 12);
    gtk_label_set_lines(GTK_LABEL(lbl), 2);
    gtk_label_set_wrap(GTK_LABEL(lbl), true);
    gtk_label_set_wrap_mode(GTK_LABEL(lbl), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
    gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), lbl);

    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
    g_signal_connect(click, "pressed", G_CALLBACK(on_click), item);
    gtk_widget_add_controller(box, GTK_EVENT_CONTROLLER(click));

    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_COPY | GDK_ACTION_MOVE | GDK_ACTION_LINK);
    g_signal_connect(drag, "prepare", G_CALLBACK(on_drag_prepare), item);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), item);
    gtk_widget_add_controller(box, GTK_EVENT_CONTROLLER(drag));

    return box;
}

static void populate_desktop(void) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(g_desk->flow)))
        gtk_flow_box_remove(GTK_FLOW_BOX(g_desk->flow), child);
    for (GList *l = g_desk->items; l; l = l->next)
        item_free(l->data);
    g_list_free(g_desk->items);
    g_desk->items = NULL;

    GDir *dir = g_dir_open(g_desk->dir, 0, NULL);
    if (!dir) return;

    const char *name;
    while ((name = g_dir_read_name(dir))) {
        if (name[0] == '.') continue;

        char *path = g_build_filename(g_desk->dir, name, NULL);
        DesktopItem *item = g_new0(DesktopItem, 1);
        item->uri = g_filename_to_uri(path, NULL, NULL);

        item->is_desktop_file = g_str_has_suffix(name, ".desktop");
        item->is_dir = g_file_test(path, G_FILE_TEST_IS_DIR);

        if (item->is_desktop_file) {
            GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(path);
            if (info) {
                item->display_name = g_strdup(g_app_info_get_name(G_APP_INFO(info)));
                g_object_unref(info);
            } else {
                item->display_name = g_path_get_basename(path);
            }
        } else {
            if (!item->is_dir) {
                char *base = g_path_get_basename(path);
                char *dot = strrchr(base, '.');
                if (dot && dot != base) *dot = '\0';
                item->display_name = base;
            } else {
                item->display_name = g_path_get_basename(path);
            }
        }

        g_free(path);
        g_desk->items = g_list_append(g_desk->items, item);

        GtkWidget *widget = make_icon_widget(item);
        gtk_flow_box_append(GTK_FLOW_BOX(g_desk->flow), widget);
    }
    g_dir_close(dir);
}

static void on_dir_changed(GFileMonitor *monitor, GFile *file, GFile *other,
    GFileMonitorEvent ev, gpointer data)
{
    (void)monitor; (void)file; (void)other; (void)data;
    if (ev == G_FILE_MONITOR_EVENT_CREATED ||
        ev == G_FILE_MONITOR_EVENT_DELETED ||
        ev == G_FILE_MONITOR_EVENT_RENAMED ||
        ev == G_FILE_MONITOR_EVENT_MOVED_OUT ||  // trashing is a move out
        ev == G_FILE_MONITOR_EVENT_MOVED_IN)
        populate_desktop();
}

static void select_item_by_index(int idx) {
    int count = g_list_length(g_desk->items);
    if (count == 0) return;
    if (idx < 0) idx = 0;
    if (idx >= count) idx = count - 1;

    deselect_all();
    int i = 0;
    for (GList *l = g_desk->items; l; l = l->next, i++) {
        DesktopItem *it = l->data;
        if (i == idx) {
            it->selected = true;
            gtk_widget_add_css_class(it->box, "selected");
            gtk_widget_grab_focus(it->box);
            break;
        }
    }
}

static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
    guint keycode, GdkModifierType state, gpointer data)
{
    (void)ctrl; (void)keycode; (void)state; (void)data;
    if (keyval == GDK_KEY_Escape) { deselect_all(); return true; }

    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        for (GList *l = g_desk->items; l; l = l->next) {
            DesktopItem *it = l->data;
            if (it->selected) { open_item(it); return true; }
        }
        return false;
    }

    if (keyval == GDK_KEY_Menu || (keyval == GDK_KEY_F10 && (state & GDK_SHIFT_MASK))) {
        for (GList *l = g_desk->items; l; l = l->next) {
            DesktopItem *it = l->data;
            if (it->selected && it->box) {
                show_context_menu(it, it->box, 40, 40);
                return true;
            }
        }
        desktop_menu_show(g_desk, 200, 200);
        return true;
    }

    if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Right ||
        keyval == GDK_KEY_Up   || keyval == GDK_KEY_Left)
    {
        int count = g_list_length(g_desk->items);
        if (count == 0) return false;

        int current = -1;
        int i = 0;
        for (GList *l = g_desk->items; l; l = l->next, i++) {
            DesktopItem *it = l->data;
            if (it->selected) { current = i; break; }
        }

        if (current == -1) {
            select_item_by_index(0);
        } else if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Right) {
            select_item_by_index(current + 1);
        } else if (keyval == GDK_KEY_Up || keyval == GDK_KEY_Left) {
            select_item_by_index(current - 1);
        }
        return true;
    }

    return false;
}

// reload in place so a desktop.toml change doesn't stack new providers
// the wallpaper layer ignores exclusive zones
static void fit_to_panels(void) {
    int pad[4] = {12, 12, 12, 12};  // ObwlEdge order
    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_array_t *arr = config_array(cfg, "panels");
    int n = arr ? toml_array_nelem(arr) : 1;
    for (int i = 0; i < n; i++) {
        toml_table_t *pc = arr ? toml_table_at(arr, i) : config_table(cfg, "panel");
        pad[layer_edge_from_str(config_str(pc, "edge", "top"))] += (int)config_int(pc, "size", 32);
    }
    config_free(cfg);
    gtk_widget_set_margin_top(g_desk->scroll, pad[OBWL_EDGE_TOP]);
    gtk_widget_set_margin_bottom(g_desk->scroll, pad[OBWL_EDGE_BOTTOM]);
    gtk_widget_set_margin_start(g_desk->scroll, pad[OBWL_EDGE_LEFT]);
    gtk_widget_set_margin_end(g_desk->scroll, pad[OBWL_EDGE_RIGHT]);
}

static void desktop_reload(void) {
    if (!g_desk || !g_desk->css) return;
    fit_to_panels();
    char *css_str = build_desktop_css();
    gtk_css_provider_load_from_string(g_desk->css, css_str);
    g_free(css_str);
}

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)params; (void)data;
    if (strcmp(method, "Reload") == 0) {
        desktop_reload();
        g_dbus_method_invocation_return_value(inv, NULL);
        return;
    }
    g_dbus_method_invocation_return_error(inv,
        G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
        "unknown method: %s", method);
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Desktop'>"
    "    <method name='Reload'/>"
    "  </interface>"
    "</node>";

static void on_name_acquired(GDBusConnection *conn, const char *name, gpointer data) {
    (void)name; (void)data;
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    g_dbus_connection_register_object(conn, "/org/obwl/Desktop",
        node->interfaces[0], &vtable, NULL, NULL, NULL);
    g_dbus_node_info_unref(node);
}

// plug a usb drive and gvfs mounts it like cinnamon does
static void on_mounted(GObject *src, GAsyncResult *res, gpointer data) {
    GVolume *vol = G_VOLUME(src);
    if (!g_volume_mount_finish(vol, res, NULL)) return;
    char *name = g_volume_get_name(vol);
    char *msg = g_strdup_printf("%s is ready in Files", name);
    const char *argv[] = {"notify-send", "-i", "drive-removable-media-symbolic", "Drive connected", msg, NULL};
    g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL);
    g_free(msg);
    g_free(name);
}

static void on_volume_added(GVolumeMonitor *mon, GVolume *vol, gpointer data) {
    if (g_volume_can_mount(vol) && g_volume_should_automount(vol))
        g_volume_mount(vol, G_MOUNT_MOUNT_NONE, NULL, NULL, on_mounted, NULL);
}

static void desktop_build(GtkApplication *app, GtkWindow *win) {
    g_desk = g_new0(DesktopState, 1);
    g_desk->app = app;
    g_desk->win = win;
    g_desk->dir = g_build_filename(g_get_home_dir(), "Desktop", NULL);

    g_mkdir_with_parents(g_desk->dir, 0755);

    // retained so desktop_reload can update it in place
    g_desk->css = gtk_css_provider_new();
    char *css_str = build_desktop_css();
    gtk_css_provider_load_from_string(g_desk->css, css_str);
    g_free(css_str);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(win)),
        GTK_STYLE_PROVIDER(g_desk->css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_NEVER, GTK_POLICY_NEVER);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(scroll), false);

    g_desk->scroll = scroll;
    fit_to_panels();

    g_desk->flow = gtk_flow_box_new();
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(g_desk->flow), true);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(g_desk->flow),
        GTK_SELECTION_NONE);  // we handle selection manually
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(g_desk->flow), 8);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(g_desk->flow), 8);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(g_desk->flow), 1);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(g_desk->flow), 32);
    gtk_widget_set_valign(g_desk->flow, GTK_ALIGN_START);
    gtk_widget_set_halign(g_desk->flow, GTK_ALIGN_START);

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), g_desk->flow);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_hexpand(root, true);
    gtk_widget_set_vexpand(root, true);
    gtk_widget_add_css_class(root, "desktop-root");
    g_desk->root = root;

    gtk_widget_set_hexpand(scroll, true);
    gtk_widget_set_vexpand(scroll, true);
    gtk_box_append(GTK_BOX(root), scroll);

    GtkGesture *bg_click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bg_click), GDK_BUTTON_PRIMARY);
    g_signal_connect(bg_click, "pressed", G_CALLBACK(on_bg_click), NULL);
    gtk_widget_add_controller(root, GTK_EVENT_CONTROLLER(bg_click));

    GtkGesture *bg_rc = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(bg_rc), GDK_BUTTON_SECONDARY);
    g_signal_connect(bg_rc, "pressed", G_CALLBACK(on_bg_secondary_click), NULL);
    gtk_widget_add_controller(root, GTK_EVENT_CONTROLLER(bg_rc));

    GtkEventController *kp = gtk_event_controller_key_new();
    g_signal_connect(kp, "key-pressed", G_CALLBACK(on_key_pressed), NULL);
    gtk_widget_add_controller(GTK_WIDGET(win), kp);

    GFile *dir_file = g_file_new_for_path(g_desk->dir);
    g_desk->monitor = g_file_monitor_directory(dir_file,
        G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    if (g_desk->monitor)
        g_signal_connect(g_desk->monitor, "changed",
            G_CALLBACK(on_dir_changed), NULL);
    g_object_unref(dir_file);

    desktop_menu_init(g_desk);

    // NON_UNIQUE skips bus registration so own the name here for Reload
    g_bus_own_name(G_BUS_TYPE_SESSION, "org.obwl.Desktop",
        G_BUS_NAME_OWNER_FLAGS_REPLACE | G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT,
        NULL, on_name_acquired, NULL, NULL, NULL);

    populate_desktop();
    // never unref since the monitor must outlive setup
    g_signal_connect(g_volume_monitor_get(), "volume-added", G_CALLBACK(on_volume_added), NULL);
}

// icons go into the wallpaper overlay so each output keeps one surface
void obwl_desktop_start(GtkApplication *app, GtkWindow *host, GtkWidget *overlay) {
    if (g_desk) return;
    desktop_build(app, host);
    gtk_widget_set_halign(g_desk->root, GTK_ALIGN_FILL);
    gtk_widget_set_valign(g_desk->root, GTK_ALIGN_FILL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), g_desk->root);
    log_info("desktop icons hosted in wallpaper");
}

#ifndef OBWL_WALLPAPER_HOST
static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;
    if (g_desk)
        return;

    GtkWindow *win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_decorated(win, false);
    gtk_widget_add_css_class(GTK_WIDGET(win), "obwl-desktop");

    gtk_layer_init_for_window(win);
    gtk_layer_set_layer(win, GTK_LAYER_SHELL_LAYER_BOTTOM);
    gtk_layer_set_namespace(win, "obwl-desktop");
    gtk_layer_set_exclusive_zone(win, -1);
    gtk_layer_set_keyboard_mode(win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   true);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  true);

    // pin to the primary monitor so icons don't land on a random screen
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    GdkMonitor *primary = g_list_model_get_item(monitors, 0);
    if (primary) {
        gtk_layer_set_monitor(win, primary);
        g_object_unref(primary);
    }

    obwl_follow_color_scheme();
    desktop_build(app, win);
    gtk_window_set_child(win, g_desk->root);
    gtk_window_present(win);
    g_application_hold(G_APPLICATION(app));
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    // NON_UNIQUE so a nested session does not hand off to the outer desktop
    GtkApplication *app = gtk_application_new("org.obwl.Desktop",
        G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    if (g_desk) {
        if (g_desk->monitor) g_object_unref(g_desk->monitor);
        if (g_desk->css) g_object_unref(g_desk->css);
        for (GList *l = g_desk->items; l; l = l->next) item_free(l->data);
        g_list_free(g_desk->items);
        g_free(g_desk->dir);
        desktop_menu_cleanup(g_desk);
        g_free(g_desk);
    }
    g_object_unref(app);
    return status;
}
#endif
