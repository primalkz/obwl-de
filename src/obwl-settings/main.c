#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>

#include "../common/log.h"
#include "../common/config.h"
#include "../common/ipc.h"
#include "theme-gen.h"

/*
 * obwl settings - 2026-style preferences app.
 * uses native GTK4 widgets and Adwaita CSS classes throughout.
 * all changes apply live via DBus or file writes + labwc -r.
 */

// ── helpers ───────────────────────────────────────────────────────────

static void broadcast(const char *scope) {
    ipc_call("org.obwl.Panel",    "/org/obwl/Panel",    "org.obwl.Panel",    "Reload", NULL);
    ipc_call("org.obwl.Wallpaper","/org/obwl/Wallpaper","org.obwl.Wallpaper","Reload", NULL);
    if (!scope || strcmp(scope, "panel") != 0)
        g_spawn_command_line_async("labwc -r", NULL);
}

static void write_toml_str(const char *path, const char *section,
    const char *key, const char *value)
{
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("");

    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    char *sk  = g_strdup_printf("%s ", key);
    char *nl  = g_strdup_printf("%s = \"%s\"", key, value);
    GString *out = g_string_new("");
    char **lines = g_strsplit(contents, "\n", -1);
    bool in_sec = !section, found = !section, wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];
        if (l[0] == '[') {
            char h[256]; snprintf(h, sizeof(h), "[%s]", section ?: "");
            if (section && strcmp(l, h) == 0) { in_sec = true; found = true; }
            else {
                if (in_sec && !wrote && section) {
                    g_string_append_printf(out, "%s\n", nl); wrote = true;
                }
                in_sec = false;
            }
        }
        if (in_sec && !wrote && g_str_has_prefix(g_strstrip(l), sk)) {
            g_string_append_printf(out, "%s\n", nl); wrote = true; continue;
        }
        g_string_append_printf(out, "%s\n", l);
    }
    if (!wrote) {
        if (!found && section) g_string_append_printf(out, "\n[%s]\n", section);
        g_string_append_printf(out, "%s\n", nl);
    }

    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(sk); g_free(nl);
    g_string_free(out, true);
}

static void write_toml_int(const char *path, const char *section,
    const char *key, int value)
{
    char buf[32]; snprintf(buf, sizeof(buf), "%d", value);
    char *nl = g_strdup_printf("%s = %s", key, buf);
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("");
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    char *sk  = g_strdup_printf("%s ", key);
    GString *out = g_string_new("");
    char **lines = g_strsplit(contents, "\n", -1);
    bool in_sec = !section, found = !section, wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];
        if (l[0] == '[') {
            char h[256]; snprintf(h, sizeof(h), "[%s]", section ?: "");
            if (section && strcmp(l, h) == 0) { in_sec = true; found = true; }
            else {
                if (in_sec && !wrote && section) {
                    g_string_append_printf(out, "%s\n", nl); wrote = true;
                }
                in_sec = false;
            }
        }
        if (in_sec && !wrote && g_str_has_prefix(g_strstrip(l), sk)) {
            g_string_append_printf(out, "%s\n", nl); wrote = true; continue;
        }
        g_string_append_printf(out, "%s\n", l);
    }
    if (!wrote) {
        if (!found && section) g_string_append_printf(out, "\n[%s]\n", section);
        g_string_append_printf(out, "%s\n", nl);
    }

    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(sk); g_free(nl);
    g_string_free(out, true);
}

// write a key to GTK4 settings.ini - simple replacement
static void write_gtk_setting(const char *key, const char *value) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/gtk-4.0/settings.ini", home);

    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("[Settings]\n");

    char *sk  = g_strdup_printf("%s=", key);
    char *sk2 = g_strdup_printf("%s =", key);
    char *nl  = g_strdup_printf("%s=%s", key, value);
    GString *out = g_string_new("");
    char **lines = g_strsplit(contents, "\n", -1);
    bool wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        if (g_str_has_prefix(l, sk) || g_str_has_prefix(l, sk2)) {
            if (!wrote) { g_string_append_printf(out, "%s\n", nl); wrote = true; }
            continue;
        }
        g_string_append_printf(out, "%s\n", lines[i]);
    }
    if (!wrote) g_string_append_printf(out, "%s\n", nl);

    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);
    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(sk); g_free(sk2); g_free(nl);
    g_string_free(out, true);
}


// ── settings row helper ────────────────────────────────────────────
static GtkWidget *srow(const char *label_txt, const char *sub_txt,
    GtkWidget *control, int margin)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_start(row, margin);
    gtk_widget_set_margin_end(row, margin);
    gtk_widget_set_margin_top(row, 10);
    gtk_widget_set_margin_bottom(row, 10);

    GtkWidget *lb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(lb, true);

    GtkWidget *lbl = gtk_label_new(label_txt);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(lb), lbl);

    if (sub_txt) {
        GtkWidget *sub = gtk_label_new(sub_txt);
        gtk_widget_set_halign(sub, GTK_ALIGN_START);
        gtk_widget_add_css_class(sub, "caption");
        gtk_widget_add_css_class(sub, "dim-label");
        gtk_box_append(GTK_BOX(lb), sub);
    }

    gtk_box_append(GTK_BOX(row), lb);
    if (control) gtk_box_append(GTK_BOX(row), control);
    return row;
}

static GtkWidget *section_header(const char *title) {
    GtkWidget *lbl = gtk_label_new(title);
    gtk_widget_add_css_class(lbl, "heading");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_widget_set_margin_top(lbl, 16);
    gtk_widget_set_margin_bottom(lbl, 4);
    return lbl;
}

static GtkWidget *make_group(void) {
    GtkWidget *lb = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(lb), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(lb, "boxed-list");
    return lb;
}

