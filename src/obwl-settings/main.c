#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "../common/log.h"
#include "../common/config.h"
#include "../common/ipc.h"

static const char SETTINGS_CSS[] =
    "window.settings {"
    "  background-color: #1a1a1a;"
    "}"
    ".sidebar {"
    "  background-color: #141414;"
    "  border-right: 1px solid #2e2e2e;"
    "  min-width: 180px;"
    "}"
    ".sidebar row {"
    "  padding: 10px 16px;"
    "  color: #c0c0c0;"
    "  border-radius: 0;"
    "}"
    ".sidebar row:selected {"
    "  background-color: #3a7bd5;"
    "  color: #ffffff;"
    "}"
    ".page-header {"
    "  font-size: 20px;"
    "  font-weight: bold;"
    "  color: #e0e0e0;"
    "  margin-bottom: 16px;"
    "}"
    ".settings-section {"
    "  background-color: #202020;"
    "  border-radius: 8px;"
    "  padding: 12px 16px;"
    "  margin-bottom: 12px;"
    "}"
    ".settings-row {"
    "  padding: 8px 0;"
    "  border-bottom: 1px solid #2a2a2a;"
    "}"
    ".settings-row:last-child {"
    "  border-bottom: none;"
    "}"
    ".settings-label {"
    "  color: #d0d0d0;"
    "}"
    ".settings-sublabel {"
    "  font-size: 11px;"
    "  color: #707070;"
    "}";

// signal all components to reload
static void broadcast_reload(const char *scope) {
    ipc_call("org.obwl.Panel", "/org/obwl/Panel", "org.obwl.Panel", "Reload", NULL);

    if (strcmp(scope, "keybinds") == 0 || strcmp(scope, "appearance") == 0
        || strcmp(scope, "all") == 0)
    {
        g_spawn_command_line_async("labwc -r", NULL);
    }
}

// simple one-line setter for toml string values
// appends [section]\nkey = "value" if missing, or replaces the existing line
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
    char *quoted_val = g_strdup_printf("\"%s\"", value);
    char *new_line   = g_strdup_printf("%s = \"%s\"", key, value);

    GString *out  = g_string_new("");
    char **lines  = g_strsplit(contents, "\n", -1);
    bool in_sec   = (section == NULL);
    bool found_sec = (section == NULL);
    bool wrote    = false;

    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];

        if (l[0] == '[') {
            char sec_header[256];
            snprintf(sec_header, sizeof(sec_header), "[%s]", section ?: "");
            if (section && strcmp(l, sec_header) == 0) {
                in_sec = true;
                found_sec = true;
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
    g_free(quoted_val);
    g_free(new_line);
    g_string_free(out, true);
}

// --- appearance page callbacks ---

static void on_theme_selected(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *themes[] = {"obwl-dark", "obwl-light"};
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 2) return;

    // write theme name into rc.xml - labwc reads it on reconfigure
    // for simplicity we also have a labwc.toml that mirrors key rc.xml values
    // but here we write to a simple settings file and let obwl-session-children
    // regenerate rc.xml from it
    const char *cfg = config_path("theme.toml");
    set_toml_str(cfg, "appearance", "theme", themes[sel]);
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

static GtkWidget *build_appearance_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 24);

    GtkWidget *header = gtk_label_new("Appearance");
    gtk_widget_add_css_class(header, "page-header");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(page), header);

    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(section, "settings-section");
    gtk_box_append(GTK_BOX(page), section);

    // theme row
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(row, "settings-row");
    GtkWidget *lbl = gtk_label_new("Window Theme");
    gtk_widget_add_css_class(lbl, "settings-label");
    gtk_widget_set_hexpand(lbl, true);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(row), lbl);

    GtkWidget *combo = gtk_drop_down_new_from_strings(
        (const char *[]){"obwl-dark", "obwl-light", NULL});
    g_signal_connect(combo, "notify::selected", G_CALLBACK(on_theme_selected), NULL);
    gtk_box_append(GTK_BOX(row), combo);
    gtk_box_append(GTK_BOX(section), row);

    // wallpaper row
    GtkWidget *wp_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(wp_row, "settings-row");
    GtkWidget *wp_lbl = gtk_label_new("Wallpaper");
    gtk_widget_add_css_class(wp_lbl, "settings-label");
    gtk_widget_set_hexpand(wp_lbl, true);
    gtk_widget_set_halign(wp_lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(wp_row), wp_lbl);
    GtkWidget *wp_btn = gtk_button_new_with_label("Choose...");
    g_signal_connect(wp_btn, "clicked", G_CALLBACK(on_wallpaper_btn_clicked), NULL);
    gtk_box_append(GTK_BOX(wp_row), wp_btn);
    gtk_box_append(GTK_BOX(section), wp_row);

    return page;
}

// --- panel page callbacks ---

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

