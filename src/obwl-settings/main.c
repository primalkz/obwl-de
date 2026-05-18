#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "../common/log.h"
#include "../common/config.h"
#include "../common/ipc.h"

/*
 * settings app — uses GTK4's own adwaita-style CSS variables so it looks
 * native with whatever the user's theme is. no hardcoded colors here.
 */

// signal all components to reload
static void broadcast_reload(const char *scope) {
    // the panel's Reload() DBus method re-reads panel.toml and re-builds
    ipc_call("org.obwl.Panel", "/org/obwl/Panel", "org.obwl.Panel", "Reload", NULL);

    if (strcmp(scope, "keybinds") == 0 || strcmp(scope, "appearance") == 0
        || strcmp(scope, "all") == 0) {
        g_spawn_command_line_async("labwc -r", NULL);
    }
}

// write a single key to a toml file, creating the section if needed
static void set_toml_str(const char *path, const char *section,
    const char *key, const char *value)
{
    char *contents = NULL;
    GError *err = NULL;

    if (!g_file_get_contents(path, &contents, NULL, &err)) {
        contents = g_strdup("");
        if (err) { g_error_free(err); err = NULL; }
    }

    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    char *search_key = g_strdup_printf("%s = ", key);
    char *new_line   = g_strdup_printf("%s = \"%s\"", key, value);

    GString *out    = g_string_new("");
    char   **lines  = g_strsplit(contents, "\n", -1);
    bool    in_sec  = (section == NULL);
    bool    found_sec = (section == NULL);
    bool    wrote   = false;

    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];

        if (l[0] == '[') {
            char hdr[256];
            snprintf(hdr, sizeof(hdr), "[%s]", section ?: "");
            if (section && strcmp(l, hdr) == 0) {
                in_sec = true; found_sec = true;
            } else {
                if (in_sec && !wrote && section) {
                    g_string_append_printf(out, "%s\n", new_line);
                    wrote = true;
                }
                in_sec = false;
            }
        }

        if (in_sec && !wrote && g_str_has_prefix(g_strstrip(l), search_key)) {
            g_string_append_printf(out, "%s\n", new_line);
            wrote = true;
            continue;
        }

        g_string_append_printf(out, "%s\n", l);
    }

    if (!wrote) {
        if (!found_sec && section)
            g_string_append_printf(out, "\n[%s]\n", section);
        g_string_append_printf(out, "%s\n", new_line);
    }

    g_file_set_contents(path, out->str, -1, NULL);

    g_strfreev(lines);
    g_free(contents);
    g_free(search_key);
    g_free(new_line);
    g_string_free(out, true);
}

// ── appearance page ────────────────────────────────────────────────
static void on_theme_selected(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *themes[] = {"obwl-dark", "obwl-light"};
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 2) return;
    set_toml_str(config_path("theme.toml"), "appearance", "theme", themes[sel]);
    broadcast_reload("appearance");
}

static void on_wallpaper_chosen(GObject *src, GAsyncResult *res, gpointer data) {
    (void)data;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!file) return;
    char *path = g_file_get_path(file);
    if (path) {
        ipc_call("org.obwl.Wallpaper", "/org/obwl/Wallpaper",
            "org.obwl.Wallpaper", "Set",
            g_variant_new("(ss)", path, "fill"));
        // persist for next session
        set_toml_str(config_path("wallpaper.toml"), NULL, "image", path);
        set_toml_str(config_path("wallpaper.toml"), NULL, "mode", "fill");
        g_free(path);
    }
    g_object_unref(file);
}

static void on_wallpaper_btn_clicked(GtkButton *btn, gpointer data) {
    GtkWindow *parent = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(btn)));
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "Choose Wallpaper");

    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Images");
    gtk_file_filter_add_mime_type(filter, "image/*");
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, filter);
    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(filters));

    gtk_file_dialog_open(dlg, parent, NULL, on_wallpaper_chosen, data);
    g_object_unref(filter);
    g_object_unref(filters);
    g_object_unref(dlg);
}

// helper: one settings row with label + widget
static GtkWidget *settings_row(const char *label_txt, const char *sublabel_txt,
    GtkWidget *control)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_top(row, 4);
    gtk_widget_set_margin_bottom(row, 4);

    GtkWidget *lb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(lb, true);
    GtkWidget *lbl = gtk_label_new(label_txt);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(lb), lbl);
    if (sublabel_txt) {
        GtkWidget *sub = gtk_label_new(sublabel_txt);
        gtk_widget_set_halign(sub, GTK_ALIGN_START);
        gtk_widget_add_css_class(sub, "caption");
        gtk_widget_add_css_class(sub, "dim-label");
        gtk_box_append(GTK_BOX(lb), sub);
    }
    gtk_box_append(GTK_BOX(row), lb);
    gtk_box_append(GTK_BOX(row), control);
    return row;
}