static void group_add(GtkWidget *group, GtkWidget *row) {
    gtk_list_box_append(GTK_LIST_BOX(group), row);
}

// scan a dir for GTK4-compatible themes (must have gtk-4.0/ subdir)
static GList *scan_gtk4_themes(const char *base) {
    GList *result = NULL;
    DIR *dp = opendir(base);
    if (!dp) return NULL;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s/gtk-4.0", base, ent->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
            result = g_list_append(result, g_strdup(ent->d_name));
    }
    closedir(dp);
    return result;
}

// scan a dir for icon/cursor theme dirs (must have index.theme)
static GList *scan_theme_dirs(const char *base, bool cursor_only) {
    GList *result = NULL;
    DIR *dp = opendir(base);
    if (!dp) return NULL;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[512];
        snprintf(path, sizeof(path), "%s/%s/index.theme", base, ent->d_name);
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (cursor_only) {
            char cp[512];
            snprintf(cp, sizeof(cp), "%s/%s/cursors", base, ent->d_name);
            if (stat(cp, &st) != 0) continue;
        }
        result = g_list_append(result, g_strdup(ent->d_name));
    }
    closedir(dp);
    return result;
}

// ── standalone callbacks (no lambdas in C) ────────────────────────

// forward declaration - defined below near the other theme callbacks
static void broadcast_gtk_setting(const char *key, const char *value);

static void on_gtk_theme_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    GListModel *model = gtk_drop_down_get_model(dd);
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel == GTK_INVALID_LIST_POSITION) return;
    GtkStringObject *obj = GTK_STRING_OBJECT(g_list_model_get_item(model, sel));
    const char *name = gtk_string_object_get_string(obj);

    // "Default (Adwaita)" means clear the setting
    const char *actual = strcmp(name, "Default (Adwaita)") == 0 ? "" : name;

    // 1. apply to the settings app itself
    GtkSettings *s = gtk_settings_get_default();
    g_object_set(s, "gtk-theme-name", actual, NULL);

    // 2. persist to settings.ini
    write_gtk_setting("gtk-theme-name", actual);

    // 3. propagate to every running component (GtkSettings is per-process)
    broadcast_gtk_setting("gtk-theme-name", actual);

    /* 4. regenerate labwc themerc after one main loop iteration.
     *    gtk_style_context_lookup_color reads the theme that was just applied,
     *    but the style context only reflects the new theme after GTK processes
     *    the change asynchronously. g_idle_add ensures we run after that. */
    g_idle_add((GSourceFunc)generate_labwc_theme, NULL);
}

static void on_csd_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    bool csd = gtk_switch_get_active(sw);

    const char *home_dir = getenv("HOME") ?: "/tmp";
    char rc_path[512];
    snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home_dir);
    char *rc = NULL;
    g_file_get_contents(rc_path, &rc, NULL, NULL);
    if (!rc) return;

    // replace <decoration>...</decoration>
    const char *new_val = csd ? "<decoration>client</decoration>"
                               : "<decoration>server</decoration>";
    GString *out = g_string_new(rc);
    const char *dec = "<decoration>";
    char *pos = strstr(out->str, dec);
    if (pos) {
        char *end = strstr(pos, "</decoration>");
        if (end) {
            gsize start = pos - out->str;
            gsize len   = (end + strlen("</decoration>")) - pos;
            g_string_erase(out, start, len);
            g_string_insert(out, start, new_val);
        }
    }
    g_file_set_contents(rc_path, out->str, -1, NULL);
    g_string_free(out, true);
    g_free(rc);

    g_spawn_command_line_async("labwc -r", NULL);
    log_info("decoration: %s", csd ? "client" : "server");
}

static void on_corner_radius_changed(GtkSpinButton *s, gpointer d) {
    (void)d;
    int val = (int)gtk_spin_button_get_value(s);
    write_toml_int(config_path("theme.toml"), "geometry", "radius", val);
    // regenerate theme with new radius - theme-gen reads radius from theme.toml
    generate_labwc_theme();
}

static void on_cursor_size_changed(GtkSpinButton *s, gpointer d) {
    (void)d;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", (int)gtk_spin_button_get_value(s));
    write_gtk_setting("gtk-cursor-theme-size", buf);
}

static void on_edit_css_clicked(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    const char *path = config_path("panel.css");
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "xdg-open \"%s\"", path);
    g_spawn_command_line_async(cmd, NULL);
}

static void on_idle_spin_changed(GtkSpinButton *s, gpointer data) {
    write_toml_int(config_path("idle.toml"), "idle",
        (const char *)data, (int)gtk_spin_button_get_value(s));
}

// GClosureNotify wrapper so g_free can be used as the destroy callback
static void closure_free(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}

// ── Appearance page ────────────────────────────────────────────────

static void on_wallpaper_chosen(GObject *src, GAsyncResult *res, gpointer data) {
    (void)data;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!file) return;
    char *path = g_file_get_path(file);
    if (path) {
        ipc_call("org.obwl.Wallpaper", "/org/obwl/Wallpaper",
            "org.obwl.Wallpaper", "Set", g_variant_new("(ss)", path, "fill"));
        write_toml_str(config_path("wallpaper.toml"), NULL, "image", path);
        write_toml_str(config_path("wallpaper.toml"), NULL, "mode",  "fill");
        g_free(path);
    }
    g_object_unref(file);
}

static void on_wallpaper_btn(GtkButton *btn, gpointer data) {
    GtkWindow *parent = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(btn)));
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "Choose Wallpaper");
    GtkFileFilter *f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Images");
    gtk_file_filter_add_mime_type(f, "image/*");
    GListStore *fl = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(fl, f);
    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(fl));
    gtk_file_dialog_open(dlg, parent, NULL, on_wallpaper_chosen, data);
    g_object_unref(f); g_object_unref(fl); g_object_unref(dlg);
}