static GtkWidget *build_panel_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 24);

    GtkWidget *header = gtk_label_new("Panel");
    gtk_widget_add_css_class(header, "page-header");
    gtk_widget_set_halign(header, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(page), header);

    const char *panel_cfg_path = config_path("panel.toml");
    toml_table_t *cfg = config_load(panel_cfg_path);
    toml_table_t *pcfg = config_table(cfg, "panel");

    GtkWidget *section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(section, "settings-section");
    gtk_box_append(GTK_BOX(page), section);

    // edge
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(row, "settings-row");
        GtkWidget *lbl = gtk_label_new("Position");
        gtk_widget_add_css_class(lbl, "settings-label");
        gtk_widget_set_hexpand(lbl, true);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(row), lbl);

        GtkWidget *combo = gtk_drop_down_new_from_strings(
            (const char *[]){"Top", "Bottom", "Left", "Right", NULL});

        const char *cur = config_str(pcfg, "edge", "top");
        const char *edge_vals[] = {"top", "bottom", "left", "right"};
        for (int i = 0; i < 4; i++) {
            if (strcmp(cur, edge_vals[i]) == 0) {
                gtk_drop_down_set_selected(GTK_DROP_DOWN(combo), i);
                break;
            }
        }

        g_signal_connect(combo, "notify::selected", G_CALLBACK(on_edge_selected), NULL);
        gtk_box_append(GTK_BOX(row), combo);
        gtk_box_append(GTK_BOX(section), row);
    }

    // layout preset
    {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class(row, "settings-row");

        GtkWidget *lb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_set_hexpand(lb, true);
        GtkWidget *l = gtk_label_new("Layout");
        gtk_widget_add_css_class(l, "settings-label");
        gtk_widget_set_halign(l, GTK_ALIGN_START);
        GtkWidget *sub = gtk_label_new("Mac or Windows style");
        gtk_widget_add_css_class(sub, "settings-sublabel");
        gtk_widget_set_halign(sub, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(lb), l);
        gtk_box_append(GTK_BOX(lb), sub);
        gtk_box_append(GTK_BOX(row), lb);

        GtkWidget *combo = gtk_drop_down_new_from_strings(
            (const char *[]){"Mac", "Windows", "Custom", NULL});

        const char *cur = config_str(pcfg, "preset", "mac");
        if (strcmp(cur, "windows") == 0)
            gtk_drop_down_set_selected(GTK_DROP_DOWN(combo), 1);
        else if (strcmp(cur, "custom") == 0)
            gtk_drop_down_set_selected(GTK_DROP_DOWN(combo), 2);

        g_signal_connect(combo, "notify::selected", G_CALLBACK(on_preset_selected), NULL);
        gtk_box_append(GTK_BOX(row), combo);
        gtk_box_append(GTK_BOX(section), row);
    }

    config_free(cfg);
    return page;
}

static GtkWidget *build_about_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    gtk_widget_set_halign(page, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(page, GTK_ALIGN_CENTER);

    GtkWidget *icon = gtk_image_new_from_icon_name("distributor-logo");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 64);
    gtk_box_append(GTK_BOX(page), icon);

    GtkWidget *name = gtk_label_new("obwl-de");
    gtk_widget_add_css_class(name, "page-header");
    gtk_box_append(GTK_BOX(page), name);

    GtkWidget *ver = gtk_label_new("Version " OBWL_VERSION);
    gtk_widget_add_css_class(ver, "settings-sublabel");
    gtk_box_append(GTK_BOX(page), ver);

    GtkWidget *desc = gtk_label_new(
        "A minimal GTK4 desktop environment\nbuilt on top of labwc.");
    gtk_label_set_justify(GTK_LABEL(desc), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(desc, "settings-label");
    gtk_box_append(GTK_BOX(page), desc);

    return page;
}

// sidebar row selection drives the stack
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
    gtk_window_set_title(win, "Settings");
    gtk_window_set_default_size(win, 720, 500);
    gtk_widget_add_css_class(GTK_WIDGET(win), "settings");

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, SETTINGS_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(win)),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );
    g_object_unref(css);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_position(GTK_PANED(paned), 180);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), false);

    GtkWidget *sidebar = gtk_list_box_new();
    gtk_widget_add_css_class(sidebar, "sidebar");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(sidebar), GTK_SELECTION_BROWSE);

    const char *page_names[] = {"Appearance", "Panel", "About"};
    for (int i = 0; i < 3; i++) {
        GtkWidget *row_label = gtk_label_new(page_names[i]);
        gtk_widget_set_halign(row_label, GTK_ALIGN_START);
        gtk_list_box_append(GTK_LIST_BOX(sidebar), row_label);
    }

    GtkWidget *stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(stack), build_appearance_page(), "appearance");
    gtk_stack_add_named(GTK_STACK(stack), build_panel_page(),      "panel");
    gtk_stack_add_named(GTK_STACK(stack), build_about_page(),      "about");

    g_signal_connect(sidebar, "row-selected", G_CALLBACK(on_row_selected), stack);

    // start on appearance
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

    GtkApplication *app = gtk_application_new("org.obwl.Settings",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
