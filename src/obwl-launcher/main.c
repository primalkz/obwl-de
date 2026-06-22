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
    GtkWidget      *scroll;  // scrolled window holding results_box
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

// forward declarations needed by on_toggle_mode
static void populate_results(const char *query);
static void rebuild_results_box(void);  // creates the right widget for current style

// mode toggle: persists to panel.toml and rebuilds results live
static void on_toggle_mode(GtkButton *btn, gpointer data) {
    (void)data;
    if (g_state->style == LAUNCHER_STYLE_SPOTLIGHT)
        g_state->style = LAUNCHER_STYLE_GRID;
    else
        g_state->style = LAUNCHER_STYLE_SPOTLIGHT;

    // persist style - replace only the "style = ..." line inside [launcher]
    const char *new_style = g_state->style == LAUNCHER_STYLE_GRID ? "grid" : "spotlight";
    char *contents = NULL;
    g_file_get_contents(config_path("panel.toml"), &contents, NULL, NULL);
    if (contents) {
        GString *out = g_string_new("");
        char **lines = g_strsplit(contents, "\n", -1);
        bool in_launcher = false, wrote = false;
        for (int i = 0; lines[i]; i++) {
            char *s = g_strstrip(g_strdup(lines[i]));
            if (strcmp(s, "[launcher]") == 0)       in_launcher = true;
            else if (s[0] == '[' && s[1] != 0)      in_launcher = false;
            if (in_launcher && !wrote &&
                g_str_has_prefix(s, "style") && (s[5] == ' ' || s[5] == '=')) {
                g_string_append_printf(out, "style     = \"%s\"\n", new_style);
                wrote = true;
            } else {
                g_string_append_printf(out, "%s\n", lines[i]);
            }
            g_free(s);
        }
        g_file_set_contents(config_path("panel.toml"), out->str, -1, NULL);
        g_strfreev(lines);
        g_free(contents);
        g_string_free(out, true);
    }

    // update active class on sibling buttons
    GtkWidget *bar = gtk_widget_get_parent(GTK_WIDGET(btn));
    GtkWidget *ch  = gtk_widget_get_first_child(bar);
    while (ch) {
        if (GTK_IS_BUTTON(ch)) {
            const char *mode = g_object_get_data(G_OBJECT(ch), "launcher-mode");
            bool active = mode && (
                (g_state->style == LAUNCHER_STYLE_SPOTLIGHT && strcmp(mode, "spotlight") == 0) ||
                (g_state->style == LAUNCHER_STYLE_GRID      && strcmp(mode, "grid") == 0));
            if (active) gtk_widget_add_css_class(ch, "active");
            else        gtk_widget_remove_css_class(ch, "active");
        }
        ch = gtk_widget_get_next_sibling(ch);
    }

    /* results_box type differs per mode (GtkListBox vs GtkFlowBox) -
     * must rebuild it rather than reuse, otherwise calling flow_box_remove
     * on a list_box or vice versa crashes immediately */
    rebuild_results_box();
    populate_results(gtk_editable_get_text(GTK_EDITABLE(g_state->search_entry)));
    gtk_widget_grab_focus(g_state->search_entry);
}

static GtkWidget *make_mode_toggle_bar(void) {
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);

    const char *modes[] = { "spotlight",         "grid"              };
    const char *icons[] = { "view-list-symbolic", "view-grid-symbolic"};
    for (int i = 0; i < 2; i++) {
        GtkWidget *b = gtk_button_new();
        gtk_widget_add_css_class(b, "launcher-mode-btn");
        GtkWidget *ic = gtk_image_new_from_icon_name(icons[i]);
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
        gtk_button_set_child(GTK_BUTTON(b), ic);
        g_object_set_data(G_OBJECT(b), "launcher-mode", (gpointer)modes[i]);
        g_signal_connect(b, "clicked", G_CALLBACK(on_toggle_mode), NULL);
        if ((i == 0 && g_state->style == LAUNCHER_STYLE_SPOTLIGHT) ||
            (i == 1 && g_state->style == LAUNCHER_STYLE_GRID))
            gtk_widget_add_css_class(b, "active");
        gtk_box_append(GTK_BOX(bar), b);
    }
    return bar;
}