/* helper: broadcast a GtkSettings key change to all running obwl components.
 * GtkSettings is per-process - writing settings.ini alone isn't enough. */
static void broadcast_gtk_setting(const char *key, const char *value) {
    // tell every running component to apply the setting in its own process
    const char *dests[] = {
        "org.obwl.Panel",    "org.obwl.Launcher",
        "org.obwl.Wallpaper","org.obwl.Notify",
        "org.obwl.Osd",      NULL
    };
    const char *paths[] = {
        "/org/obwl/Panel",    "/org/obwl/Launcher",
        "/org/obwl/Wallpaper","/org/freedesktop/Notifications",
        "/org/obwl/Osd",      NULL
    };
    char method_name[64];
    /* derive method: gtk-icon-theme-name -> SetIconTheme,
     *                gtk-theme-name      -> SetTheme, etc.       */
    if (strcmp(key, "gtk-icon-theme-name") == 0)
        snprintf(method_name, sizeof(method_name), "SetIconTheme");
    else if (strcmp(key, "gtk-theme-name") == 0)
        snprintf(method_name, sizeof(method_name), "SetTheme");
    else if (strcmp(key, "gtk-cursor-theme-name") == 0)
        snprintf(method_name, sizeof(method_name), "SetCursorTheme");
    else if (strcmp(key, "gtk-font-name") == 0)
        snprintf(method_name, sizeof(method_name), "SetFont");
    else
        return;

    for (int i = 0; dests[i]; i++) {
        /* fire-and-forget: if the component doesn't implement the method yet
         * it just returns an error that we ignore */
        ipc_call(dests[i], paths[i], dests[i],
            method_name, g_variant_new("(s)", value));
    }
}

static void on_icon_theme_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    GListModel *model = gtk_drop_down_get_model(dd);
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel == GTK_INVALID_LIST_POSITION) return;
    GtkStringObject *obj = GTK_STRING_OBJECT(g_list_model_get_item(model, sel));
    const char *name = gtk_string_object_get_string(obj);

    // 1. apply to settings app itself
    g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
    // 2. persist
    write_gtk_setting("gtk-icon-theme-name", name);
    // 3. propagate to every other running component
    broadcast_gtk_setting("gtk-icon-theme-name", name);

    /* 4. update labwc <theme><icon> so menu item icons use the same theme.
     *    labwc uses rc.icon_theme_name (set by <theme><icon>) to look up
     *    icon= attributes in menu.xml via libsfdo. if not set it inherits
     *    the window theme name (obwl-dark) which is not an icon theme. */
    const char *home_dir = getenv("HOME") ?: "/tmp";
    char rc_path[512];
    snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home_dir);
    char *rc = NULL;
    g_file_get_contents(rc_path, &rc, NULL, NULL);
    if (rc) {
        GString *out = g_string_new(rc);
        gchar *icon_start = strstr(out->str, "<icon>");
        gchar *icon_end   = icon_start ? strstr(icon_start, "</icon>") : NULL;
        if (icon_start && icon_end) {
            gsize s = icon_start - out->str;
            gsize l = (icon_end + strlen("</icon>")) - icon_start;
            char replacement[256];
            snprintf(replacement, sizeof(replacement), "<icon>%s</icon>", name);
            g_string_erase(out, s, l);
            g_string_insert(out, s, replacement);
        }
        g_file_set_contents(rc_path, out->str, -1, NULL);
        g_string_free(out, true);
        g_free(rc);
        g_spawn_command_line_async("labwc -r", NULL);
    }
}

static void on_cursor_theme_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    GListModel *model = gtk_drop_down_get_model(dd);
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel == GTK_INVALID_LIST_POSITION) return;
    GtkStringObject *obj = GTK_STRING_OBJECT(g_list_model_get_item(model, sel));
    const char *name = gtk_string_object_get_string(obj);
    g_object_set(gtk_settings_get_default(), "gtk-cursor-theme-name", name, NULL);
    write_gtk_setting("gtk-cursor-theme-name", name);
    broadcast_gtk_setting("gtk-cursor-theme-name", name);
}

