#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <glib-unix.h>

#include "apps.h"
#include "../common/log.h"
#include "../common/config.h"
#include "../common/ipc.h"

// max results to show - more than this is overwhelming
#define MAX_RESULTS 12
#define MAX_GRID_RESULTS 40

typedef enum {
    LAUNCHER_STYLE_SPOTLIGHT,  // compact list (current default)
    LAUNCHER_STYLE_GRID,       // large icon grid (Windows-style)
} LauncherStyle;

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    GtkWidget      *search_entry;
    GtkWidget      *results_box;  // spotlight: GtkListBox, grid: GtkFlowBox
    GList          *all_apps;
    bool            visible;
    LauncherStyle   style;
    int             icon_size;
} LauncherState;

static LauncherState *g_state = NULL;

// --- UI helpers ---

static void launch_app(AppEntry *e) {
    if (!e->exec || !*e->exec) return;

    GError *err = NULL;
    if (!g_spawn_command_line_async(e->exec, &err)) {
        log_error("failed to launch '%s': %s", e->name, err->message);
        g_error_free(err);
    } else {
        log_info("launched: %s", e->name);
    }
}

static void launcher_hide(void) {
    gtk_widget_set_visible(GTK_WIDGET(g_state->win), false);
    g_state->visible = false;
    gtk_editable_set_text(GTK_EDITABLE(g_state->search_entry), "");
}

static void on_row_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box; (void)data;
    AppEntry *e = g_object_get_data(G_OBJECT(row), "app-entry");
    if (e) launch_app(e);
    launcher_hide();
}

// grid mode: clicking a FlowBox child button
static void on_grid_app_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AppEntry *e = data;
    launch_app(e);
    launcher_hide();
}

static void populate_spotlight(const char *query) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(g_state->results_box)) != NULL)
        gtk_list_box_remove(GTK_LIST_BOX(g_state->results_box), child);

    if (!g_state->all_apps) return;

    GList *results = apps_search(g_state->all_apps, query);
    int count = 0;

    for (GList *l = results; l && count < MAX_RESULTS; l = l->next, count++) {
        AppEntry *e = l->data;

        GtkWidget *row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_start(row_box, 10);
        gtk_widget_set_margin_end(row_box, 10);
        gtk_widget_set_margin_top(row_box, 7);
        gtk_widget_set_margin_bottom(row_box, 7);

        GtkWidget *icon = gtk_image_new_from_icon_name(e->icon);
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
        gtk_box_append(GTK_BOX(row_box), icon);

        GtkWidget *text_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        GtkWidget *name_label = gtk_label_new(e->name);
        gtk_widget_set_halign(name_label, GTK_ALIGN_START);
        gtk_widget_add_css_class(name_label, "launcher-app-name");
        gtk_box_append(GTK_BOX(text_box), name_label);

        if (e->generic_name && *e->generic_name
            && g_strcmp0(e->generic_name, e->name) != 0)
        {
            GtkWidget *sub = gtk_label_new(e->generic_name);
            gtk_widget_set_halign(sub, GTK_ALIGN_START);
            gtk_widget_add_css_class(sub, "launcher-app-sub");
            gtk_box_append(GTK_BOX(text_box), sub);
        }

        gtk_box_append(GTK_BOX(row_box), text_box);

        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), row_box);
        g_object_set_data(G_OBJECT(row), "app-entry", e);
        gtk_list_box_append(GTK_LIST_BOX(g_state->results_box), row);
    }

    g_list_free(results);
}

