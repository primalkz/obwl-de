#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <glib-unix.h>
#include <malloc.h>

#include "apps.h"
#include "../common/layer.h"
#include "../common/log.h"
#include "../common/config.h"
#include "../common/ipc.h"

// past this the list is just noise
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

    // replace only the style line inside [launcher]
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

    // the box type differs per mode so rebuild it, reusing one across
    // modes means calling flow_box_remove on a list_box
    rebuild_results_box();
    populate_results(gtk_editable_get_text(GTK_EDITABLE(g_state->search_entry)));
    gtk_widget_grab_focus(g_state->search_entry);
}

static GtkWidget *make_mode_toggle_bar(void) {
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_widget_add_css_class(bar, "launcher-mode-bar");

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

static GtkWidget *empty_label(void) {
    GtkWidget *l = gtk_label_new("No apps match your search");
    gtk_widget_add_css_class(l, "launcher-empty");
    return l;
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
        // without START the flowbox centers itself when results are few
        gtk_widget_set_valign(g_state->results_box, GTK_ALIGN_START);
        gtk_widget_set_halign(g_state->results_box, GTK_ALIGN_FILL);
    } else {
        g_state->results_box = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_state->results_box), GTK_SELECTION_BROWSE);
        g_signal_connect(g_state->results_box, "row-activated",
            G_CALLBACK(on_row_activated), NULL);
        gtk_widget_set_valign(g_state->results_box, GTK_ALIGN_START);
        gtk_list_box_set_placeholder(GTK_LIST_BOX(g_state->results_box), empty_label());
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

        GtkWidget *row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);

        GtkWidget *icon = gtk_image_new_from_icon_name(e->icon);
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
        gtk_box_append(GTK_BOX(row_box), icon);

        GtkWidget *text_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        gtk_widget_set_hexpand(text_box, true);
        gtk_widget_set_valign(text_box, GTK_ALIGN_CENTER);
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

        GtkWidget *hint = gtk_label_new("⏎");
        gtk_widget_add_css_class(hint, "launcher-hint");
        gtk_widget_set_valign(hint, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(row_box), hint);

        GtkWidget *row = gtk_list_box_row_new();
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), row_box);
        g_object_set_data(G_OBJECT(row), "app-entry", e);
        gtk_list_box_append(GTK_LIST_BOX(g_state->results_box), row);
    }

    GtkListBoxRow *first = gtk_list_box_get_row_at_index(
        GTK_LIST_BOX(g_state->results_box), 0);
    if (first)
        gtk_list_box_select_row(GTK_LIST_BOX(g_state->results_box), first);

    g_list_free(results);
}

static void populate_grid(const char *query) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(g_state->results_box)) != NULL)
        gtk_flow_box_remove(GTK_FLOW_BOX(g_state->results_box), child);

    if (!g_state->all_apps) return;

    GList *results = apps_search(g_state->all_apps, query);
    int count = 0;
    int icon_sz = g_state->icon_size > 0 ? g_state->icon_size : 48;

    for (GList *l = results; l && count < MAX_GRID_RESULTS; l = l->next, count++) {
        AppEntry *e = l->data;

        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "launcher-grid-item");
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_set_size_request(btn, icon_sz + 20, icon_sz + 36);
        g_signal_connect(btn, "clicked", G_CALLBACK(on_grid_app_clicked), e);

        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        // top aligned so a two line name does not push its row's icons apart
        gtk_widget_set_valign(col, GTK_ALIGN_START);
        gtk_widget_set_halign(col, GTK_ALIGN_CENTER);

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
    // one column so the message centers
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(g_state->results_box), count ? 4 : 1);
    if (!count)
        gtk_flow_box_insert(GTK_FLOW_BOX(g_state->results_box), empty_label(), -1);

    g_list_free(results);
}

// a fresh install has to show up without a session restart
static void on_apps_changed(GAppInfoMonitor *m, gpointer data) {
    (void)m; (void)data;
    if (!g_state || !g_state->all_apps) return;  // not built yet so the first open scans
    apps_list_free(g_state->all_apps);
    g_state->all_apps = apps_scan();
    if (g_state->visible)
        populate_results(gtk_editable_get_text(GTK_EDITABLE(g_state->search_entry)));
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

static void on_search_activate(GtkSearchEntry *entry, gpointer data) {
    (void)entry; (void)data;

    if (g_state->style == LAUNCHER_STYLE_GRID) {
        GtkWidget *first = gtk_widget_get_first_child(g_state->results_box);
        if (first)
            gtk_widget_activate(gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(first)));
        return;
    }

    GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g_state->results_box));
    if (row)
        on_row_activated(GTK_LIST_BOX(g_state->results_box), row, NULL);
}