static GtkWidget *build_appearance_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Appearance");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    // ── GTK theme ──
    gtk_box_append(GTK_BOX(page), section_header("GTK Theme"));
    GtkWidget *theme_group = make_group();

    // scan installed GTK4-compatible themes
    GList *gtk_themes = NULL;
    const char *theme_dirs[] = {
        "/usr/share/themes",
        g_strdup_printf("%s/.local/share/themes", getenv("HOME") ?: "/tmp"),
        NULL
    };
    for (int i = 0; theme_dirs[i]; i++) {
        GList *t = scan_gtk4_themes(theme_dirs[i]);
        gtk_themes = g_list_concat(gtk_themes, t);
    }
    gtk_themes = g_list_sort(gtk_themes, (GCompareFunc)strcmp);

    // add an empty entry for "system default (Adwaita)"
    gtk_themes = g_list_prepend(gtk_themes, g_strdup("Default (Adwaita)"));

    GtkStringList *theme_list = gtk_string_list_new(NULL);
    guint theme_sel = 0;
    GtkSettings *gset_main = gtk_settings_get_default();
    char *cur_gtk_theme = NULL;
    g_object_get(gset_main, "gtk-theme-name", &cur_gtk_theme, NULL);
    guint th_idx = 0;
    for (GList *l = gtk_themes; l; l = l->next, th_idx++) {
        gtk_string_list_append(theme_list, l->data);
        if (cur_gtk_theme && strcmp(l->data, cur_gtk_theme) == 0)
            theme_sel = th_idx;
    }
    g_free(cur_gtk_theme);
    g_list_free_full(gtk_themes, g_free);

    GtkWidget *theme_dd = gtk_drop_down_new(G_LIST_MODEL(theme_list), NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(theme_dd), theme_sel);
    g_signal_connect(theme_dd, "notify::selected",
        G_CALLBACK(on_gtk_theme_changed), NULL);
    group_add(theme_group,
        srow("GTK Theme",
             "Controls colors and style of all apps and the panel",
             theme_dd, 16));
    gtk_box_append(GTK_BOX(page), theme_group);

    // ── wallpaper ──
    gtk_box_append(GTK_BOX(page), section_header("Wallpaper"));
    GtkWidget *wp_group = make_group();

    GtkWidget *wp_btn = gtk_button_new_with_label("Choose Image…");
    gtk_widget_add_css_class(wp_btn, "suggested-action");
    g_signal_connect(wp_btn, "clicked", G_CALLBACK(on_wallpaper_btn), NULL);

    // show current wallpaper path
    toml_table_t *wpcfg = config_load(config_path("wallpaper.toml"));
    const char *cur_wp = config_str(wpcfg, "image", "Not set");
    char *wp_short = g_path_get_basename(cur_wp);
    char *wp_sub   = g_strdup_printf("Current: %s", *cur_wp ? wp_short : "none");
    g_free(wp_short);
    config_free(wpcfg);

    group_add(wp_group, srow("Background Image", wp_sub, wp_btn, 16));
    g_free(wp_sub);

    // wallpaper mode
    GtkWidget *mode_dd = gtk_drop_down_new_from_strings(
        (const char *[]){"Fill", "Fit", "Center", "Tile", NULL});
    group_add(wp_group, srow("Display Mode",
        "How the image is scaled to fit the screen", mode_dd, 16));

    gtk_box_append(GTK_BOX(page), wp_group);

    // ── icon theme ──
    gtk_box_append(GTK_BOX(page), section_header("Icons & Cursor"));
    GtkWidget *ic_group = make_group();

    // collect all installed icon themes
    GList *icon_themes = NULL;
    const char *icon_dirs[] = {
        "/usr/share/icons",
        g_strdup_printf("%s/.local/share/icons", getenv("HOME") ?: "/tmp"),
        NULL
    };
    for (int i = 0; icon_dirs[i]; i++) {
        GList *t = scan_theme_dirs(icon_dirs[i], false);
        icon_themes = g_list_concat(icon_themes, t);
    }
    icon_themes = g_list_sort(icon_themes, (GCompareFunc)strcmp);

    GtkStringList *icon_list = gtk_string_list_new(NULL);
    guint icon_sel = 0;
    GtkSettings *gset = gtk_settings_get_default();
    char *cur_icon = NULL;
    g_object_get(gset, "gtk-icon-theme-name", &cur_icon, NULL);
    guint ic_idx = 0;
    for (GList *l = icon_themes; l; l = l->next, ic_idx++) {
        gtk_string_list_append(icon_list, l->data);
        if (cur_icon && strcmp(l->data, cur_icon) == 0) icon_sel = ic_idx;
    }
    g_free(cur_icon);
    g_list_free_full(icon_themes, g_free);

    GtkWidget *icon_dd = gtk_drop_down_new(G_LIST_MODEL(icon_list), NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(icon_dd), icon_sel);
    g_signal_connect(icon_dd, "notify::selected",
        G_CALLBACK(on_icon_theme_changed), NULL);
    group_add(ic_group, srow("Icon Theme", "Theme for application icons", icon_dd, 16));

    // cursor themes
    GList *cursor_themes = NULL;
    for (int i = 0; icon_dirs[i]; i++) {
        GList *t = scan_theme_dirs(icon_dirs[i], true);
        cursor_themes = g_list_concat(cursor_themes, t);
    }
    cursor_themes = g_list_sort(cursor_themes, (GCompareFunc)strcmp);

    GtkStringList *cur_list = gtk_string_list_new(NULL);
    guint cur_sel = 0;
    char *cur_cursor = NULL;
    g_object_get(gset, "gtk-cursor-theme-name", &cur_cursor, NULL);
    guint cu_idx = 0;
    for (GList *l = cursor_themes; l; l = l->next, cu_idx++) {
        gtk_string_list_append(cur_list, l->data);
        if (cur_cursor && strcmp(l->data, cur_cursor) == 0) cur_sel = cu_idx;
    }
    g_free(cur_cursor);
    g_list_free_full(cursor_themes, g_free);

    GtkWidget *cursor_dd = gtk_drop_down_new(G_LIST_MODEL(cur_list), NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(cursor_dd), cur_sel);
    g_signal_connect(cursor_dd, "notify::selected",
        G_CALLBACK(on_cursor_theme_changed), NULL);

    // cursor size
    int cur_size_val = 24;
    GtkWidget *cursor_sz = gtk_spin_button_new_with_range(16, 64, 4);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(cursor_sz), cur_size_val);
    g_signal_connect(cursor_sz, "value-changed",
        G_CALLBACK(on_cursor_size_changed), NULL);

    group_add(ic_group, srow("Cursor Theme",  "Mouse pointer appearance", cursor_dd,  16));
    group_add(ic_group, srow("Cursor Size",   "Size in pixels",           cursor_sz,  16));

    gtk_box_append(GTK_BOX(page), ic_group);

    // ── window decorations ──
    gtk_box_append(GTK_BOX(page), section_header("Window Decorations"));
    GtkWidget *wd_group = make_group();

    // corner radius
    toml_table_t *tcfg = config_load(config_path("theme.toml"));
    toml_table_t *geom = config_table(tcfg, "geometry");
    long cur_radius    = config_int(geom, "radius", 8);
    config_free(tcfg);

    GtkWidget *radius_spin = gtk_spin_button_new_with_range(0, 24, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(radius_spin), (double)cur_radius);
    g_signal_connect(radius_spin, "value-changed",
        G_CALLBACK(on_corner_radius_changed), NULL);
    group_add(wd_group,
        srow("Corner Radius",
             "Titlebar corner rounding - enable CSD below for full 4-corner rounding",
             radius_spin, 16));

    // CSD toggle - full corner rounding (all 4 corners) requires CSD
    GtkWidget *csd_sw = gtk_switch_new();
    // read current rc.xml decoration setting
    {
        const char *home_dir = getenv("HOME") ?: "/tmp";
        char rc_path[512];
        snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home_dir);
        char *rc = NULL;
        g_file_get_contents(rc_path, &rc, NULL, NULL);
        bool is_csd = rc && strstr(rc, "<decoration>client</decoration>");
        gtk_switch_set_active(GTK_SWITCH(csd_sw), is_csd);
        g_free(rc);
    }
    g_signal_connect(csd_sw, "notify::active",
        G_CALLBACK(on_csd_toggle), NULL);
    group_add(wd_group,
        srow("Full Window Rounding (CSD)",
             "Apps draw own titlebars - all 4 corners round on GTK4, Chrome, Electron apps",
             csd_sw, 16));

    gtk_box_append(GTK_BOX(page), wd_group);

    return page;
}