static GtkWidget *build_appearance_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(page, 20);
    gtk_widget_set_margin_end(page, 20);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *header = gtk_label_new("Appearance");
    gtk_widget_add_css_class(header, "title-2");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(header, 8);
    gtk_box_append(GTK_BOX(page), header);

    // use GtkListBox with GtkBox rows - native GTK4 look
    GtkWidget *group = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(group), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(group, "boxed-list");
    gtk_box_append(GTK_BOX(page), group);

    // theme
    GtkWidget *combo = gtk_drop_down_new_from_strings(
        (const char *[]){"obwl-dark", "obwl-light", NULL});
    g_signal_connect(combo, "notify::selected", G_CALLBACK(on_theme_selected), NULL);
    GtkWidget *row1 = settings_row("Window Theme", "Decoration theme for labwc windows", combo);
    gtk_widget_set_margin_start(row1, 12);
    gtk_widget_set_margin_end(row1, 12);
    gtk_list_box_append(GTK_LIST_BOX(group), row1);

    // wallpaper
    GtkWidget *wp_btn = gtk_button_new_with_label("Choose…");
    gtk_widget_add_css_class(wp_btn, "suggested-action");
    g_signal_connect(wp_btn, "clicked", G_CALLBACK(on_wallpaper_btn_clicked), NULL);
    GtkWidget *row2 = settings_row("Wallpaper", "Background image", wp_btn);
    gtk_widget_set_margin_start(row2, 12);
    gtk_widget_set_margin_end(row2, 12);
    gtk_list_box_append(GTK_LIST_BOX(group), row2);

    return page;
}

// ── panel page ────────────────────────────────────────────────────
static void on_edge_selected(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"top", "bottom", "left", "right"};
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 4) return;
    set_toml_str(config_path("panel.toml"), "panel", "edge", vals[sel]);
    broadcast_reload("panel");
}

static void on_preset_selected(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"mac", "windows", "custom"};
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 3) return;
    set_toml_str(config_path("panel.toml"), "panel", "preset", vals[sel]);
    broadcast_reload("panel");
}

static void on_panel_size_changed(GtkSpinButton *spin, gpointer data) {
    (void)data;
    int val = (int)gtk_spin_button_get_value(spin);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", val);
    // write as raw integer, not string
    const char *path = config_path("panel.toml");
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("");

    // simple replace for the size key
    char *search = g_strdup("size = ");
    char *new_line = g_strdup_printf("size = %d", val);
    GString *out = g_string_new("");
    char **lines = g_strsplit(contents, "\n", -1);
    bool in_panel = false, wrote = false;
    for (int i = 0; lines[i]; i++) {
        if (strcmp(lines[i], "[panel]") == 0) in_panel = true;
        else if (lines[i][0] == '[') in_panel = false;
        if (in_panel && !wrote && g_str_has_prefix(g_strstrip(lines[i]), search)) {
            g_string_append_printf(out, "%s\n", new_line);
            wrote = true;
            continue;
        }
        g_string_append_printf(out, "%s\n", lines[i]);
    }
    if (!wrote) g_string_append_printf(out, "%s\n", new_line);
    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(search); g_free(new_line);
    g_string_free(out, true);

    broadcast_reload("panel");
}

static GtkWidget *build_panel_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(page, 20);
    gtk_widget_set_margin_end(page, 20);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *header = gtk_label_new("Panel");
    gtk_widget_add_css_class(header, "title-2");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(header, 8);
    gtk_box_append(GTK_BOX(page), header);

    const char *panel_cfg_path = config_path("panel.toml");
    toml_table_t *cfg = config_load(panel_cfg_path);
    toml_table_t *pcfg = config_table(cfg, "panel");

    GtkWidget *group = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(group), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(group, "boxed-list");
    gtk_box_append(GTK_BOX(page), group);

    // edge
    GtkWidget *edge_combo = gtk_drop_down_new_from_strings(
        (const char *[]){"Top", "Bottom", "Left", "Right", NULL});
    const char *cur_edge = config_str(pcfg, "edge", "top");
    const char *edge_vals[] = {"top", "bottom", "left", "right"};
    for (int i = 0; i < 4; i++) {
        if (strcmp(cur_edge, edge_vals[i]) == 0) {
            gtk_drop_down_set_selected(GTK_DROP_DOWN(edge_combo), i);
            break;
        }
    }
    g_signal_connect(edge_combo, "notify::selected", G_CALLBACK(on_edge_selected), NULL);
    GtkWidget *r1 = settings_row("Position", "Which screen edge the panel docks to", edge_combo);
    gtk_widget_set_margin_start(r1, 12); gtk_widget_set_margin_end(r1, 12);
    gtk_list_box_append(GTK_LIST_BOX(group), r1);

    // layout preset
    GtkWidget *preset_combo = gtk_drop_down_new_from_strings(
        (const char *[]){"Mac", "Windows", "Custom", NULL});
    const char *cur_preset = config_str(pcfg, "preset", "mac");
    if (strcmp(cur_preset, "windows") == 0)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(preset_combo), 1);
    else if (strcmp(cur_preset, "custom") == 0)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(preset_combo), 2);
    g_signal_connect(preset_combo, "notify::selected", G_CALLBACK(on_preset_selected), NULL);
    GtkWidget *r2 = settings_row("Layout", "Mac = centered clock, Windows = taskbar left", preset_combo);
    gtk_widget_set_margin_start(r2, 12); gtk_widget_set_margin_end(r2, 12);
    gtk_list_box_append(GTK_LIST_BOX(group), r2);

    // panel height
    long cur_size = config_int(pcfg, "size", 32);
    GtkWidget *spin = gtk_spin_button_new_with_range(24, 64, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin), (double)cur_size);
    g_signal_connect(spin, "value-changed", G_CALLBACK(on_panel_size_changed), NULL);
    GtkWidget *r3 = settings_row("Height", "Panel height in pixels", spin);
    gtk_widget_set_margin_start(r3, 12); gtk_widget_set_margin_end(r3, 12);
    gtk_list_box_append(GTK_LIST_BOX(group), r3);

    config_free(cfg);
    return page;
}