static void populate_grid(const char *query) {
    // remove all current children from the FlowBox
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(g_state->results_box)) != NULL)
        gtk_flow_box_remove(GTK_FLOW_BOX(g_state->results_box), child);

    if (!g_state->all_apps) return;

    GList *results = apps_search(g_state->all_apps, query);
    int count = 0;
    int icon_sz = g_state->icon_size > 0 ? g_state->icon_size : 48;

    for (GList *l = results; l && count < MAX_GRID_RESULTS; l = l->next, count++) {
        AppEntry *e = l->data;

        // each grid cell: icon above name, as a flat button
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "launcher-grid-item");
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_set_size_request(btn, icon_sz + 20, icon_sz + 36);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_grid_app_clicked), e);

        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        gtk_widget_set_halign(col, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(col, GTK_ALIGN_CENTER);

        GtkWidget *icon = gtk_image_new_from_icon_name(e->icon);
        gtk_image_set_pixel_size(GTK_IMAGE(icon), icon_sz);
        gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(col), icon);

        GtkWidget *lbl = gtk_label_new(e->name);
        gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
        gtk_label_set_max_width_chars(GTK_LABEL(lbl), 10);
        gtk_label_set_lines(GTK_LABEL(lbl), 2);
        gtk_label_set_wrap(GTK_LABEL(lbl), true);
        gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
        gtk_widget_set_halign(lbl, GTK_ALIGN_CENTER);
        gtk_widget_add_css_class(lbl, "launcher-grid-label");
        gtk_box_append(GTK_BOX(col), lbl);

        gtk_button_set_child(GTK_BUTTON(btn), col);
        gtk_flow_box_insert(GTK_FLOW_BOX(g_state->results_box), btn, -1);
    }

    g_list_free(results);
}

static void populate_results(const char *query) {
    if (g_state->style == LAUNCHER_STYLE_GRID)
        populate_grid(query);
    else
        populate_spotlight(query);
}

static void on_search_changed(GtkSearchEntry *entry, gpointer data) {
    (void)data;
    populate_results(gtk_editable_get_text(GTK_EDITABLE(entry)));
}

static gboolean on_key_press(GtkEventControllerKey *ctrl,
    guint keyval, guint keycode, GdkModifierType mods, gpointer data)
{
    (void)ctrl; (void)keycode; (void)mods; (void)data;

    if (keyval == GDK_KEY_Escape) {
        gtk_widget_set_visible(GTK_WIDGET(g_state->win), false);
        g_state->visible = false;
        gtk_editable_set_text(GTK_EDITABLE(g_state->search_entry), "");
        return GDK_EVENT_STOP;
    }

    // pass arrows to the listbox for keyboard navigation
    if (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up) {
        gtk_widget_grab_focus(g_state->results_box);
        return GDK_EVENT_PROPAGATE;
    }

    return GDK_EVENT_PROPAGATE;
}

// --- window setup ---

static void on_launcher_focus_change(GtkWindow *win, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    // if the window is no longer active (focus moved elsewhere), hide it
    if (!gtk_window_is_active(win) && g_state && g_state->visible) {
        g_state->visible = false;
        gtk_widget_set_visible(GTK_WIDGET(win), false);
        if (g_state->search_entry)
            gtk_editable_set_text(GTK_EDITABLE(g_state->search_entry), "");
    }
}