// ── Fonts page ─────────────────────────────────────────────────────

static void on_font_changed(GtkFontDialogButton *btn, GParamSpec *p, gpointer data) {
    (void)p;
    const char *key = data;
    PangoFontDescription *desc = gtk_font_dialog_button_get_font_desc(btn);
    if (!desc) return;
    char *font_str = pango_font_description_to_string(desc);

    // 1. apply to this process
    g_object_set(gtk_settings_get_default(), key, font_str, NULL);
    // 2. persist
    write_gtk_setting(key, font_str);
    // 3. broadcast to all running components
    broadcast_gtk_setting(key, font_str);

    // 4. update labwc titlebar font - extract family name from pango desc
    if (strcmp(key, "gtk-font-name") == 0) {
        const char *family = pango_font_description_get_family(desc);
        int size = pango_font_description_get_size(desc) / PANGO_SCALE;
        if (size <= 0) size = 10;

        // update rc.xml font elements
        const char *home_dir = getenv("HOME") ?: "/tmp";
        char rc_path[512];
        snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home_dir);
        char *rc = NULL;
        g_file_get_contents(rc_path, &rc, NULL, NULL);
        if (rc && family) {
            // replace every <name>FONT</name> inside <font> blocks
            GString *out = g_string_new(rc);
            gchar *pos = out->str;
            int replacements = 0;
            while ((pos = strstr(pos, "<font ")) && replacements < 6) {
                gchar *name_start = strstr(pos, "<name>");
                gchar *name_end   = name_start ? strstr(name_start, "</name>") : NULL;
                if (!name_start || !name_end) break;
                gsize start = name_start - out->str;
                gsize len   = (name_end + strlen("</name>")) - name_start;
                char replacement[256];
                snprintf(replacement, sizeof(replacement),
                    "<name>%s</name>", family);
                g_string_erase(out, start, len);
                g_string_insert(out, start, replacement);
                pos = out->str + start + strlen(replacement);
                replacements++;
            }
            g_file_set_contents(rc_path, out->str, -1, NULL);
            g_string_free(out, true);
            g_free(rc);
            g_spawn_command_line_async("labwc -r", NULL);
        } else {
            g_free(rc);
        }
    }

    g_free(font_str);
}

typedef struct { GtkWidget *btn; char *font_str; } FontBtnInitData;

static void font_btn_realize(GtkWidget *widget, gpointer data) {
    FontBtnInitData *d = data;
    if (d->font_str && *d->font_str) {
        PangoFontDescription *desc = pango_font_description_from_string(d->font_str);
        gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(widget), desc);
        pango_font_description_free(desc);
    }
    g_free(d->font_str);
    g_free(d);
}

static GtkWidget *make_font_btn(const char *gtk_key) {
    GtkSettings *s = gtk_settings_get_default();
    char *font_str = NULL;
    g_object_get(s, gtk_key, &font_str, NULL);

    GtkFontDialog *dlg = gtk_font_dialog_new();
    // title makes the dialog window header clearer
    gtk_font_dialog_set_title(dlg, "Choose Font");
    GtkWidget *btn = gtk_font_dialog_button_new(dlg);
    g_object_unref(dlg);
    // GTK_FONT_LEVEL_FONT shows family + size but not features
    gtk_font_dialog_button_set_level(GTK_FONT_DIALOG_BUTTON(btn),
        GTK_FONT_LEVEL_FONT);

    /* defer set_font_desc until after the button has a display context -
     * calling it before realize segfaults inside gtk_font_dialog_get_font_map */
    FontBtnInitData *d = g_new0(FontBtnInitData, 1);
    d->btn      = btn;
    d->font_str = font_str;  // takes ownership
    g_signal_connect(btn, "realize", G_CALLBACK(font_btn_realize), d);

    g_signal_connect(btn, "notify::font-desc",
        G_CALLBACK(on_font_changed), (gpointer)gtk_key);
    return btn;
}

static void on_hint_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"none", "slight", "medium", "full"};
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 4) return;
    write_gtk_setting("gtk-xft-hintstyle", vals[sel]);
    write_gtk_setting("gtk-xft-hinting",   sel == 0 ? "0" : "1");
    g_spawn_command_line_async("fc-cache -f", NULL);
}

static void on_aa_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 3) return;
    write_gtk_setting("gtk-xft-antialias", sel == 0 ? "0" : "1");
    write_gtk_setting("gtk-xft-rgba",      sel == 2 ? "rgb" : "none");
}