static int focused_result(GtkWidget **cur_out) {
    bool grid = GTK_IS_FLOW_BOX(g_state->results_box);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(g_state->win));
    GtkWidget *cur = focus ? gtk_widget_get_ancestor(focus,
        grid ? GTK_TYPE_FLOW_BOX_CHILD : GTK_TYPE_LIST_BOX_ROW) : NULL;
    if (cur_out) *cur_out = cur;
    if (!cur) return -1;
    return grid ? gtk_flow_box_child_get_index(GTK_FLOW_BOX_CHILD(cur))
                : gtk_list_box_row_get_index(GTK_LIST_BOX_ROW(cur));
}

// anything off either end lands back in the search box so focus always cycles
static void focus_result(GtkWidget *next) {
    if (!next) {
        gtk_widget_grab_focus(g_state->search_entry);
    } else if (GTK_IS_FLOW_BOX_CHILD(next)) {
        // the capture handler eats the key before gtk marks focus visible
        gtk_window_set_focus_visible(g_state->win, true);
        gtk_widget_grab_focus(gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(next)));
    } else {
        gtk_list_box_select_row(GTK_LIST_BOX(g_state->results_box), GTK_LIST_BOX_ROW(next));
        gtk_widget_grab_focus(next);
    }
}

static GtkWidget *result_at(int idx) {
    GtkWidget *box = g_state->results_box;
    if (idx < 0) return NULL;
    return GTK_IS_FLOW_BOX(box)
        ? GTK_WIDGET(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(box), idx))
        : GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(box), idx));
}

// the cell above or below found by position since rows reflow
static GtkWidget *grid_vertical(GtkWidget *cur, int dir) {
    graphene_rect_t r;
    if (!gtk_widget_compute_bounds(cur, g_state->results_box, &r)) return NULL;
    double y = dir > 0 ? r.origin.y + r.size.height + 9 : r.origin.y - 9;
    return GTK_WIDGET(gtk_flow_box_get_child_at_pos(GTK_FLOW_BOX(g_state->results_box),
        r.origin.x + r.size.width / 2, y));
}

static gboolean on_key_press(GtkEventControllerKey *ctrl,
    guint keyval, guint keycode, GdkModifierType mods, gpointer data)
{
    (void)ctrl; (void)keycode; (void)data;

    if (keyval == GDK_KEY_Escape) {
        gtk_widget_set_visible(GTK_WIDGET(g_state->win), false);
        g_state->visible = false;
        gtk_editable_set_text(GTK_EDITABLE(g_state->search_entry), "");
        return GDK_EVENT_STOP;
    }

    GtkWidget *cur = NULL;
    int idx = focused_result(&cur);
    bool grid = GTK_IS_FLOW_BOX(g_state->results_box);

    if (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab) {
        int dir = keyval == GDK_KEY_Tab ? 1 : -1;
        focus_result(idx < 0 && dir < 0 ? NULL : result_at(idx < 0 ? 0 : idx + dir));
        return GDK_EVENT_STOP;
    }

    if (grid && (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up)) {
        int dir = keyval == GDK_KEY_Down ? 1 : -1;
        if (cur) {
            GtkWidget *next = grid_vertical(cur, dir);
            if (next || dir < 0) focus_result(next);
        } else if (dir > 0) {
            focus_result(result_at(0));
        }
        return GDK_EVENT_STOP;
    }

    // in the search box left and right still move the text cursor
    if (grid && cur && (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right)) {
        focus_result(result_at(idx + (keyval == GDK_KEY_Right ? 1 : -1)));
        return GDK_EVENT_STOP;
    }

    if (!grid && (keyval == GDK_KEY_Down || keyval == GDK_KEY_Up)) {
        gtk_widget_grab_focus(g_state->results_box);
        return GDK_EVENT_PROPAGATE;
    }

    // typing while an app is focused keeps searching instead of going nowhere
    gunichar ch = gdk_keyval_to_unicode(keyval);
    bool plain = !(mods & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK));
    if (cur && plain && (keyval == GDK_KEY_BackSpace || (ch && g_unichar_isprint(ch)))) {
        GtkEditable *e = GTK_EDITABLE(g_state->search_entry);
        gtk_widget_grab_focus(g_state->search_entry);
        int len = g_utf8_strlen(gtk_editable_get_text(e), -1);
        if (keyval == GDK_KEY_BackSpace) {
            if (len) gtk_editable_delete_text(e, len - 1, len);
        } else {
            char buf[8];
            int pos = len;
            buf[g_unichar_to_utf8(ch, buf)] = 0;
            gtk_editable_insert_text(e, buf, -1, &pos);
        }
        gtk_editable_set_position(e, -1);
        return GDK_EVENT_STOP;
    }

    return GDK_EVENT_PROPAGATE;
}