// ── about page ─────────────────────────────────────────────────────
static GtkWidget *build_about_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_widget_set_halign(page, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(page, GTK_ALIGN_CENTER);

    GtkWidget *icon = gtk_image_new_from_icon_name("view-app-grid-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 72);
    gtk_widget_set_opacity(GTK_WIDGET(icon), 0.7);
    gtk_box_append(GTK_BOX(page), icon);

    GtkWidget *name = gtk_label_new("obwl-de");
    gtk_widget_add_css_class(name, "title-1");
    gtk_box_append(GTK_BOX(page), name);

    GtkWidget *ver = gtk_label_new("Version " OBWL_VERSION " · Built with GTK4 + labwc");
    gtk_widget_add_css_class(ver, "dim-label");
    gtk_widget_add_css_class(ver, "caption");
    gtk_box_append(GTK_BOX(page), ver);

    GtkWidget *desc = gtk_label_new(
        "Minimal Wayland desktop environment\n"
        "Openbox-style floating WM · GTK4 · GPU accelerated");
    gtk_label_set_justify(GTK_LABEL(desc), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(desc, "dim-label");
    gtk_box_append(GTK_BOX(page), desc);

    return page;
}

static void on_row_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer stack) {
    (void)lb;
    if (!row) return;
    int idx = gtk_list_box_row_get_index(row);
    const char *names[] = {"appearance", "panel", "about"};
    if (idx >= 0 && idx < 3)
        gtk_stack_set_visible_child_name(GTK_STACK(stack), names[idx]);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    GtkWindow *win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(win, "obwl Settings");
    gtk_window_set_default_size(win, 760, 540);
    gtk_window_set_resizable(win, true);
    gtk_application_window_set_show_menubar(GTK_APPLICATION_WINDOW(win), false);

    // use boxed-list / title-2 styling from Adwaita - no custom CSS needed

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_position(GTK_PANED(paned), 200);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), false);

    // sidebar
    GtkWidget *sidebar = gtk_list_box_new();
    gtk_widget_add_css_class(sidebar, "navigation-sidebar");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(sidebar), GTK_SELECTION_BROWSE);

    const char *page_names[] = {"Appearance", "Panel", "About"};
    const char *page_icons[] = {
        "applications-graphics-symbolic",
        "view-columns-symbolic",
        "help-about-symbolic"
    };
    for (int i = 0; i < 3; i++) {
        GtkWidget *row_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(row_box, 4);
        gtk_widget_set_margin_end(row_box, 4);
        gtk_widget_set_margin_top(row_box, 4);
        gtk_widget_set_margin_bottom(row_box, 4);
        GtkWidget *ic = gtk_image_new_from_icon_name(page_icons[i]);
        gtk_widget_add_css_class(ic, "dim-label");
        gtk_box_append(GTK_BOX(row_box), ic);
        GtkWidget *lbl = gtk_label_new(page_names[i]);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(row_box), lbl);
        gtk_list_box_append(GTK_LIST_BOX(sidebar), row_box);
    }

    // content stack
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 150);
    gtk_stack_add_named(GTK_STACK(stack), build_appearance_page(), "appearance");
    gtk_stack_add_named(GTK_STACK(stack), build_panel_page(),      "panel");
    gtk_stack_add_named(GTK_STACK(stack), build_about_page(),      "about");

    g_signal_connect(sidebar, "row-selected", G_CALLBACK(on_row_selected), stack);
    gtk_list_box_select_row(GTK_LIST_BOX(sidebar),
        gtk_list_box_get_row_at_index(GTK_LIST_BOX(sidebar), 0));

    GtkWidget *sidebar_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sidebar_scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sidebar_scroll), sidebar);

    GtkWidget *content_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(content_scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(content_scroll), stack);

    gtk_paned_set_start_child(GTK_PANED(paned), sidebar_scroll);
    gtk_paned_set_end_child(GTK_PANED(paned), content_scroll);

    gtk_window_set_child(win, paned);
    gtk_window_present(win);
}

int main(int argc, char *argv[]) {
    obwl_log_init("settings", LOG_INFO);

    GtkApplication *appl = gtk_application_new("org.obwl.Settings",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(appl, "activate", G_CALLBACK(app_activate), NULL);

    int status = g_application_run(G_APPLICATION(appl), argc, argv);
    g_object_unref(appl);
    return status;
}