static void on_dpi_changed(GtkSpinButton *spin, gpointer data) {
    (void)data;
    int dpi = (int)gtk_spin_button_get_value(spin);
    // GTK4 stores DPI * 1024 in the settings
    char buf[32]; snprintf(buf, sizeof(buf), "%d", dpi * 1024);
    write_gtk_setting("gtk-xft-dpi", buf);
}

static GtkWidget *build_fonts_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Fonts");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    // ── font families ──
    gtk_box_append(GTK_BOX(page), section_header("Font Families"));
    GtkWidget *fam_group = make_group();

    /* font dialog button: constrain width so it doesn't push the row wider
     * than the settings window. max-width-chars on the label inside would be
     * ideal but GtkFontDialogButton doesn't expose its inner label — so we
     * just set a size request on the button widget itself. */
    GtkWidget *font_btn = make_font_btn("gtk-font-name");
    gtk_widget_set_size_request(font_btn, 200, -1);
    group_add(fam_group, srow("Interface Font",
        "Used in menus, labels, and all UI text",
        font_btn, 16));

    // gtk-monospace-font-name removed in GTK4; use fontconfig instead
    GtkWidget *mono_info = gtk_label_new(
        "Set via fontconfig — edit\n"
        "~/.config/fontconfig/conf.d/99-obwl-rendering.conf");
    gtk_label_set_justify(GTK_LABEL(mono_info), GTK_JUSTIFY_LEFT);
    gtk_label_set_wrap(GTK_LABEL(mono_info), true);
    gtk_widget_add_css_class(mono_info, "caption");
    gtk_widget_add_css_class(mono_info, "dim-label");
    gtk_widget_set_halign(mono_info, GTK_ALIGN_START);
    gtk_widget_set_size_request(mono_info, 200, -1);
    group_add(fam_group, srow("Monospace Font", NULL, mono_info, 16));

    gtk_box_append(GTK_BOX(page), fam_group);

    // ── rendering ──
    gtk_box_append(GTK_BOX(page), section_header("Rendering Quality"));
    GtkWidget *rend_group = make_group();

    // anti-aliasing
    GtkWidget *aa_dd = gtk_drop_down_new_from_strings(
        (const char *[]){"None", "Grayscale", "Subpixel (RGB)", NULL});
    gtk_drop_down_set_selected(GTK_DROP_DOWN(aa_dd), 2);  // default RGB
    g_signal_connect(aa_dd, "notify::selected", G_CALLBACK(on_aa_changed), NULL);
    group_add(rend_group, srow("Antialiasing",
        "Font smoothing method - Subpixel is sharpest on LCD", aa_dd, 16));

    // hinting
    GtkWidget *hint_dd = gtk_drop_down_new_from_strings(
        (const char *[]){"None", "Slight", "Medium", "Full", NULL});
    gtk_drop_down_set_selected(GTK_DROP_DOWN(hint_dd), 1);  // default slight
    g_signal_connect(hint_dd, "notify::selected", G_CALLBACK(on_hint_changed), NULL);
    group_add(rend_group, srow("Hinting",
        "Slight gives macOS-like natural shapes", hint_dd, 16));

    // DPI
    GtkSettings *s = gtk_settings_get_default();
    int stored_dpi = 0;
    g_object_get(s, "gtk-xft-dpi", &stored_dpi, NULL);
    int display_dpi = stored_dpi > 0 ? stored_dpi / 1024 : 96;

    GtkWidget *dpi_spin = gtk_spin_button_new_with_range(72, 300, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(dpi_spin), display_dpi);
    g_signal_connect(dpi_spin, "value-changed", G_CALLBACK(on_dpi_changed), NULL);
    group_add(rend_group, srow("DPI",
        "Text density - 96 is standard, 192 for HiDPI", dpi_spin, 16));

    gtk_box_append(GTK_BOX(page), rend_group);

    // info box
    GtkWidget *info = gtk_label_new(
        "Font changes apply to new windows. Reload apps to see the effect.");
    gtk_widget_add_css_class(info, "caption");
    gtk_widget_add_css_class(info, "dim-label");
    gtk_widget_set_halign(info, GTK_ALIGN_START);
    gtk_widget_set_margin_top(info, 8);
    gtk_box_append(GTK_BOX(page), info);

    return page;
}

// ── Panel page ─────────────────────────────────────────────────────

static void on_launcher_style_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"spotlight", "grid"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= 2) return;
    write_toml_str(config_path("panel.toml"), "launcher", "style", vals[s]);
}

static void on_edge(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *v[] = {"top","bottom","left","right"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= 4) return;
    write_toml_str(config_path("panel.toml"), "panel", "edge", v[s]);
    broadcast("panel");
}

static void on_preset(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *v[] = {"mac","windows","custom"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= 3) return;
    write_toml_str(config_path("panel.toml"), "panel", "preset", v[s]);
    broadcast("panel");
}

static void on_panel_h(GtkSpinButton *spin, gpointer data) {
    (void)data;
    write_toml_int(config_path("panel.toml"), "panel", "size",
        (int)gtk_spin_button_get_value(spin));
    broadcast("panel");
}