static void build_launcher_window(GtkApplication *app) {
    // launcher CSS from frontend-design review — no hardcoded colors
    static const char LAUNCHER_CSS[] =
        "window.launcher {"
        "  background-color: @theme_base_color;"
        "  border-radius: 14px;"
        "  border: none;"
        "}"

        // search: weight 300, hairline underline separator
        "window.launcher .launcher-search {"
        "  all: unset;"
        "  font-size: 22px;"
        "  font-weight: 300;"
        "  padding: 18px 20px 14px 20px;"
        "  color: @theme_fg_color;"
        "  caret-color: @theme_selected_bg_color;"
        "  border-bottom: 1.5px solid alpha(@theme_fg_color, 0.08);"
        "  letter-spacing: 0.3px;"
        "  display: block;"
        "}"
        "window.launcher .launcher-search placeholder {"
        "  color: alpha(@theme_fg_color, 0.28);"
        "}"

        // spotlight: listbox
        "window.launcher listbox {"
        "  background: transparent;"
        "  border: none;"
        "  padding: 8px 10px 10px 10px;"
        "}"
        "window.launcher listbox > row {"
        "  all: unset;"
        "  display: block;"
        "  border-radius: 10px;"
        "  padding: 9px 12px;"
        "  margin: 2px 0;"
        "  transition: background-color 80ms ease;"
        "  cursor: default;"
        "}"
        "window.launcher listbox > row:hover {"
        "  background-color: alpha(@theme_fg_color, 0.07);"
        "}"
        "window.launcher listbox > row:selected {"
        "  background-color: @theme_selected_bg_color;"
        "}"

        // app name and subtitle
        "window.launcher .launcher-app-name {"
        "  font-size: 14px;"
        "  font-weight: 500;"
        "  color: @theme_fg_color;"
        "  letter-spacing: 0.1px;"
        "}"
        "window.launcher .launcher-app-sub {"
        "  font-size: 11.5px;"
        "  color: @theme_fg_color;"
        "  opacity: 0.50;"
        "  margin-top: 1px;"
        "}"
        "window.launcher listbox > row:selected .launcher-app-name {"
        "  color: @theme_selected_fg_color;"
        "}"
        "window.launcher listbox > row:selected .launcher-app-sub {"
        "  color: @theme_selected_fg_color;"
        "  opacity: 0.75;"
        "}"

        // grid mode
        "window.launcher flowbox {"
        "  background: transparent;"
        "  border: none;"
        "  padding: 12px;"
        "}"
        "window.launcher flowboxchild { all: unset; display: block; }"
        "window.launcher .launcher-grid-item {"
        "  all: unset;"
        "  display: block;"
        "  border-radius: 12px;"
        "  padding: 12px 8px 10px 8px;"
        "  cursor: default;"
        "  transition: background-color 100ms ease;"
        "  min-width: 80px;"
        "}"
        "window.launcher .launcher-grid-item:hover {"
        "  background-color: alpha(@theme_fg_color, 0.08);"
        "}"
        "window.launcher .launcher-grid-item:active {"
        "  background-color: alpha(@theme_selected_bg_color, 0.20);"
        "}"
        "window.launcher .launcher-grid-label {"
        "  font-size: 11px;"
        "  color: @theme_fg_color;"
        "  margin-top: 8px;"
        "  line-height: 1.35;"
        "}"
        ;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, LAUNCHER_CSS);

    g_state->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(g_state->win, "obwl-launcher");
    gtk_window_set_decorated(g_state->win, false);
    gtk_window_set_default_size(g_state->win, 560, -1);
    gtk_widget_add_css_class(GTK_WIDGET(g_state->win), "launcher");

    /* APPLICATION priority - theme variables (@theme_base_color etc.) resolve
     * from the GTK theme at THEME priority (200), so we can reference them here */
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_state->win)),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    // layer shell - centered overlay, no exclusive zone
    gtk_layer_init_for_window(g_state->win);
    gtk_layer_set_layer(g_state->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_state->win, "obwl-launcher");
    gtk_layer_set_exclusive_zone(g_state->win, -1);
    // ON_DEMAND lets clicks outside reach the compositor - we close on focus-out
    gtk_layer_set_keyboard_mode(g_state->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    gtk_layer_set_anchor(g_state->win, GTK_LAYER_SHELL_EDGE_TOP, true);
    gtk_layer_set_margin(g_state->win, GTK_LAYER_SHELL_EDGE_TOP, 120);

    // read launcher style from panel.toml
    const char *cfg_path = config_path("panel.toml");
    toml_table_t *pcfg = config_load(cfg_path);
    toml_table_t *lcfg = config_table(pcfg, "launcher");
    const char *style_str = config_str(lcfg, "style", "spotlight");
    g_state->style = strcmp(style_str, "grid") == 0
        ? LAUNCHER_STYLE_GRID : LAUNCHER_STYLE_SPOTLIGHT;
    g_state->icon_size = (int)config_int(lcfg, "icon_size", 48);
    config_free(pcfg);

    bool is_grid = (g_state->style == LAUNCHER_STYLE_GRID);

    // grid mode is wider and shows from top without margin
    if (is_grid) {
        gtk_window_set_default_size(g_state->win, 680, -1);
        gtk_layer_set_margin(g_state->win, GTK_LAYER_SHELL_EDGE_TOP, 60);
    }

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    g_state->search_entry = gtk_search_entry_new();
    gtk_widget_add_css_class(g_state->search_entry, "launcher-search");
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(g_state->search_entry),
        is_grid ? "Search apps..." : "Search apps...");
    g_signal_connect(g_state->search_entry, "search-changed",
        G_CALLBACK(on_search_changed), NULL);
    gtk_box_append(GTK_BOX(vbox), g_state->search_entry);

    if (is_grid) {
        // grid mode: GtkFlowBox with icon+label cells
        g_state->results_box = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(g_state->results_box),
            GTK_SELECTION_NONE);
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(g_state->results_box), true);
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(g_state->results_box), 4);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(g_state->results_box), 6);
        gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(g_state->results_box), 4);
        gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(g_state->results_box), 4);
        gtk_widget_set_margin_start(g_state->results_box, 8);
        gtk_widget_set_margin_end(g_state->results_box, 8);
        gtk_widget_set_margin_top(g_state->results_box, 8);
        gtk_widget_set_margin_bottom(g_state->results_box, 8);
    } else {
        // spotlight mode: GtkListBox
        g_state->results_box = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_state->results_box),
            GTK_SELECTION_BROWSE);
        g_signal_connect(g_state->results_box, "row-activated",
            G_CALLBACK(on_row_activated), NULL);
    }

    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_size_request(scroll, -1, is_grid ? 480 : 420);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), g_state->results_box);
    gtk_box_append(GTK_BOX(vbox), scroll);

    gtk_window_set_child(g_state->win, vbox);

    // keyboard handler on the whole window
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key_press), NULL);
    gtk_widget_add_controller(GTK_WIDGET(g_state->win), key);

    // close when the window loses focus (user clicked outside)
    g_signal_connect(g_state->win, "notify::is-active",
        G_CALLBACK(on_launcher_focus_change), NULL);

    // don't show yet - wait for Toggle/Show
}