static void on_launcher_focus_change(GtkWindow *win, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    if (!gtk_window_is_active(win) && g_state && g_state->visible) {
        g_state->visible = false;
        gtk_widget_set_visible(GTK_WIDGET(win), false);
        if (g_state->search_entry)
            gtk_editable_set_text(GTK_EDITABLE(g_state->search_entry), "");
    }
}

static void build_launcher_window(GtkApplication *app) {
    static const char LAUNCHER_CSS[] =
        "window.launcher, window.launcher.background, window.launcher.csd { background: none; border: none; box-shadow: none; }"
        ".launcher-card {"
        "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
        "  border-radius: 16px;"
        "  border: 1px solid alpha(@theme_fg_color, 0.12);"
        "  box-shadow: 0 8px 16px -4px rgba(0, 0, 0, 0.40),"
        "              0 2px 4px rgba(0, 0, 0, 0.20),"
        "              inset 0 1px 0 alpha(@theme_fg_color, 0.06);"
        "}"
        "window.launcher .launcher-search-area {"
        "  padding: 0 12px;"
        "}"
        "window.launcher .launcher-search {"
        "  all: unset;"
        "  font-size: 1.35em;"
        "  padding: 16px 4px 16px 8px;"
        "  color: @theme_fg_color;"
        "  caret-color: @theme_fg_color;"
        "}"
        // all: unset drops the gap between the search icon and the text
        "window.launcher .launcher-search > image:first-child { margin-right: 12px; opacity: 0.5; }"
        "window.launcher .launcher-search placeholder {"
        "  color: alpha(@theme_fg_color, 0.35);"
        "}"
        "window.launcher .launcher-divider {"
        "  background: alpha(@theme_fg_color, 0.08);"
        "  min-height: 1px;"
        "}"
        "window.launcher .launcher-mode-bar {"
        "  background: alpha(@theme_fg_color, 0.06);"
        "  border-radius: 8px;"
        "  padding: 2px;"
        "}"
        "window.launcher .launcher-mode-btn {"
        "  all: unset;"
        "  border-radius: 6px;"
        "  padding: 4px 6px;"
        "  color: alpha(@theme_fg_color, 0.50);"
        "  transition: background-color 100ms ease, color 100ms ease;"
        "}"
        "window.launcher .launcher-mode-btn:hover {"
        "  color: @theme_fg_color;"
        "}"
        "window.launcher .launcher-mode-btn.active {"
        "  background: mix(@theme_bg_color, @theme_fg_color, 0.14);"
        "  color: @theme_fg_color;"
        "  box-shadow: 0 1px 2px rgba(0, 0, 0, 0.16);"
        "}"
        "window.launcher list {"
        "  background: transparent;"
        "  border: none;"
        "  padding: 8px;"
        "}"
        "window.launcher list > row {"
        "  all: unset;"
        "  border-radius: 8px;"
        "  padding: 8px 10px;"
        "  transition: background-color 100ms ease;"
        "}"
        "window.launcher list > row:hover {"
        "  background: alpha(@theme_fg_color, 0.05);"
        "}"
        "window.launcher list > row:selected {"
        "  background: alpha(@theme_fg_color, 0.08);"
        "}"
        "window.launcher .launcher-app-name {"
        "  font-size: 1rem;"
        "  font-weight: 500;"
        "  color: @theme_fg_color;"
        "}"
        "window.launcher .launcher-app-sub {"
        "  font-size: 0.93rem;"
        "  color: alpha(@theme_fg_color, 0.55);"
        "}"
        "window.launcher .launcher-hint {"
        "  font-size: 0.86rem;"
        "  color: alpha(@theme_fg_color, 0.60);"
        "  background: alpha(@theme_fg_color, 0.08);"
        "  border-radius: 4px;"
        "  padding: 1px 6px;"
        "  opacity: 0;"
        "}"
        "window.launcher list > row:selected .launcher-hint {"
        "  opacity: 1;"
        "}"
        "window.launcher .launcher-empty {"
        "  font-size: 1rem;"
        "  color: alpha(@theme_fg_color, 0.55);"
        "  padding: 32px 16px;"
        "}"
        "window.launcher flowbox {"
        "  background: transparent;"
        "  border: none;"
        "  padding: 12px;"
        "}"
        "window.launcher flowboxchild { all: unset; }"
        "window.launcher .launcher-grid-item {"
        "  all: unset;"
        "  border-radius: 12px;"
        "  padding: 14px 8px 10px;"
        "  min-width: 84px;"
        "  transition: background-color 100ms ease;"
        "}"
        "window.launcher .launcher-grid-item:hover {"
        "  background: alpha(@theme_fg_color, 0.05);"
        "}"
        "window.launcher .launcher-grid-item:focus-visible {"
        "  background: alpha(@theme_fg_color, 0.08);"
        "}"
        "window.launcher .launcher-grid-label {"
        "  font-size: 0.93rem;"
        "  color: @theme_fg_color;"
        "  margin-top: 8px;"
        "}"
        ;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, LAUNCHER_CSS);

    g_state->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(g_state->win, "obwl-launcher");
    gtk_window_set_decorated(g_state->win, false);
    gtk_window_set_default_size(g_state->win, 560 + 2 * POPUP_PAD, -1);
    gtk_widget_add_css_class(GTK_WIDGET(g_state->win), "launcher");

    // APPLICATION priority so @theme_* resolves from the GTK theme above us
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_state->win)),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    gtk_layer_init_for_window(g_state->win);
    gtk_layer_set_layer(g_state->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_state->win, "obwl-launcher");
    gtk_layer_set_exclusive_zone(g_state->win, -1);
    // ON_DEMAND so clicks outside reach the compositor
    gtk_layer_set_keyboard_mode(g_state->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    gtk_layer_set_anchor(g_state->win, GTK_LAYER_SHELL_EDGE_TOP, true);
    gtk_layer_set_margin(g_state->win, GTK_LAYER_SHELL_EDGE_TOP, 120 - POPUP_PAD);

    const char *cfg_path = config_path("panel.toml");
    toml_table_t *pcfg = config_load(cfg_path);
    toml_table_t *lcfg = config_table(pcfg, "launcher");
    const char *style_str = config_str(lcfg, "style", "spotlight");
    g_state->style = strcmp(style_str, "grid") == 0
        ? LAUNCHER_STYLE_GRID : LAUNCHER_STYLE_SPOTLIGHT;
    g_state->icon_size = (int)config_int(lcfg, "icon_size", 48);
    config_free(pcfg);

    bool is_grid = (g_state->style == LAUNCHER_STYLE_GRID);

    if (is_grid) {
        gtk_window_set_default_size(g_state->win, 680 + 2 * POPUP_PAD, -1);
        gtk_layer_set_margin(g_state->win, GTK_LAYER_SHELL_EDGE_TOP, 60 - POPUP_PAD);
    }

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *search_area = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_add_css_class(search_area, "launcher-search-area");

    g_state->search_entry = gtk_search_entry_new();
    gtk_widget_add_css_class(g_state->search_entry, "launcher-search");
    gtk_widget_set_hexpand(g_state->search_entry, true);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(g_state->search_entry),
        "Search apps");
    g_signal_connect(g_state->search_entry, "search-changed",
        G_CALLBACK(on_search_changed), NULL);
    g_signal_connect(g_state->search_entry, "activate",
        G_CALLBACK(on_search_activate), NULL);
    gtk_box_append(GTK_BOX(search_area), g_state->search_entry);

    GtkWidget *toggle_bar = make_mode_toggle_bar();
    gtk_widget_set_valign(toggle_bar, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_end(toggle_bar, 8);
    gtk_box_append(GTK_BOX(search_area), toggle_bar);

    gtk_box_append(GTK_BOX(vbox), search_area);

    GtkWidget *divider = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(divider, "launcher-divider");
    gtk_box_append(GTK_BOX(vbox), divider);

    g_state->scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_state->scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    g_state->results_box = NULL;
    rebuild_results_box();  // creates the right box type for current style
    gtk_box_append(GTK_BOX(vbox), g_state->scroll);

    layer_popup_card(g_state->win, vbox, "launcher-card");

    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key_press), NULL);
    // capture so escape beats the search entry which eats it for stop-search
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    gtk_widget_add_controller(GTK_WIDGET(g_state->win), key);

    g_signal_connect(g_state->win, "notify::is-active",
        G_CALLBACK(on_launcher_focus_change), NULL);

}


// the window and app list cost nothing until the first open
static void ensure_launcher(void) {
    if (g_state->win) return;
    build_launcher_window(g_state->app);
    g_state->all_apps = apps_scan();
}

static void show_launcher(void) {
    if (g_state->visible) return;
    ensure_launcher();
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
    malloc_trim(0);  // give the app grid's arena back after a big search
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

    if (g_state)
        return;

    g_state = g_new0(LauncherState, 1);
    g_state->app = app;
    g_signal_connect(g_app_info_monitor_get(), "changed",
        G_CALLBACK(on_apps_changed), NULL);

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
G_GNUC_UNUSED static int send_dbus_toggle(const char *method) {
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

#ifdef OBWL_SHELL
// hosted by obwl-shell
void obwl_launcher_start(GtkApplication *app) { app_activate(app, NULL); }
#else
static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("launcher", LOG_INFO);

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
#endif