static GtkWidget *build_panel_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Panel");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    toml_table_t *cfg = config_load(config_path("panel.toml"));

    // read from [[panels]][0] if present, fall back to [panel]
    toml_array_t *panels_arr = config_array(cfg, "panels");
    toml_table_t *pcfg = (panels_arr && toml_array_nelem(panels_arr) > 0)
        ? toml_table_at(panels_arr, 0)
        : config_table(cfg, "panel");
    toml_table_t *lcfg = config_table(cfg, "launcher");

    // ── layout ──
    gtk_box_append(GTK_BOX(page), section_header("Layout"));
    GtkWidget *layout_group = make_group();

    // position
    GtkWidget *edge_dd = gtk_drop_down_new_from_strings(
        (const char *[]){"Top", "Bottom", "Left", "Right", NULL});
    const char *cur_edge = config_str(pcfg, "edge", "top");
    const char *ev[] = {"top","bottom","left","right"};
    for (int i = 0; i < 4; i++)
        if (strcmp(cur_edge, ev[i]) == 0)
            { gtk_drop_down_set_selected(GTK_DROP_DOWN(edge_dd), i); break; }
    g_signal_connect(edge_dd, "notify::selected", G_CALLBACK(on_edge), NULL);
    group_add(layout_group,
        srow("Position", "Which screen edge the panel docks to", edge_dd, 16));

    // layout preset
    GtkWidget *pr_dd = gtk_drop_down_new_from_strings(
        (const char *[]){"Mac  (centered clock, app name left)", "Windows  (taskbar left)", "Custom", NULL});
    const char *cur_pr = config_str(pcfg, "preset", "mac");
    if (strcmp(cur_pr, "windows") == 0)     gtk_drop_down_set_selected(GTK_DROP_DOWN(pr_dd), 1);
    else if (strcmp(cur_pr, "custom") == 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(pr_dd), 2);
    g_signal_connect(pr_dd, "notify::selected", G_CALLBACK(on_preset), NULL);
    group_add(layout_group,
        srow("Style", "Choose between macOS or Windows panel layout", pr_dd, 16));

    // height
    GtkWidget *h_spin = gtk_spin_button_new_with_range(24, 64, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(h_spin),
        (double)config_int(pcfg, "size", 32));
    g_signal_connect(h_spin, "value-changed", G_CALLBACK(on_panel_h), NULL);
    group_add(layout_group,
        srow("Height", "Panel thickness in pixels (applies live)", h_spin, 16));

    gtk_box_append(GTK_BOX(page), layout_group);

    // ── launcher style ──
    gtk_box_append(GTK_BOX(page), section_header("App Launcher"));
    GtkWidget *launcher_group = make_group();

    GtkWidget *launcher_style_dd = gtk_drop_down_new_from_strings(
        (const char *[]){"Spotlight  (compact list)", "Grid  (large icons, Windows-style)", NULL});

    const char *cur_ls = config_str(lcfg, "style", "spotlight");
    if (strcmp(cur_ls, "grid") == 0)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(launcher_style_dd), 1);

    g_signal_connect(launcher_style_dd, "notify::selected",
        G_CALLBACK(on_launcher_style_changed), NULL);

    group_add(launcher_group, srow("Launcher Style",
        "Restart session to apply — changes how apps are displayed", launcher_style_dd, 16));

    gtk_box_append(GTK_BOX(page), launcher_group);

    // ── customize panel CSS ──
    gtk_box_append(GTK_BOX(page), section_header("Style"));
    GtkWidget *style_group = make_group();

    // open panel.css in default editor
    GtkWidget *css_btn = gtk_button_new_with_label("Edit panel.css");
    g_signal_connect(css_btn, "clicked", G_CALLBACK(on_edit_css_clicked), NULL);
    group_add(style_group,
        srow("Custom CSS", "Edit ~/.config/obwl/panel.css directly", css_btn, 16));

    gtk_box_append(GTK_BOX(page), style_group);
    config_free(cfg);

    return page;
}

// ── Power / Idle page ──────────────────────────────────────────────

static GtkWidget *build_power_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Power & Idle");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    toml_table_t *cfg     = config_load(config_path("idle.toml"));
    toml_table_t *idlecfg = config_table(cfg, "idle");

    gtk_box_append(GTK_BOX(page), section_header("Screen Timeouts"));
    GtkWidget *g1 = make_group();

    struct { const char *label; const char *sub; const char *key; long def; } rows[] = {
        {"Dim screen after",    "Seconds of inactivity before dimming", "dim_sec",     120},
        {"Lock screen after",   "Seconds before requiring password",     "lock_sec",    300},
        {"Display off after",   "Seconds before turning off displays",   "dpms_sec",    600},
        {"Suspend after",       "Seconds before system suspend (0 = never)", "suspend_sec", 1800},
    };

    for (int i = 0; i < 4; i++) {
        GtkWidget *spin = gtk_spin_button_new_with_range(0, 7200, 30);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin),
            (double)config_int(idlecfg, rows[i].key, rows[i].def));

        // capture key string for callback
        char *key_copy = g_strdup(rows[i].key);
        g_signal_connect_data(spin, "value-changed",
            G_CALLBACK(on_idle_spin_changed),
            key_copy, closure_free, 0);

        group_add(g1, srow(rows[i].label, rows[i].sub, spin, 16));
    }

    gtk_box_append(GTK_BOX(page), g1);

    GtkWidget *info = gtk_label_new("Changes take effect after the idle daemon restarts.");
    gtk_widget_add_css_class(info, "caption");
    gtk_widget_add_css_class(info, "dim-label");
    gtk_widget_set_halign(info, GTK_ALIGN_START);
    gtk_widget_set_margin_top(info, 8);
    gtk_box_append(GTK_BOX(page), info);

    config_free(cfg);
    return page;
}

// ── Desktop page ───────────────────────────────────────────────────

static GtkWidget *build_desktop_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Desktop");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Workspaces"));
    GtkWidget *g1 = make_group();

    GtkWidget *ws_spin = gtk_spin_button_new_with_range(1, 10, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ws_spin), 4);
    group_add(g1, srow("Number of Workspaces",
        "Requires re-running obwl-session to apply",
        ws_spin, 16));

    gtk_box_append(GTK_BOX(page), g1);

    gtk_box_append(GTK_BOX(page), section_header("Window Behaviour"));
    GtkWidget *g2 = make_group();

    GtkWidget *focus_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(focus_sw), false);
    group_add(g2, srow("Focus Follows Mouse",
        "Focus windows by hovering without clicking",
        focus_sw, 16));

    GtkWidget *raise_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(raise_sw), true);
    group_add(g2, srow("Raise on Focus",
        "Bring window to front when focused",
        raise_sw, 16));

    gtk_box_append(GTK_BOX(page), g2);

    return page;
}