// --- DBus service ---

static void show_launcher(void) {
    if (g_state->visible) return;
    g_state->visible = true;
    gtk_widget_set_visible(GTK_WIDGET(g_state->win), true);
    gtk_window_present(g_state->win);
    gtk_widget_grab_focus(g_state->search_entry);
    populate_results("");
}

static void hide_launcher(void) {
    if (!g_state->visible) return;
    g_state->visible = false;
    gtk_widget_set_visible(GTK_WIDGET(g_state->win), false);
    gtk_editable_set_text(GTK_EDITABLE(g_state->search_entry), "");
}

static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)params; (void)data;

    if (strcmp(method, "Show") == 0) {
        show_launcher();
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "Hide") == 0) {
        hide_launcher();
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "Toggle") == 0) {
        if (g_state->visible) hide_launcher(); else show_launcher();
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else if (strcmp(method, "SetCursorTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-cursor-theme-name", name, NULL);
        g_dbus_method_invocation_return_value(inv, NULL);
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "Unknown method: %s", method);
    }
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Launcher'>"
    "    <method name='Show'/>"
    "    <method name='Hide'/>"
    "    <method name='Toggle'/>"
    "    <method name='SetTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "    <method name='SetIconTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "    <method name='SetCursorTheme'>"
    "      <arg type='s' name='theme_name' direction='in'/>"
    "    </method>"
    "  </interface>"
    "</node>";

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    g_state = g_new0(LauncherState, 1);
    g_state->app = app;

    build_launcher_window(app);

    // scan apps in background so startup is instant
    g_state->all_apps = apps_scan();

    GDBusConnection *conn = g_application_get_dbus_connection(G_APPLICATION(app));
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, "/org/obwl/Launcher",
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("register: %s", err->message); g_error_free(err); }
    log_info("DBus interface registered");

    g_application_hold(G_APPLICATION(app));
    log_info("launcher started");
}

// dbus toggle helper
static int send_dbus_toggle(const char *method) {
    GError *err = NULL;
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (!bus) {
        fprintf(stderr, "obwl-launcher: %s\n", err ? err->message : "no bus");
        return 1;
    }
    g_dbus_connection_call_sync(bus,
        "org.obwl.Launcher", "/org/obwl/Launcher", "org.obwl.Launcher",
        method, NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
    if (err) {
        fprintf(stderr, "obwl-launcher: %s\n", err->message);
        return 1;
    }
    return 0;
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("launcher", LOG_INFO);

    // obwl-launchctl toggle/show/hide - send to running instance and exit
    if (argc >= 2) {
        const char *cmd = argv[1];
        if (strcmp(cmd, "toggle") == 0) return send_dbus_toggle("Toggle");
        if (strcmp(cmd, "show")   == 0) return send_dbus_toggle("Show");
        if (strcmp(cmd, "hide")   == 0) return send_dbus_toggle("Hide");
    }

    GtkApplication *app = gtk_application_new("org.obwl.Launcher",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);

    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