static void rebuild_results_box(void) {
    bool is_grid = (g_state->style == LAUNCHER_STYLE_GRID);

    if (g_state->results_box)
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(g_state->scroll), NULL);

    if (is_grid) {
        g_state->results_box = gtk_flow_box_new();
        gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(g_state->results_box), GTK_SELECTION_NONE);
        gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(g_state->results_box), true);
        gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(g_state->results_box), 4);
        gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(g_state->results_box), 6);
        gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(g_state->results_box), 8);
        gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(g_state->results_box), 8);
        /* without valign=START the flowbox centers items vertically inside
         * the fixed-height scroll window when there are few results */
        gtk_widget_set_valign(g_state->results_box, GTK_ALIGN_START);
        gtk_widget_set_halign(g_state->results_box, GTK_ALIGN_FILL);
    } else {
        g_state->results_box = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_state->results_box), GTK_SELECTION_BROWSE);
        g_signal_connect(g_state->results_box, "row-activated",
            G_CALLBACK(on_row_activated), NULL);
        gtk_widget_set_valign(g_state->results_box, GTK_ALIGN_START);
    }

    gtk_widget_set_size_request(g_state->scroll, -1, is_grid ? 480 : 420);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(g_state->scroll), g_state->results_box);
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
        gtk_widget_set_margin_start(row_box,  2);
        gtk_widget_set_margin_end(row_box,    2);

        // icon with rounded background pill
        GtkWidget *icon_bg = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(icon_bg, "launcher-icon-bg");
        gtk_widget_set_halign(icon_bg, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(icon_bg, GTK_ALIGN_CENTER);
        GtkWidget *icon = gtk_image_new_from_icon_name(e->icon);
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 28);
        gtk_box_append(GTK_BOX(icon_bg), icon);
        gtk_box_append(GTK_BOX(row_box), icon_bg);

        // name + subtitle
        GtkWidget *text_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(text_box, true);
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

        // enter hint - only visible on selected row via CSS opacity
        GtkWidget *hint = gtk_label_new("⏎");
        gtk_widget_add_css_class(hint, "launcher-hint");
        gtk_widget_set_valign(hint, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(row_box), hint);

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
    int icon_sz = g_state->icon_size > 0 ? g_state->icon_size : 56;

    for (GList *l = results; l && count < MAX_GRID_RESULTS; l = l->next, count++) {
        AppEntry *e = l->data;

        // each grid cell: icon above name, as a flat button
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "launcher-grid-item");
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_set_size_request(btn, icon_sz + 20, icon_sz + 36);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_grid_app_clicked), e);

        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_set_halign(col, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(col, GTK_ALIGN_CENTER);

        // icon inside a rounded background box - homescreen feel
        GtkWidget *icon_bg = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(icon_bg, "launcher-grid-icon-bg");
        gtk_widget_set_halign(icon_bg, GTK_ALIGN_CENTER);
        GtkWidget *icon = gtk_image_new_from_icon_name(e->icon);
        gtk_image_set_pixel_size(GTK_IMAGE(icon), icon_sz);
        gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(icon_bg), icon);
        gtk_box_append(GTK_BOX(col), icon_bg);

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
    // launcher CSS - frontend-design reviewed, all @theme_* variables
    static const char LAUNCHER_CSS[] =
        "window.launcher {"
        "  background-color: @theme_base_color;"
        "  border-radius: 14px;"
        "}"
        // search area: subtle gradient from base
        "window.launcher .launcher-search-area {"
        "  background: linear-gradient(to bottom,"
        "    alpha(@theme_fg_color, 0.03) 0%,"
        "    alpha(@theme_fg_color, 0.00) 100%);"
        "  border-radius: 14px 14px 0 0;"
        "  padding: 0 12px;"
        "}"
        "window.launcher .launcher-search {"
        "  all: unset;"
        "  font-size: 20px;"
        "  font-weight: 400;"
        /* left: 10px gives space after the search icon. GtkSearchEntry's
         * internal icon is ~18px wide; 10px left push separates it from text */
        "  padding: 16px 4px 14px 10px;"
        "  color: @theme_fg_color;"
        "  caret-color: @theme_selected_bg_color;"
        "}"
        "window.launcher .launcher-search placeholder {"
        "  color: alpha(@theme_fg_color, 0.25);"
        "}"
        // 1px divider between search and results
        "window.launcher .launcher-divider {"
        "  background: alpha(@theme_fg_color, 0.07);"
        "  min-height: 1px;"
        "  margin: 0 14px;"
        "}"
        // mode toggle buttons
        "window.launcher .launcher-mode-btn {"
        "  all: unset;"
        "  border-radius: 6px;"
        "  padding: 5px 6px;"
        "  color: alpha(@theme_fg_color, 0.40);"
        "  transition: background-color 80ms ease;"
        "}"
        "window.launcher .launcher-mode-btn:hover {"
        "  background: alpha(@theme_fg_color, 0.10);"
        "  color: @theme_fg_color;"
        "}"
        "window.launcher .launcher-mode-btn.active {"
        "  background: alpha(@theme_selected_bg_color, 0.18);"
        "  color: @theme_selected_bg_color;"
        "}"
        // spotlight listbox
        "window.launcher listbox {"
        "  background: transparent;"
        "  border: none;"
        "  padding: 8px 10px 10px;"
        "}"
        "window.launcher listbox > row {"
        "  all: unset;"
        "  border-radius: 9px;"
        "  padding: 10px 12px;"
        "  margin: 3px 0;"
        "  transition: background-color 70ms ease;"
        "}"
        "window.launcher listbox > row:hover {"
        "  background: alpha(@theme_fg_color, 0.06);"
        "}"
        "window.launcher listbox > row:selected {"
        "  background: alpha(@theme_selected_bg_color, 0.15);"
        "}"
        // icon background pill
        "window.launcher .launcher-icon-bg {"
        "  background: alpha(@theme_fg_color, 0.08);"
        "  border-radius: 9px;"
        "  min-width: 36px;"
        "  min-height: 36px;"
        "  padding: 4px;"
        "}"
        "window.launcher listbox > row:selected .launcher-icon-bg {"
        "  background: alpha(@theme_selected_bg_color, 0.20);"
        "}"
        // text
        "window.launcher .launcher-app-name {"
        "  font-size: 13.5px;"
        "  font-weight: 500;"
        "  color: @theme_fg_color;"
        "}"
        "window.launcher .launcher-app-sub {"
        "  font-size: 11px;"
        "  color: @theme_fg_color;"
        "  opacity: 0.45;"
        "  margin-top: 1px;"
        "}"
        // enter hint - opacity:0 at rest, 1 on selected row
        "window.launcher .launcher-hint {"
        "  font-size: 10px;"
        "  color: @theme_selected_bg_color;"
        "  opacity: 0;"
        "  padding: 2px 6px;"
        "  border-radius: 4px;"
        "  border: 1px solid alpha(@theme_selected_bg_color, 0.35);"
        "}"
        "window.launcher listbox > row:selected .launcher-hint {"
        "  opacity: 1;"
        "}"
        // grid
        "window.launcher flowbox {"
        "  background: transparent;"
        "  border: none;"
        "  padding: 14px 14px 16px;"
        "}"
        "window.launcher flowboxchild { all: unset; }"
        "window.launcher .launcher-grid-item {"
        "  all: unset;"
        "  border-radius: 12px;"
        "  padding: 12px 8px 10px;"
        "  min-width: 84px;"
        "  transition: background-color 80ms ease;"
        "}"
        "window.launcher .launcher-grid-item:hover {"
        "  background: alpha(@theme_fg_color, 0.07);"
        "}"
        "window.launcher .launcher-grid-icon-bg {"
        "  background: alpha(@theme_fg_color, 0.09);"
        "  border-radius: 14px;"
        "  min-width: 56px;"
        "  min-height: 56px;"
        "  padding: 4px;"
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

    // search bar row: entry + mode toggle buttons side by side
    GtkWidget *search_area = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(search_area, "launcher-search-area");

    g_state->search_entry = gtk_search_entry_new();
    gtk_widget_add_css_class(g_state->search_entry, "launcher-search");
    gtk_widget_set_hexpand(g_state->search_entry, true);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(g_state->search_entry),
        "Search apps...");
    g_signal_connect(g_state->search_entry, "search-changed",
        G_CALLBACK(on_search_changed), NULL);
    gtk_box_append(GTK_BOX(search_area), g_state->search_entry);

    // mode toggle: list/grid buttons in the search bar corner
    GtkWidget *toggle_bar = make_mode_toggle_bar();
    gtk_widget_set_valign(toggle_bar, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_end(toggle_bar, 8);
    gtk_box_append(GTK_BOX(search_area), toggle_bar);

    gtk_box_append(GTK_BOX(vbox), search_area);

    // 1px separator line between search and results
    GtkWidget *divider = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(divider, "launcher-divider");
    gtk_box_append(GTK_BOX(vbox), divider);

    // create scroll first so rebuild_results_box can use it
    g_state->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_state->scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    g_state->results_box = NULL;
    rebuild_results_box();  // creates the right box type for current style
    gtk_box_append(GTK_BOX(vbox), g_state->scroll);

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