// ── About page ─────────────────────────────────────────────────────

static GtkWidget *build_about_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 20);
    gtk_widget_set_halign(page, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(page, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);

    GtkWidget *icon = gtk_image_new_from_icon_name("open-menu-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 80);
    gtk_widget_set_opacity(GTK_WIDGET(icon), 0.6);
    gtk_box_append(GTK_BOX(page), icon);

    GtkWidget *name = gtk_label_new("obwl-de");
    gtk_widget_add_css_class(name, "title-1");
    gtk_box_append(GTK_BOX(page), name);

    GtkWidget *ver = gtk_label_new("Version " OBWL_VERSION);
    gtk_widget_add_css_class(ver, "dim-label");
    gtk_box_append(GTK_BOX(page), ver);

    GtkWidget *desc = gtk_label_new(
        "Minimal Wayland desktop environment\n"
        "Built on labwc · GTK4 · GPU-accelerated");
    gtk_label_set_justify(GTK_LABEL(desc), GTK_JUSTIFY_CENTER);
    gtk_widget_add_css_class(desc, "dim-label");
    gtk_widget_set_margin_top(desc, 4);
    gtk_box_append(GTK_BOX(page), desc);

    GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_set_margin_top(sep, 8);
    gtk_widget_set_margin_bottom(sep, 8);
    gtk_box_append(GTK_BOX(page), sep);

    // component versions
    GtkWidget *vg = make_group();
    gtk_widget_set_halign(vg, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(vg, 340, -1);

    char gtk_ver[32];
    snprintf(gtk_ver, sizeof(gtk_ver), "%d.%d.%d",
        gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version());

    char labwc_ver[64] = "unknown";
    char *labwc_out = NULL;
    g_spawn_command_line_sync("labwc --version", &labwc_out, NULL, NULL, NULL);
    if (labwc_out) {
        snprintf(labwc_ver, sizeof(labwc_ver), "%s", g_strstrip(labwc_out));
        g_free(labwc_out);
    }

    group_add(vg, srow("GTK4 version", NULL,
        gtk_label_new(gtk_ver), 16));
    group_add(vg, srow("labwc version", NULL,
        gtk_label_new(labwc_ver), 16));
    gtk_box_append(GTK_BOX(page), vg);

    return page;
}

// ── sidebar + navigation ───────────────────────────────────────────

typedef struct {
    const char *label;
    const char *icon;
    const char *stack_name;
} NavItem;

static const NavItem NAV[] = {
    // using non-symbolic names that exist in elementary-xfce and most themes
    {"Appearance", "preferences-desktop",       "appearance"},
    {"Fonts",      "preferences-desktop-font",  "fonts"},
    {"Panel",      "preferences-other",         "panel"},
    {"Desktop",    "preferences-system",        "desktop"},
    {"Power",      "applications-system",       "power"},
    {"About",      "help-about",                "about"},
};

static void on_nav_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer stack) {
    (void)lb;
    if (!row) return;
    int idx = gtk_list_box_row_get_index(row);
    if (idx >= 0 && idx < 6)
        gtk_stack_set_visible_child_name(GTK_STACK(stack), NAV[idx].stack_name);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;

    GtkWindow *win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(win, "Settings");
    gtk_window_set_default_size(win, 820, 580);

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_paned_set_position(GTK_PANED(paned), 210);
    gtk_paned_set_resize_start_child(GTK_PANED(paned), false);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), false);

    // sidebar
    GtkWidget *sidebar = gtk_list_box_new();
    gtk_widget_add_css_class(sidebar, "navigation-sidebar");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(sidebar), GTK_SELECTION_BROWSE);

    for (int i = 0; i < 6; i++) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_start(row, 8);
        gtk_widget_set_margin_end(row, 8);
        gtk_widget_set_margin_top(row, 7);
        gtk_widget_set_margin_bottom(row, 7);

        GtkWidget *ic = gtk_image_new_from_icon_name(NAV[i].icon);
        // 16px is a standard size in all icon themes - 18 misses size-fixed dirs
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
        gtk_box_append(GTK_BOX(row), ic);

        GtkWidget *lbl = gtk_label_new(NAV[i].label);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(row), lbl);

        gtk_list_box_append(GTK_LIST_BOX(sidebar), row);
    }

    // content
    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 150);

    gtk_stack_add_named(GTK_STACK(stack), build_appearance_page(), "appearance");
    gtk_stack_add_named(GTK_STACK(stack), build_fonts_page(),      "fonts");
    gtk_stack_add_named(GTK_STACK(stack), build_panel_page(),      "panel");
    gtk_stack_add_named(GTK_STACK(stack), build_desktop_page(),    "desktop");
    gtk_stack_add_named(GTK_STACK(stack), build_power_page(),      "power");
    gtk_stack_add_named(GTK_STACK(stack), build_about_page(),      "about");

    g_signal_connect(sidebar, "row-selected", G_CALLBACK(on_nav_selected), stack);
    gtk_list_box_select_row(GTK_LIST_BOX(sidebar),
        gtk_list_box_get_row_at_index(GTK_LIST_BOX(sidebar), 0));

    GtkWidget *side_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(side_scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(side_scroll), sidebar);

    GtkWidget *content_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(content_scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(content_scroll), stack);

    gtk_paned_set_start_child(GTK_PANED(paned), side_scroll);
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
