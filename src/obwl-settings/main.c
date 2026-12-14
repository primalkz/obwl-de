#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>

#include "../common/style.h"
#include "../common/log.h"
#include "../common/config.h"
#include "../common/ipc.h"
#include "../common/ws-keybinds.h"
#include "../common/panel-migrate.h"
#include "theme-gen.h"
#include "displays.h"
#include "wifi.h"
#include "bluetooth.h"
#include "audio.h"

/* settings: native GTK4 widgets with Adw classes. changes apply live over
 * DBus or by writing the file then labwc -r.
 *
 * it borrows the glass language from the control center and launcher so it
 * doesn't read as a plain GTK app. @theme_* vars and GTK4 valid css only */
static const char SETTINGS_CSS[] =
    ".title-2 { font-weight: 800; font-size: 1.43rem; }"
    ".heading { font-weight: 700; font-size: 1rem; color: alpha(@theme_fg_color, 0.90); }"
    // the gtk theme owns sidebar and list surfaces so keep only app layout here
    ".home-hero { border-radius: 14px; }"
    ".nav-sep { margin: 6px 16px; background-color: alpha(@theme_fg_color, 0.08); }"
    ".dim-label {"
    "  opacity: 0.72;"
    "  font-size: 0.86rem;"
    "}"
    ;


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
    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    bool in_sec = !section, found = !section, wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];
        if (l[0] == '[') {
            // a bare top-level key has to precede the first table header or
            // toml swallows it into that table
            if (!section && !wrote) {
                g_string_append_printf(out, "%s\n", nl); wrote = true;
            }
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

// value goes in verbatim so ints and bools share one writer
static void write_toml_raw(const char *path, const char *section,
    const char *key, const char *value)
{
    char *nl = g_strdup_printf("%s = %s", key, value);
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("");
    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_free(dir);

    char *sk  = g_strdup_printf("%s ", key);
    GString *out = g_string_new("");
    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    bool in_sec = !section, found = !section, wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *l = lines[i];
        if (l[0] == '[') {
            // a bare top-level key has to precede the first table header
            // or toml swallows it into that table
            if (!section && !wrote) {
                g_string_append_printf(out, "%s\n", nl); wrote = true;
            }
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
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", value);
    write_toml_raw(path, section, key, buf);
}

// key=value into an ini file under [Settings]
static void write_ini_setting(const char *path, const char *key, const char *value) {
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("[Settings]\n");

    char *sk  = g_strdup_printf("%s=", key);
    char *sk2 = g_strdup_printf("%s =", key);
    char *nl  = g_strdup_printf("%s=%s", key, value);
    GString *out = g_string_new("");
    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    bool wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *l = g_strstrip(g_strdup(lines[i]));
        if (g_str_has_prefix(l, sk) || g_str_has_prefix(l, sk2)) {
            if (!wrote) { g_string_append_printf(out, "%s\n", nl); wrote = true; }
            g_free(l); continue;
        }
        g_free(l);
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

// gtk-rc style key in ~/.gtkrc-2.0
static void write_gtkrc2_setting(const char *key, const char *value) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.gtkrc-2.0", home);

    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("");

    char *pattern = g_strdup_printf("%s=", key);
    char *line    = g_strdup_printf("%s=\"%s\"", key, value);
    GString *out  = g_string_new("");
    char **lines  = g_strsplit(g_strchomp(contents), "\n", -1);
    bool wrote    = false;

    for (int i = 0; lines[i]; i++) {
        char *l = g_strstrip(g_strdup(lines[i]));
        if (g_str_has_prefix(l, pattern)) {
            if (!wrote) { g_string_append_printf(out, "%s\n", line); wrote = true; }
            g_free(l); continue;
        }
        g_free(l);
        g_string_append_printf(out, "%s\n", lines[i]);
    }
    if (!wrote) g_string_append_printf(out, "%s\n", line);

    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(pattern); g_free(line);
    g_string_free(out, true);
}

// the settings portal beats settings.ini so fonts and themes need this too
static void write_gsetting(const char *key, const char *value) {
    static const char *map[][2] = {
        {"gtk-theme-name", "gtk-theme"}, {"gtk-icon-theme-name", "icon-theme"},
        {"gtk-font-name", "font-name"}, {"gtk-cursor-theme-name", "cursor-theme"},
    };
    GSettingsSchema *schema = g_settings_schema_source_lookup(
        g_settings_schema_source_get_default(), "org.gnome.desktop.interface", true);
    if (!schema) return;
    bool manual = g_settings_schema_has_key(schema, "font-rendering");
    g_settings_schema_unref(schema);

    GSettings *gs = g_settings_new("org.gnome.desktop.interface");
    if (g_str_has_prefix(key, "gtk-xft-") && manual)
        g_settings_set_string(gs, "font-rendering", "manual");
    if (strcmp(key, "gtk-xft-hintstyle") == 0)
        g_settings_set_string(gs, "font-hinting", value + 4);
    if (strcmp(key, "gtk-xft-rgba") == 0)
        g_settings_set_string(gs, "font-antialiasing", strcmp(value, "rgb") ? "grayscale" : "rgba");
    if (strcmp(key, "gtk-xft-antialias") == 0 && !atoi(value))
        g_settings_set_string(gs, "font-antialiasing", "none");
    for (guint i = 0; i < G_N_ELEMENTS(map); i++)
        if (strcmp(key, map[i][0]) == 0) g_settings_set_string(gs, map[i][1], value);
    if (strcmp(key, "gtk-cursor-theme-size") == 0)
        g_settings_set_int(gs, "cursor-size", atoi(value));
    if (strcmp(key, "gtk-application-prefer-dark-theme") == 0)
        g_settings_set_string(gs, "color-scheme", atoi(value) ? "prefer-dark" : "default");
    g_settings_sync();
    g_object_unref(gs);
}

// settings.ini. the same keys carry over to GTK3 and GTK2
static void write_gtk_setting(const char *key, const char *value) {
    write_gsetting(key, value);
    const char *home = getenv("HOME") ?: "/tmp";
    char path4[512], path3[512];

    snprintf(path4, sizeof(path4), "%s/.config/gtk-4.0/settings.ini", home);
    write_ini_setting(path4, key, value);

    snprintf(path3, sizeof(path3), "%s/.config/gtk-3.0/settings.ini", home);
    write_ini_setting(path3, key, value);

    if (strcmp(key, "gtk-theme-name")      == 0 ||
        strcmp(key, "gtk-icon-theme-name") == 0 ||
        strcmp(key, "gtk-font-name")       == 0) {
        write_gtkrc2_setting(key, value);
    }
}



static GtkWidget *new_dd(GListModel *model) {
    GtkWidget *dd = gtk_drop_down_new(model, NULL);
    gtk_drop_down_set_enable_search(GTK_DROP_DOWN(dd), FALSE);
    return dd;
}

static GtkWidget *dd_new_strings(const char * const *items) {
    return new_dd(G_LIST_MODEL(gtk_string_list_new(items)));
}

// a spin that only takes the digits it needs so the steppers stay close
static GtkWidget *new_spin(double min, double max, double step) {
    GtkWidget *s = gtk_spin_button_new_with_range(min, max, step);
    gtk_editable_set_width_chars(GTK_EDITABLE(s), 5);
    gtk_widget_set_hexpand(s, false);
    return s;
}

static GtkWidget *srow(const char *label_txt, const char *sub_txt,
    GtkWidget *control, int margin)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_start(row, margin);
    gtk_widget_set_margin_end(row, margin);
    gtk_widget_set_margin_top(row, 6);
    gtk_widget_set_margin_bottom(row, 6);
    // 28 is the theme control height so switch rows match the rest
    gtk_widget_set_size_request(row, -1, 28);

    GtkWidget *lb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(lb, true);
    gtk_widget_set_valign(lb, GTK_ALIGN_CENTER);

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
    if (control) {
        gtk_widget_set_valign(control, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(row), control);
    }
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

// a theme dir needs a gtk-4.0 subdir to count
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

// icon and cursor dirs need index.theme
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



static void broadcast_gtk_setting(const char *key, const char *value);

/* generate_labwc_theme returns void so cast it to a func returning FALSE,
 * anything else keeps the idle repeating forever */
static gboolean regen_theme_idle(gpointer data) {
    (void)data;
    generate_labwc_theme();
    return G_SOURCE_REMOVE;
}

static void on_gtk_theme_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    GListModel *model = gtk_drop_down_get_model(dd);
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel == GTK_INVALID_LIST_POSITION) return;
    GtkStringObject *obj = GTK_STRING_OBJECT(g_list_model_get_item(model, sel));
    const char *name = gtk_string_object_get_string(obj);

    const char *actual = strcmp(name, "Default (Adwaita)") == 0 ? "" : name;

    GtkSettings *s = gtk_settings_get_default();
    g_object_set(s, "gtk-theme-name", actual, NULL);

    write_gtk_setting("gtk-theme-name", actual);

    broadcast_gtk_setting("gtk-theme-name", actual);

    // regen the themerc on the next idle. lookup_color still sees the old
    // theme until GTK has processed the change
    g_idle_add(regen_theme_idle, NULL);
}

// inner text of the first <tag> in rc.xml or the fallback
static char *rc_xml_get_tag(const char *tag, const char *fallback) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    g_file_get_contents(path, &rc, NULL, NULL);
    if (!rc) return g_strdup(fallback);

    char open_tag[64], close_tag[64];
    snprintf(open_tag, sizeof(open_tag), "<%s>", tag);
    snprintf(close_tag, sizeof(close_tag), "</%s>", tag);

    char *start = strstr(rc, open_tag);
    char *end = start ? strstr(start, close_tag) : NULL;
    char *result;
    if (start && end) {
        start += strlen(open_tag);
        result = g_strndup(start, end - start);
    } else {
        result = g_strdup(fallback);
    }
    g_free(rc);
    return result;
}

// where a missing tag goes in rc.xml. libinput tags need <device>
static const struct { const char *tag; const char *anchor; } RC_TAG_ANCHORS[] = {
    {"repeatRate",         "<keyboard>"},
    {"repeatDelay",        "<keyboard>"},
    {"numlock",            "<keyboard>"},
    {"pointerSpeed",       "<device category=\"default\">"},
    {"naturalScroll",      "<device category=\"touchpad\">"},
    {"tap",                "<device category=\"touchpad\">"},
    {"disableWhileTyping", "<device category=\"touchpad\">"},
    {"names",              "<desktops>"},
    {"number",             "<desktops>"},
    {"animations",         "<core>"},
};

// set a tag in rc.xml, inserting it next to its anchor if the config is too
// old to have it, then reload labwc
static void rc_xml_write_tag(const char *tag, const char *value, bool reload) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    g_file_get_contents(path, &rc, NULL, NULL);
    if (!rc) return;

    char open_tag[64], close_tag[64];
    snprintf(open_tag, sizeof(open_tag), "<%s>", tag);
    snprintf(close_tag, sizeof(close_tag), "</%s>", tag);

    GString *out = g_string_new(rc);
    g_free(rc);
    char *start = strstr(out->str, open_tag);
    char *end = start ? strstr(start, close_tag) : NULL;
    bool changed = false;
    if (start && end) {
        gsize at = (start + strlen(open_tag)) - out->str;
        gsize len = end - (start + strlen(open_tag));
        g_string_erase(out, at, len);
        g_string_insert(out, at, value);
        changed = true;
    } else {
        const char *anchor = NULL;
        for (guint i = 0; i < G_N_ELEMENTS(RC_TAG_ANCHORS); i++)
            if (strcmp(RC_TAG_ANCHORS[i].tag, tag) == 0)
                { anchor = RC_TAG_ANCHORS[i].anchor; break; }
        char *at = strstr(out->str, anchor ? anchor : "</labwc_config>");
        if (at) {
            char *snippet = anchor ? g_strdup_printf("\n    <%s>%s</%s>", tag, value, tag)
                                   : g_strdup_printf("  <%s>%s</%s>\n", tag, value, tag);
            g_string_insert(out, (anchor ? at + strlen(anchor) : at) - out->str, snippet);
            g_free(snippet);
            changed = true;
        }
    }
    if (changed) {
        g_file_set_contents(path, out->str, -1, NULL);
        if (reload) g_spawn_command_line_async("labwc -r", NULL);
    }
    g_string_free(out, true);
}

static void rc_xml_set_tag(const char *tag, const char *value) {
    rc_xml_write_tag(tag, value, true);
}

static GtkWidget *g_ws_names;
static GPtrArray *g_ws_entries;
static guint g_ws_names_timer;

static gboolean save_ws_names(gpointer data) {
    g_ws_names_timer = 0;
    GString *xml = g_string_new("\n");
    for (guint i = 0; i < g_ws_entries->len; i++) {
        char *name = g_markup_escape_text(gtk_editable_get_text(g_ws_entries->pdata[i]), -1);
        g_string_append_printf(xml, "      <name>%s</name>\n", name);
        g_free(name);
    }
    g_string_append(xml, "    ");
    rc_xml_set_tag("names", xml->str);
    g_string_free(xml, true);
    return G_SOURCE_REMOVE;
}

static void on_ws_name_changed(GtkEditable *e, gpointer d) {
    if (g_ws_names_timer) g_source_remove(g_ws_names_timer);
    g_ws_names_timer = g_timeout_add(600, save_ws_names, NULL);
}

static void ws_name_text(GMarkupParseContext *c, const char *text, gsize len, gpointer names, GError **err) {
    if (g_strcmp0(g_markup_parse_context_get_element(c), "name") == 0)
        g_ptr_array_add(names, g_strndup(text, len));
}

static void fill_ws_names(int n) {
    static const GMarkupParser parser = { .text = ws_name_text };
    char *inner = rc_xml_get_tag("names", "");
    char *doc = g_strdup_printf("<names>%s</names>", inner);
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    GMarkupParseContext *ctx = g_markup_parse_context_new(&parser, 0, names, NULL);
    g_markup_parse_context_parse(ctx, doc, -1, NULL);
    g_markup_parse_context_free(ctx);

    gtk_list_box_remove_all(GTK_LIST_BOX(g_ws_names));
    g_ptr_array_set_size(g_ws_entries, 0);
    for (int i = 0; i < n; i++) {
        char *fallback = g_strdup_printf("%d", i + 1);
        GtkWidget *entry = gtk_entry_new();
        gtk_editable_set_text(GTK_EDITABLE(entry), i < (int)names->len ? names->pdata[i] : fallback);
        gtk_widget_set_valign(entry, GTK_ALIGN_CENTER);
        g_signal_connect(entry, "changed", G_CALLBACK(on_ws_name_changed), NULL);
        g_ptr_array_add(g_ws_entries, entry);
        char *label = g_strdup_printf("Workspace %d", i + 1);
        group_add(g_ws_names, srow(label, NULL, entry, 16));
        g_free(label);
        g_free(fallback);
    }
    g_ptr_array_unref(names);
    g_free(doc);
    g_free(inner);
}

static void ensure_ws_keybinds(bool reload) {
    if (ensure_ws_keybinds_file(getenv("HOME") ?: "/tmp") && reload)
        g_spawn_command_line_async("labwc -r", NULL);
}

static void on_ws_count_changed(GtkSpinButton *s, gpointer d) {
    (void)d;
    int n = gtk_spin_button_get_value_as_int(s);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", n);
    rc_xml_write_tag("number", buf, false);
    ensure_ws_keybinds(false);
    fill_ws_names(n);
    save_ws_names(NULL);
}

static void on_follow_mouse_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    rc_xml_set_tag("followMouse", gtk_switch_get_active(sw) ? "yes" : "no");
}

static void on_raise_focus_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    rc_xml_set_tag("raiseOnFocus", gtk_switch_get_active(sw) ? "yes" : "no");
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
    generate_labwc_theme();
}

static const int cursor_sizes[] = {16, 20, 24, 28, 32, 36, 40, 48, 56, 64};
static const char *cursor_size_labels[] = {
    "16", "20", "24", "28", "32", "36", "40", "48", "56", "64", NULL
};

static void on_cursor_size_changed(GtkDropDown *dd, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    guint i = gtk_drop_down_get_selected(dd);
    if (i >= G_N_ELEMENTS(cursor_sizes)) return;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", cursor_sizes[i]);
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
    ipc_call("org.obwl.Idle", "/org/obwl/Idle", "org.obwl.Idle", "Reload", NULL);
}

static void closure_free(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}



static void on_wallpaper_chosen(GObject *src, GAsyncResult *res, gpointer data) {
    (void)data;
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, NULL);
    if (!file) return;
    char *path = g_file_get_path(file);
    if (path) {
        toml_table_t *cfg = config_load(config_path("wallpaper.toml"));
        char mode[16];
        snprintf(mode, sizeof(mode), "%s", config_str(cfg, "mode", "fill"));
        config_free(cfg);
        ipc_call("org.obwl.Wallpaper", "/org/obwl/Wallpaper",
            "org.obwl.Wallpaper", "Set", g_variant_new("(ss)", path, mode));
        write_toml_str(config_path("wallpaper.toml"), NULL, "image", path);
        g_free(path);
    }
    g_object_unref(file);
}

static void on_wallpaper_mode_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"fill", "fit", "center", "tile"};
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel >= 4) return;
    write_toml_str(config_path("wallpaper.toml"), NULL, "mode", vals[sel]);
    // wallpaper only implements Set so re-send the current image
    toml_table_t *cfg = config_load(config_path("wallpaper.toml"));
    const char *img = config_str(cfg, "image", "");
    if (*img)
        ipc_call("org.obwl.Wallpaper", "/org/obwl/Wallpaper",
            "org.obwl.Wallpaper", "Set", g_variant_new("(ss)", img, vals[sel]));
    config_free(cfg);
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

// gtkSettings is per-process so the ini file alone doesn't reach the
// running components
static void broadcast_gtk_setting(const char *key, const char *value) {
    const char *dests[] = {
        "org.obwl.Panel",    "org.obwl.Launcher",
        "org.obwl.Wallpaper","org.obwl.Notify",
        "org.obwl.Osd",      "org.obwl.Control",
        "org.obwl.Switcher", "org.obwl.Cal",
        NULL
    };
    const char *paths[] = {
        "/org/obwl/Panel",    "/org/obwl/Launcher",
        "/org/obwl/Wallpaper","/org/freedesktop/Notifications",
        "/org/obwl/Osd",      "/org/obwl/Control",
        "/org/obwl/Switcher", "/org/obwl/Cal",
        NULL
    };
    char method_name[64];
    // gtk-theme-name becomes SetTheme, gtk-icon-theme-name SetIconTheme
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
        // fire and forget, an older component just errors back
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

    g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
    write_gtk_setting("gtk-icon-theme-name", name);
    broadcast_gtk_setting("gtk-icon-theme-name", name);

    // labwc reads <theme><icon> as rc.icon_theme_name for menu.xml icon=
    // lookups. unset it falls back to the window theme name which is not
    // an icon theme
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

static void on_dark_toggled(GtkSwitch *sw, GParamSpec *p, gpointer data) {
    set_dark_style(gtk_switch_get_active(sw));
}

static GtkWidget *dark_switch(void) {
    GtkWidget *sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sw), dark_style_active());
    g_signal_connect(sw, "notify::active", G_CALLBACK(on_dark_toggled), NULL);
    return sw;
}

static void on_animations_changed(GtkDropDown *dd, GParamSpec *p, gpointer modes) {
    rc_xml_set_tag("animations", ((const char **)modes)[gtk_drop_down_get_selected(dd)]);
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

    gtk_box_append(GTK_BOX(page), section_header("Style"));
    GtkWidget *theme_group = make_group();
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

    GtkWidget *theme_dd = new_dd(G_LIST_MODEL(theme_list));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(theme_dd), theme_sel);
    g_signal_connect(theme_dd, "notify::selected",
        G_CALLBACK(on_gtk_theme_changed), NULL);
    group_add(theme_group,
        srow("Application theme", "Used by every app and the shell", theme_dd, 16));
    group_add(theme_group, srow("Dark style", NULL, dark_switch(), 16));
    gtk_box_append(GTK_BOX(page), theme_group);

    gtk_box_append(GTK_BOX(page), section_header("Wallpaper"));
    GtkWidget *wp_group = make_group();

    GtkWidget *wp_btn = gtk_button_new_with_label("Choose…");
    g_signal_connect(wp_btn, "clicked", G_CALLBACK(on_wallpaper_btn), NULL);

    toml_table_t *wpcfg = config_load(config_path("wallpaper.toml"));
    const char *cur_wp = config_str(wpcfg, "image", "Not set");
    char *wp_short = g_path_get_basename(cur_wp);
    char *wp_sub   = g_strdup_printf("Current: %s", *cur_wp ? wp_short : "none");
    g_free(wp_short);

    const char *cur_wp_mode = config_str(wpcfg, "mode", "fill");
    const char *wp_modes[] = {"fill", "fit", "center", "tile"};
    guint wp_mode_sel = 0;
    for (guint i = 0; i < 4; i++)
        if (strcmp(cur_wp_mode, wp_modes[i]) == 0) { wp_mode_sel = i; break; }
    config_free(wpcfg);

    group_add(wp_group, srow("Background Image", wp_sub, wp_btn, 16));
    g_free(wp_sub);

    GtkWidget *mode_dd = dd_new_strings(
        (const char *[]){"Fill", "Fit", "Center", "Tile", NULL});
    gtk_drop_down_set_selected(GTK_DROP_DOWN(mode_dd), wp_mode_sel);
    g_signal_connect(mode_dd, "notify::selected",
        G_CALLBACK(on_wallpaper_mode_changed), NULL);
    group_add(wp_group, srow("Fit", NULL, mode_dd, 16));

    gtk_box_append(GTK_BOX(page), wp_group);

    gtk_box_append(GTK_BOX(page), section_header("Icons & Cursor"));
    GtkWidget *ic_group = make_group();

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

    GtkWidget *icon_dd = new_dd(G_LIST_MODEL(icon_list));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(icon_dd), icon_sel);
    g_signal_connect(icon_dd, "notify::selected",
        G_CALLBACK(on_icon_theme_changed), NULL);
    group_add(ic_group, srow("Icons", NULL, icon_dd, 16));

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

    GtkWidget *cursor_dd = new_dd(G_LIST_MODEL(cur_list));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(cursor_dd), cur_sel);
    g_signal_connect(cursor_dd, "notify::selected",
        G_CALLBACK(on_cursor_theme_changed), NULL);

    int cur_size_val = 24;
    g_object_get(gtk_settings_get_default(),
        "gtk-cursor-theme-size", &cur_size_val, NULL);
    if (cur_size_val <= 0) cur_size_val = 24;
    GtkWidget *cursor_sz = dd_new_strings(cursor_size_labels);
    guint size_sel = 2;
    for (guint i = 0; i < G_N_ELEMENTS(cursor_sizes); i++)
        if (cursor_sizes[i] == cur_size_val) size_sel = i;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(cursor_sz), size_sel);
    g_signal_connect(cursor_sz, "notify::selected",
        G_CALLBACK(on_cursor_size_changed), NULL);

    group_add(ic_group, srow("Cursor", NULL, cursor_dd, 16));
    group_add(ic_group, srow("Cursor size", NULL, cursor_sz, 16));

    gtk_box_append(GTK_BOX(page), ic_group);

    gtk_box_append(GTK_BOX(page), section_header("Window Decorations"));
    GtkWidget *wd_group = make_group();

    toml_table_t *tcfg = config_load(config_path("theme.toml"));
    toml_table_t *geom = config_table(tcfg, "geometry");
    long cur_radius    = config_int(geom, "radius", 8);
    config_free(tcfg);

    GtkWidget *radius_spin = new_spin(0, 24, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(radius_spin), (double)cur_radius);
    g_signal_connect(radius_spin, "value-changed",
        G_CALLBACK(on_corner_radius_changed), NULL);
    group_add(wd_group,
        srow("Corner Radius",
             "Titlebar corner rounding - enable CSD below for full 4-corner rounding",
             radius_spin, 16));

    GtkWidget *csd_sw = gtk_switch_new();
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

    static const char *anim_modes[] = {"scale", "fade", "no", NULL};
    static const char *anim_names[] = {"Scale", "Fade", "Off", NULL};
    char *anim = rc_xml_get_tag("animations", "scale");
    GtkWidget *anim_dd = dd_new_strings(anim_names);
    for (guint i = 0; anim_modes[i]; i++)
        if (strcmp(anim, anim_modes[i]) == 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(anim_dd), i);
    g_free(anim);
    g_signal_connect(anim_dd, "notify::selected", G_CALLBACK(on_animations_changed), (gpointer)anim_modes);
    group_add(wd_group, srow("Window Animations", "How windows open, minimize, maximize and close", anim_dd, 16));

    gtk_box_append(GTK_BOX(page), wd_group);

    return page;
}



static void on_font_changed(GtkFontDialogButton *btn, GParamSpec *p, gpointer data) {
    (void)p;
    const char *key = data;
    PangoFontDescription *desc = gtk_font_dialog_button_get_font_desc(btn);
    if (!desc) return;
    char *font_str = pango_font_description_to_string(desc);

    g_object_set(gtk_settings_get_default(), key, font_str, NULL);
    write_gtk_setting(key, font_str);
    broadcast_gtk_setting(key, font_str);

    if (strcmp(key, "gtk-font-name") == 0) {
        const char *family = pango_font_description_get_family(desc);
        int size = pango_font_description_get_size(desc) / PANGO_SCALE;
        if (size <= 0) size = 10;

        const char *home_dir = getenv("HOME") ?: "/tmp";
        char rc_path[512];
        snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home_dir);
        char *rc = NULL;
        g_file_get_contents(rc_path, &rc, NULL, NULL);
        if (rc && family) {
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

typedef struct {
    GtkWidget *btn;
    char      *font_str;
    gulong     signal_id;  // stored so we can disconnect before freeing self
} FontBtnInitData;

static void font_btn_realize(GtkWidget *widget, gpointer data) {
    FontBtnInitData *d = data;

    gtk_font_dialog_button_set_level(GTK_FONT_DIALOG_BUTTON(widget),
        GTK_FONT_LEVEL_FONT);

    if (d->font_str && *d->font_str) {
        PangoFontDescription *desc = pango_font_description_from_string(d->font_str);
        gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(widget), desc);
        pango_font_description_free(desc);
    }

    // disconnect before the free or a re-realize fires into a dead pointer
    g_signal_handler_disconnect(widget, d->signal_id);
    g_free(d->font_str);
    g_free(d);
}

static GtkWidget *make_font_btn(const char *gtk_key) {
    GtkSettings *s = gtk_settings_get_default();
    char *font_str = NULL;
    g_object_get(s, gtk_key, &font_str, NULL);

    GtkFontDialog *dlg = gtk_font_dialog_new();
    gtk_font_dialog_set_title(dlg, "Choose Font");
    GtkWidget *btn = gtk_font_dialog_button_new(dlg);
    FontBtnInitData *d = g_new0(FontBtnInitData, 1);
    d->btn      = btn;
    d->font_str = font_str;
    d->signal_id = g_signal_connect(btn, "realize", G_CALLBACK(font_btn_realize), d);

    g_signal_connect(btn, "notify::font-desc",
        G_CALLBACK(on_font_changed), (gpointer)gtk_key);
    return btn;
}

static void on_hint_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"hintnone", "hintslight", "hintmedium", "hintfull"};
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
    write_gtk_setting("gtk-xft-rgba",      sel == 2 ? "rgb" : "none");
    write_gtk_setting("gtk-xft-antialias", sel == 0 ? "0" : "1");
}

static void on_dpi_changed(GtkSpinButton *spin, gpointer data) {
    (void)data;
    int dpi = (int)gtk_spin_button_get_value(spin);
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

    gtk_box_append(GTK_BOX(page), section_header("Font Families"));
    GtkWidget *fam_group = make_group();

    // gtkFontDialogButton hides its label so clamp the button width
    // instead of the label
    GtkWidget *font_btn = make_font_btn("gtk-font-name");
    gtk_widget_set_size_request(font_btn, 200, -1);
    group_add(fam_group, srow("Interface Font",
        "Used in menus, labels, and all UI text",
        font_btn, 16));

    char *mono = NULL;
    g_spawn_command_line_sync("fc-match -f '%{family[0]}' monospace", &mono, NULL, NULL, NULL);
    if (mono) g_strstrip(mono);
    GtkWidget *mono_info = gtk_label_new(mono && *mono ? mono : "System default");
    g_free(mono);
    gtk_widget_add_css_class(mono_info, "dim-label");
    gtk_widget_set_halign(mono_info, GTK_ALIGN_END);
    gtk_widget_set_tooltip_text(mono_info,
        "Configured via ~/.config/fontconfig/conf.d/99-obwl-rendering.conf");
    group_add(fam_group, srow("Monospace Font",
        "Used in terminals and code · set via fontconfig", mono_info, 16));

    gtk_box_append(GTK_BOX(page), fam_group);

    gtk_box_append(GTK_BOX(page), section_header("Rendering Quality"));
    GtkWidget *rend_group = make_group();

    int xft_aa = 1;
    char *xft_rgba = NULL;
    g_object_get(gtk_settings_get_default(),
        "gtk-xft-antialias", &xft_aa, "gtk-xft-rgba", &xft_rgba, NULL);
    guint aa_sel = (xft_aa == 0) ? 0
                 : (xft_rgba && strcmp(xft_rgba, "rgb") == 0) ? 2 : 1;
    g_free(xft_rgba);

    GtkWidget *aa_dd = dd_new_strings(
        (const char *[]){"None", "Grayscale", "Subpixel (RGB)", NULL});
    gtk_drop_down_set_selected(GTK_DROP_DOWN(aa_dd), aa_sel);
    g_signal_connect(aa_dd, "notify::selected", G_CALLBACK(on_aa_changed), NULL);
    group_add(rend_group, srow("Antialiasing",
        "Font smoothing method - Subpixel is sharpest on LCD", aa_dd, 16));

    char *xft_hint = NULL;
    g_object_get(gtk_settings_get_default(), "gtk-xft-hintstyle", &xft_hint, NULL);
    guint hint_sel = 1;
    if (xft_hint) {
        if      (strcmp(xft_hint, "hintnone")   == 0) hint_sel = 0;
        else if (strcmp(xft_hint, "hintslight") == 0) hint_sel = 1;
        else if (strcmp(xft_hint, "hintmedium") == 0) hint_sel = 2;
        else if (strcmp(xft_hint, "hintfull")   == 0) hint_sel = 3;
        g_free(xft_hint);
    }
    GtkWidget *hint_dd = dd_new_strings(
        (const char *[]){"None", "Slight", "Medium", "Full", NULL});
    gtk_drop_down_set_selected(GTK_DROP_DOWN(hint_dd), hint_sel);
    g_signal_connect(hint_dd, "notify::selected", G_CALLBACK(on_hint_changed), NULL);
    group_add(rend_group, srow("Hinting",
        "Slight gives macOS-like natural shapes", hint_dd, 16));

    GtkSettings *s = gtk_settings_get_default();
    int stored_dpi = 0;
    g_object_get(s, "gtk-xft-dpi", &stored_dpi, NULL);
    int display_dpi = stored_dpi > 0 ? stored_dpi / 1024 : 96;

    GtkWidget *dpi_spin = new_spin(72, 300, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(dpi_spin), display_dpi);
    g_signal_connect(dpi_spin, "value-changed", G_CALLBACK(on_dpi_changed), NULL);
    group_add(rend_group, srow("DPI",
        "Text density - 96 is standard, 192 for HiDPI", dpi_spin, 16));

    gtk_box_append(GTK_BOX(page), rend_group);

    GtkWidget *info = gtk_label_new(
        "Font changes apply to new windows. Reload apps to see the effect.");
    gtk_widget_add_css_class(info, "caption");
    gtk_widget_add_css_class(info, "dim-label");
    gtk_widget_set_halign(info, GTK_ALIGN_START);
    gtk_widget_set_margin_top(info, 8);
    gtk_box_append(GTK_BOX(page), info);

    return page;
}



static void on_launcher_style_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    const char *vals[] = {"spotlight", "grid"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= 2) return;
    write_toml_str(config_path("panel.toml"), "launcher", "style", vals[s]);
}

// key into the nth [[panels]] block
static void write_toml_panels_key(const char *path, int idx,
    const char *key, const char *val_line)
{
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) return;

    GString *out = g_string_new("");
    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    size_t klen = strlen(key);
    int cur_block = -1;
    bool in_target = false, wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *trimmed = g_strstrip(g_strdup(lines[i]));
        if (trimmed[0] == '[') {
            // any section header ends the block, not just the next
            // [[panels]]. otherwise a missing key lands at EOF in some
            // unrelated table
            if (in_target && !wrote) {
                g_string_append_printf(out, "%s\n", val_line);
                wrote = true;
            }
            if (strcmp(trimmed, "[[panels]]") == 0) {
                cur_block++;
                in_target = (cur_block == idx);
            } else {
                in_target = false;
            }
        } else if (in_target && !wrote && strncmp(trimmed, key, klen) == 0
                && (trimmed[klen] == ' ' || trimmed[klen] == '=' || trimmed[klen] == '\t')) {
            g_string_append_printf(out, "%s\n", val_line);
            wrote = true;
            g_free(trimmed);
            continue;
        }
        g_string_append_printf(out, "%s\n", lines[i]);
        g_free(trimmed);
    }
    if (in_target && !wrote)
        g_string_append_printf(out, "%s\n", val_line);

    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents);
    g_string_free(out, true);
}

static void write_panels_str(int idx, const char *key, const char *value) {
    char *line = g_strdup_printf("%s = \"%s\"", key, value);
    write_toml_panels_key(config_path("panel.toml"), idx, key, line);
    g_free(line);
}

static void write_panels_int(int idx, const char *key, int value) {
    char *line = g_strdup_printf("%s = %d", key, value);
    write_toml_panels_key(config_path("panel.toml"), idx, key, line);
    g_free(line);
}

static void write_panels_bool(int idx, const char *key, bool value) {
    char *line = g_strdup_printf("%s = %s", key, value ? "true" : "false");
    write_toml_panels_key(config_path("panel.toml"), idx, key, line);
    g_free(line);
}

// delete the nth [[panels]] block
static bool delete_panels_block(int idx) {
    const char *path = config_path("panel.toml");
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) return false;

    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    g_free(contents);

    int n = 0;
    for (; lines[n]; n++);

    int block_start[32]; int n_blocks = 0;
    for (int i = 0; i < n && n_blocks < 32; i++) {
        char *t = g_strstrip(g_strdup(lines[i]));
        bool is_panels = (strcmp(t, "[[panels]]") == 0);
        g_free(t);
        if (is_panels) block_start[n_blocks++] = i;
    }

    if (idx < 0 || idx >= n_blocks) { g_strfreev(lines); return false; }

    int del_start = block_start[idx];

    int del_end = n;
    for (int i = del_start + 1; i < n; i++) {
        char *t = g_strstrip(g_strdup(lines[i]));
        bool is_sec = (t[0] == '[');
        g_free(t);
        if (is_sec) { del_end = i; break; }
    }

    GString *out = g_string_new("");
    for (int i = 0; i < n; i++) {
        if (i >= del_start && i < del_end) continue;
        g_string_append_printf(out, "%s\n", lines[i]);
    }
    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines);
    g_string_free(out, true);
    return true;
}

#define DEFAULT_PANEL_BLOCK "\n[[panels]]\nedge = \"bottom\"\nsize = 32\npreset = \"windows\"\n"

static void append_panels_block(const char *block) {
    const char *path = config_path("panel.toml");
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) contents = g_strdup("");

    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    g_free(contents);

    GString *out = g_string_new("");
    bool inserted = false;
    int n = 0;
    for (; lines[n]; n++);

    int in_panels = 0;
    for (int i = 0; i < n; i++) {
        char *t = g_strstrip(g_strdup(lines[i]));
        if (strcmp(t, "[[panels]]") == 0) in_panels = i;
        else if (t[0] == '[' && t[1] != '[' && in_panels >= 0) {
            if (!inserted) {
                g_string_append(out, block);
                inserted = true;
            }
        }
        g_string_append_printf(out, "%s\n", lines[i]);
        g_free(t);
    }
    if (!inserted)
        g_string_append(out, block);
    // deleting blocks leaves their spacing behind so keep at most one blank line
    char *gap;
    while ((gap = strstr(out->str, "\n\n\n")))
        g_string_erase(out, gap - out->str, 1);

    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines);
    g_string_free(out, true);
}

// panel index plus a ref to the panels ui box
typedef struct {
    int        idx;
    GtkWidget *panels_ui;  // the outer box containing all panel groups
} PanelEditCtx;

static void panels_ctx_free(gpointer p, GClosure *c) { (void)c; g_free(p); }

static void rebuild_panels_ui(GtkWidget *panels_ui);

static void on_panel_edge_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p;
    PanelEditCtx *ctx = data;
    const char *v[] = {"top","bottom","left","right"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= 4) return;
    write_panels_str(ctx->idx, "edge", v[s]);
    broadcast("panel");
}

static int panel_size_at(int idx) {
    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_array_t *arr = config_array(cfg, "panels");
    toml_table_t *p = arr ? toml_table_at(arr, idx) : config_table(cfg, "panel");
    int sz = (int)config_int(p, "size", 32);
    config_free(cfg);
    return sz;
}

static const struct {
    const char *id;
    const char *title;
    const char *desc;
    const char *icon;
} PANEL_MODULES[] = {
    {"menu-button",     "App Launcher",    "Grid button to open launcher",      "view-app-grid-symbolic"},
    {"launcher-button", "Start Button",    "Start button to open launcher",     "view-app-grid-symbolic"},
    {"workspaces",      "Workspaces",      "Workspace switcher buttons",        "view-grid-symbolic"},
    {"taskbar",         "Taskbar",         "Pinned and running app icons",      "view-list-symbolic"},
    {"active-app",      "Active App",      "Focused window name",               "window-new-symbolic"},
    {"window-list",     "Window List",     "Open window title buttons",         "preferences-system-windows-symbolic"},
    {"clock",           "Clock",           "Time and date calendar popup",      "preferences-system-time-symbolic"},
    {"tray",            "System Tray",     "Background app status icons",       "view-more-symbolic"},
    {"network",         "Network",         "Wi-Fi and wired status",            "network-wireless-symbolic"},
    {"volume",          "Volume",          "Audio output volume",               "audio-volume-high-symbolic"},
    {"battery",         "Battery",         "Battery charge level",              "battery-good-symbolic"},
    {"quick-settings",  "Control Center",  "Quick settings gear button",        "emblem-system-symbolic"},
    {"@status",         "Status Group",    "Network, volume, and battery pill", "preferences-system-symbolic"},
};

static const char *ZONE_NAMES[3] = {"start", "center", "end"};

static char *serialize_toml_subarray(toml_array_t *arr) {
    GString *s = g_string_new("[");
    int n = toml_array_nelem(arr);
    for (int i = 0; i < n; i++) {
        toml_datum_t d = toml_string_at(arr, i);
        if (!d.ok) continue;
        if (s->len > 1) g_string_append(s, ", ");
        g_string_append_printf(s, "\"%s\"", d.u.s);
        free(d.u.s);
    }
    g_string_append_c(s, ']');
    return g_string_free(s, false);
}

static void read_zones_from_table(toml_table_t *src, GPtrArray *zones[3]) {
    for (int z = 0; z < 3; z++)
        zones[z] = g_ptr_array_new_with_free_func(g_free);
    if (!src) return;
    for (int z = 0; z < 3; z++) {
        toml_array_t *za = toml_array_in(src, ZONE_NAMES[z]);
        if (!za) continue;
        int n = toml_array_nelem(za);
        for (int i = 0; i < n; i++) {
            toml_datum_t d = toml_string_at(za, i);
            if (d.ok) {
                g_ptr_array_add(zones[z], g_strdup_printf("\"%s\"", d.u.s));
                free(d.u.s);
            } else {
                toml_array_t *sub = toml_array_at(za, i);
                if (sub) g_ptr_array_add(zones[z], serialize_toml_subarray(sub));
            }
        }
    }
}

static void load_custom_zones(int idx, GPtrArray *zones[3]) {
    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_array_t *arr = config_array(cfg, "panels");
    toml_table_t *pcfg = arr ? toml_table_at(arr, idx) : config_table(cfg, "panel");
    toml_table_t *layouts = config_table(cfg, "layout");
    toml_table_t *src = NULL;

    if (pcfg && (toml_array_in(pcfg, "start") || toml_array_in(pcfg, "center")
            || toml_array_in(pcfg, "end"))) {
        src = pcfg;
    } else if (layouts) {
        src = toml_table_in(layouts, "custom");
        if (!src) src = toml_table_in(layouts, "mac");
    }
    read_zones_from_table(src, zones);
    config_free(cfg);
}

static void write_zones_to_panel(int idx, GPtrArray *zones[3]) {
    const char *path = config_path("panel.toml");
    for (int z = 0; z < 3; z++) {
        GString *line = g_string_new("");
        g_string_append_printf(line, "%-6s = [", ZONE_NAMES[z]);
        for (guint i = 0; i < zones[z]->len; i++) {
            if (i > 0) g_string_append(line, ", ");
            g_string_append(line, zones[z]->pdata[i]);
        }
        g_string_append_c(line, ']');
        write_toml_panels_key(path, idx, ZONE_NAMES[z], line->str);
        g_string_free(line, true);
    }
}

static void save_custom_zones(int idx, GPtrArray *zones[3]) {
    write_zones_to_panel(idx, zones);
    broadcast("panel");
}

static void free_custom_zones(GPtrArray *zones[3]) {
    for (int z = 0; z < 3; z++) g_ptr_array_unref(zones[z]);
}

static void describe_custom_tok(const char *tok, const char **title,
    const char **icon, char **owned_title)
{
    *owned_title = NULL;
    if (tok[0] == '[') {
        if (strstr(tok, "network") && strstr(tok, "volume") && strstr(tok, "battery")) {
            *title = "Status Group";
            *icon = "preferences-system-symbolic";
        } else {
            *owned_title = g_strdup_printf("Group %s", tok);
            *title = *owned_title;
            *icon = "view-more-symbolic";
        }
        return;
    }
    char id[64] = "";
    size_t n = strlen(tok);
    if (n >= 2 && tok[0] == '"' && tok[n - 1] == '"') {
        size_t cp = MIN(n - 2, sizeof(id) - 1);
        memcpy(id, tok + 1, cp);
        id[cp] = 0;
    }
    for (guint i = 0; i < G_N_ELEMENTS(PANEL_MODULES); i++) {
        if (strcmp(PANEL_MODULES[i].id, id) == 0) {
            *title = PANEL_MODULES[i].title;
            *icon = PANEL_MODULES[i].icon;
            return;
        }
    }
    *owned_title = g_strdup(*id ? id : tok);
    *title = *owned_title;
    *icon = "application-x-executable-symbolic";
}

typedef struct {
    int        idx;
    int        zone;
    int        pos;
    GtkWidget *box;
    GtkWidget *zone_dd;
    GtkWidget *popover;
} CustomItemCtx;

static void custom_ctx_free(gpointer p, GClosure *c) { (void)c; g_free(p); }
static void rebuild_custom_items_box(int idx, GtkWidget *box);

static void on_citem_move(GtkButton *btn, gpointer data) {
    CustomItemCtx *c = data;
    int dir = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "dir"));
    GPtrArray *zones[3];
    load_custom_zones(c->idx, zones);
    GPtrArray *arr = zones[c->zone];
    int to = c->pos + dir;
    if (c->pos >= 0 && c->pos < (int)arr->len && to >= 0 && to < (int)arr->len) {
        gpointer tmp = arr->pdata[c->pos];
        arr->pdata[c->pos] = arr->pdata[to];
        arr->pdata[to] = tmp;
        save_custom_zones(c->idx, zones);
    }
    free_custom_zones(zones);
    rebuild_custom_items_box(c->idx, c->box);
}

static void on_citem_remove(GtkButton *btn, gpointer data) {
    (void)btn;
    CustomItemCtx *c = data;
    GPtrArray *zones[3];
    load_custom_zones(c->idx, zones);
    if (c->pos >= 0 && c->pos < (int)zones[c->zone]->len) {
        g_ptr_array_remove_index(zones[c->zone], c->pos);
        save_custom_zones(c->idx, zones);
    }
    free_custom_zones(zones);
    rebuild_custom_items_box(c->idx, c->box);
}

static void on_citem_zone_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p;
    CustomItemCtx *c = data;
    int nz = (int)gtk_drop_down_get_selected(dd);
    if (nz < 0 || nz >= 3 || nz == c->zone) return;
    GPtrArray *zones[3];
    load_custom_zones(c->idx, zones);
    if (c->pos >= 0 && c->pos < (int)zones[c->zone]->len) {
        char *tok = g_strdup(zones[c->zone]->pdata[c->pos]);
        g_ptr_array_remove_index(zones[c->zone], c->pos);
        g_ptr_array_add(zones[nz], tok);
        save_custom_zones(c->idx, zones);
    }
    free_custom_zones(zones);
    rebuild_custom_items_box(c->idx, c->box);
}

static void on_citem_add_row(GtkListBox *lb, GtkListBoxRow *row, gpointer data) {
    (void)lb;
    if (!row) return;
    CustomItemCtx *c = data;
    const char *id = g_object_get_data(G_OBJECT(row), "mod-id");
    if (!id) return;
    int nz = c->zone_dd ? (int)gtk_drop_down_get_selected(GTK_DROP_DOWN(c->zone_dd)) : 0;
    if (nz < 0 || nz >= 3) nz = 0;

    GPtrArray *zones[3];
    load_custom_zones(c->idx, zones);
    char *tok = strcmp(id, "@status") == 0
        ? g_strdup("[\"network\", \"volume\", \"battery\"]")
        : g_strdup_printf("\"%s\"", id);
    g_ptr_array_add(zones[nz], tok);
    save_custom_zones(c->idx, zones);
    free_custom_zones(zones);

    if (c->popover) gtk_popover_popdown(GTK_POPOVER(c->popover));
    rebuild_custom_items_box(c->idx, c->box);
}

static void rebuild_custom_items_box(int idx, GtkWidget *box) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box)) != NULL)
        gtk_box_remove(GTK_BOX(box), child);

    GPtrArray *zones[3];
    load_custom_zones(idx, zones);

    GtkWidget *group = make_group();
    bool any = false;
    for (int z = 0; z < 3; z++) {
        for (guint i = 0; i < zones[z]->len; i++) {
            any = true;
            const char *tok = zones[z]->pdata[i];
            const char *title = NULL, *icon = NULL;
            char *owned = NULL;
            describe_custom_tok(tok, &title, &icon, &owned);

            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
            gtk_widget_set_margin_start(row, 16);
            gtk_widget_set_margin_end(row, 12);
            gtk_widget_set_margin_top(row, 8);
            gtk_widget_set_margin_bottom(row, 8);

            GtkWidget *img = gtk_image_new_from_icon_name(icon);
            gtk_image_set_pixel_size(GTK_IMAGE(img), 16);
            GtkWidget *lbl = gtk_label_new(title);
            gtk_widget_set_halign(lbl, GTK_ALIGN_START);
            gtk_widget_set_hexpand(lbl, true);
            gtk_box_append(GTK_BOX(row), img);
            gtk_box_append(GTK_BOX(row), lbl);

            GtkWidget *zdd = dd_new_strings((const char *[]){"Start", "Center", "End", NULL});
            gtk_drop_down_set_selected(GTK_DROP_DOWN(zdd), (guint)z);
            CustomItemCtx *cz = g_new0(CustomItemCtx, 1);
            cz->idx = idx; cz->zone = z; cz->pos = (int)i; cz->box = box;
            g_signal_connect_data(zdd, "notify::selected",
                G_CALLBACK(on_citem_zone_changed), cz, custom_ctx_free, 0);
            gtk_box_append(GTK_BOX(row), zdd);

            const struct { const char *ic; int dir; bool en; } mv[] = {
                {"go-up-symbolic", -1, i > 0},
                {"go-down-symbolic", 1, i + 1 < zones[z]->len},
            };
            for (int m = 0; m < 2; m++) {
                GtkWidget *b = gtk_button_new_from_icon_name(mv[m].ic);
                gtk_widget_add_css_class(b, "flat");
                gtk_widget_set_sensitive(b, mv[m].en);
                g_object_set_data(G_OBJECT(b), "dir", GINT_TO_POINTER(mv[m].dir));
                CustomItemCtx *cm = g_new0(CustomItemCtx, 1);
                cm->idx = idx; cm->zone = z; cm->pos = (int)i; cm->box = box;
                g_signal_connect_data(b, "clicked",
                    G_CALLBACK(on_citem_move), cm, custom_ctx_free, 0);
                gtk_box_append(GTK_BOX(row), b);
            }

            GtkWidget *del = gtk_button_new_from_icon_name("list-remove-symbolic");
            gtk_widget_add_css_class(del, "flat");
            CustomItemCtx *cd = g_new0(CustomItemCtx, 1);
            cd->idx = idx; cd->zone = z; cd->pos = (int)i; cd->box = box;
            g_signal_connect_data(del, "clicked",
                G_CALLBACK(on_citem_remove), cd, custom_ctx_free, 0);
            gtk_box_append(GTK_BOX(row), del);

            group_add(group, row);
            g_free(owned);
        }
    }
    free_custom_zones(zones);

    if (!any) {
        GtkWidget *empty = gtk_label_new("No widgets added yet");
        gtk_widget_add_css_class(empty, "dim-label");
        gtk_widget_set_margin_top(empty, 12);
        gtk_widget_set_margin_bottom(empty, 12);
        group_add(group, empty);
    }

    GtkWidget *pop = gtk_popover_new();
    GtkWidget *pbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(pbox, 6);
    gtk_widget_set_margin_end(pbox, 6);
    gtk_widget_set_margin_top(pbox, 6);
    gtk_widget_set_margin_bottom(pbox, 6);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *zlbl = gtk_label_new("Add to");
    gtk_widget_set_halign(zlbl, GTK_ALIGN_START);
    gtk_widget_set_hexpand(zlbl, true);
    GtkWidget *add_zdd = dd_new_strings((const char *[]){"Start", "Center", "End", NULL});
    gtk_box_append(GTK_BOX(top), zlbl);
    gtk_box_append(GTK_BOX(top), add_zdd);
    gtk_box_append(GTK_BOX(pbox), top);

    GtkWidget *sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sc), 300);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), true);

    GtkWidget *mlist = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(mlist), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(mlist, "boxed-list");
    for (guint i = 0; i < G_N_ELEMENTS(PANEL_MODULES); i++) {
        GtkWidget *mrow = gtk_list_box_row_new();
        g_object_set_data(G_OBJECT(mrow), "mod-id", (gpointer)PANEL_MODULES[i].id);
        GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_start(hb, 8);
        gtk_widget_set_margin_end(hb, 8);
        gtk_widget_set_margin_top(hb, 6);
        gtk_widget_set_margin_bottom(hb, 6);
        GtkWidget *ic = gtk_image_new_from_icon_name(PANEL_MODULES[i].icon);
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
        GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 1);
        GtkWidget *tl = gtk_label_new(PANEL_MODULES[i].title);
        gtk_widget_set_halign(tl, GTK_ALIGN_START);
        GtkWidget *dl = gtk_label_new(PANEL_MODULES[i].desc);
        gtk_widget_set_halign(dl, GTK_ALIGN_START);
        gtk_widget_add_css_class(dl, "dim-label");
        gtk_widget_add_css_class(dl, "caption");
        gtk_box_append(GTK_BOX(vb), tl);
        gtk_box_append(GTK_BOX(vb), dl);
        gtk_box_append(GTK_BOX(hb), ic);
        gtk_box_append(GTK_BOX(hb), vb);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(mrow), hb);
        gtk_list_box_append(GTK_LIST_BOX(mlist), mrow);
    }
    CustomItemCtx *ca = g_new0(CustomItemCtx, 1);
    ca->idx = idx; ca->box = box; ca->zone_dd = add_zdd; ca->popover = pop;
    g_signal_connect_data(mlist, "row-activated",
        G_CALLBACK(on_citem_add_row), ca, custom_ctx_free, 0);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), mlist);
    gtk_box_append(GTK_BOX(pbox), sc);
    gtk_popover_set_child(GTK_POPOVER(pop), pbox);

    GtkWidget *add_btn = gtk_menu_button_new();
    gtk_widget_add_css_class(add_btn, "flat");
    GtkWidget *ab_in = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_append(GTK_BOX(ab_in), gtk_image_new_from_icon_name("list-add-symbolic"));
    gtk_box_append(GTK_BOX(ab_in), gtk_label_new("Add Item"));
    gtk_menu_button_set_child(GTK_MENU_BUTTON(add_btn), ab_in);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(add_btn), pop);
    gtk_widget_set_halign(add_btn, GTK_ALIGN_START);
    gtk_widget_set_margin_start(add_btn, 10);
    gtk_widget_set_margin_top(add_btn, 4);
    gtk_widget_set_margin_bottom(add_btn, 6);
    group_add(group, add_btn);

    gtk_box_append(GTK_BOX(box), group);
}

static void seed_custom_from_preset(int idx, const char *from_preset) {
    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_array_t *arr = config_array(cfg, "panels");
    toml_table_t *pcfg = arr ? toml_table_at(arr, idx) : config_table(cfg, "panel");
    bool has_own = pcfg && (toml_array_in(pcfg, "start") || toml_array_in(pcfg, "center")
        || toml_array_in(pcfg, "end"));
    toml_table_t *layouts = config_table(cfg, "layout");
    toml_table_t *src = layouts ? toml_table_in(layouts, from_preset) : NULL;
    if (!has_own && src) {
        GPtrArray *zones[3];
        read_zones_from_table(src, zones);
        write_zones_to_panel(idx, zones);
        free_custom_zones(zones);
    }
    config_free(cfg);
}

static void on_panel_preset_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p;
    PanelEditCtx *ctx = data;
    const char *v[] = {"mac", "windows", "custom", "dock"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= G_N_ELEMENTS(v)) return;
    int idx = ctx->idx;
    GtkWidget *ui = ctx->panels_ui;

    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_array_t *arr = config_array(cfg, "panels");
    toml_table_t *pcfg = arr ? toml_table_at(arr, idx) : config_table(cfg, "panel");
    char *old_pr = g_strdup(config_str(pcfg, "preset", "mac"));
    config_free(cfg);

    if (strcmp(v[s], "custom") == 0 && strcmp(old_pr, "custom") != 0)
        seed_custom_from_preset(idx, old_pr);
    write_panels_str(idx, "preset", v[s]);
    bool bumped = strcmp(v[s], "dock") == 0 && panel_size_at(idx) < 56;
    if (bumped) write_panels_int(idx, "size", 72);
    broadcast("panel");
    if (bumped || strcmp(v[s], "custom") == 0 || strcmp(old_pr, "custom") == 0)
        rebuild_panels_ui(ui);
    g_free(old_pr);
}

static void on_panel_mode_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p;
    PanelEditCtx *ctx = data;
    const char *v[] = {"panel", "dock"};
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= 2) return;
    int idx = ctx->idx;
    GtkWidget *ui = ctx->panels_ui;
    write_panels_str(idx, "mode", v[s]);
    int sz = panel_size_at(idx);
    int new_sz = (s == 1 && sz < 56) ? 72 : (s == 0 && sz >= 56) ? 32 : 0;
    if (new_sz) write_panels_int(idx, "size", new_sz);
    broadcast("panel");
    if (new_sz) rebuild_panels_ui(ui);
}

static void on_panel_size_changed(GtkSpinButton *spin, gpointer data) {
    PanelEditCtx *ctx = data;
    write_panels_int(ctx->idx, "size", (int)gtk_spin_button_get_value(spin));
    broadcast("panel");
}

static void on_panel_autohide_toggle(GtkSwitch *sw, GParamSpec *p, gpointer data) {
    (void)p;
    PanelEditCtx *ctx = data;
    write_panels_bool(ctx->idx, "autohide", gtk_switch_get_active(sw));
    broadcast("panel");
}

static void on_panel_remove_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    PanelEditCtx *ctx = data;
    delete_panels_block(ctx->idx);
    broadcast("panel");
    rebuild_panels_ui(ctx->panels_ui);
}

static void on_panel_add_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    GtkWidget *panels_ui = data;
    append_panels_block(DEFAULT_PANEL_BLOCK);
    broadcast("panel");
    rebuild_panels_ui(panels_ui);
}

static const char *LAYOUT_BLOCKS[] = {
    "\n[[panels]]\nid = \"main\"\nedge = \"top\"\nsize = 32\npreset = \"mac\"\nmode = \"panel\"\n"
    "\n[[panels]]\nid = \"dock\"\nedge = \"bottom\"\nsize = 72\npreset = \"dock\"\nmode = \"dock\"\n",
    "\n[[panels]]\nid = \"main\"\nedge = \"bottom\"\nsize = 52\npreset = \"windows\"\nmode = \"panel\"\n",
};

static void on_panel_layout_changed(GtkDropDown *dd, GParamSpec *p, gpointer panels_ui) {
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= G_N_ELEMENTS(LAYOUT_BLOCKS)) return;
    while (delete_panels_block(0));
    append_panels_block(LAYOUT_BLOCKS[s]);
    broadcast("panel");
    rebuild_panels_ui(panels_ui);
}

static GtkWidget *layout_dropdown(GtkWidget *panels_ui) {
    GtkWidget *dd = dd_new_strings((const char *[]){"Mac: top bar and dock", "Windows: bottom taskbar", NULL});
    char *ptoml = NULL;
    g_file_get_contents(config_path("panel.toml"), &ptoml, NULL, NULL);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), ptoml && strstr(ptoml, "\"dock\"") ? 0 : 1);
    g_free(ptoml);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(on_panel_layout_changed), panels_ui);
    return dd;
}

// settings group for the [[panels]] entry at idx
static GtkWidget *build_single_panel_group(int idx, toml_table_t *pcfg,
    GtkWidget *panels_ui)
{
    PanelEditCtx *ctx = g_new0(PanelEditCtx, 1);
    ctx->idx        = idx;
    ctx->panels_ui  = panels_ui;

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_top(hdr, 16);
    gtk_widget_set_margin_bottom(hdr, 4);

    char label_text[32];
    snprintf(label_text, sizeof(label_text), "Panel %d", idx + 1);
    GtkWidget *hdr_lbl = gtk_label_new(label_text);
    gtk_widget_add_css_class(hdr_lbl, "heading");
    gtk_widget_set_halign(hdr_lbl, GTK_ALIGN_START);
    gtk_widget_set_hexpand(hdr_lbl, true);
    gtk_box_append(GTK_BOX(hdr), hdr_lbl);

    GtkWidget *rem_btn = gtk_button_new_with_label("Remove");
    gtk_widget_add_css_class(rem_btn, "destructive-action");
    g_signal_connect_data(rem_btn, "clicked",
        G_CALLBACK(on_panel_remove_clicked), ctx, panels_ctx_free, 0);
    gtk_box_append(GTK_BOX(hdr), rem_btn);

    GtkWidget *group = make_group();

    GtkWidget *edge_dd = dd_new_strings(
        (const char *[]){"Top", "Bottom", "Left", "Right", NULL});
    const char *cur_edge = config_str(pcfg, "edge", "top");
    const char *ev[] = {"top","bottom","left","right"};
    for (int i = 0; i < 4; i++)
        if (strcmp(cur_edge, ev[i]) == 0)
            { gtk_drop_down_set_selected(GTK_DROP_DOWN(edge_dd), i); break; }
    PanelEditCtx *ctx_edge = g_new0(PanelEditCtx, 1);
    *ctx_edge = *ctx;
    g_signal_connect_data(edge_dd, "notify::selected",
        G_CALLBACK(on_panel_edge_changed), ctx_edge, panels_ctx_free, 0);
    group_add(group,
        srow("Position", "Screen edge this panel docks to", edge_dd, 16));

    GtkWidget *mode_dd = dd_new_strings(
        (const char *[]){"Panel  (full-width bar)", "Dock  (floating island)", NULL});
    const char *cur_mode = config_str(pcfg, "mode", "panel");
    if (strcmp(cur_mode, "dock") == 0)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(mode_dd), 1);
    PanelEditCtx *ctx_mode = g_new0(PanelEditCtx, 1);
    *ctx_mode = *ctx;
    g_signal_connect_data(mode_dd, "notify::selected",
        G_CALLBACK(on_panel_mode_changed), ctx_mode, panels_ctx_free, 0);
    group_add(group,
        srow("Mode", "Full-width panel bar or centered floating dock", mode_dd, 16));

    GtkWidget *ah_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(ah_sw),
        config_bool(pcfg, "autohide", false));
    PanelEditCtx *ctx_ah = g_new0(PanelEditCtx, 1);
    *ctx_ah = *ctx;
    g_signal_connect_data(ah_sw, "notify::active",
        G_CALLBACK(on_panel_autohide_toggle), ctx_ah, panels_ctx_free, 0);
    group_add(group,
        srow("Autohide", "Hide when windows are maximized or near the panel", ah_sw, 16));

    GtkWidget *pr_dd = dd_new_strings(
        (const char *[]){"Mac: menu, clock in the middle, status",
                         "Windows: start, taskbar, status, clock",
                         "Custom", "Dock: pinned and open apps", NULL});
    const char *cur_pr = config_str(pcfg, "preset", "mac");
    if (strcmp(cur_pr, "windows") == 0)     gtk_drop_down_set_selected(GTK_DROP_DOWN(pr_dd), 1);
    else if (strcmp(cur_pr, "custom") == 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(pr_dd), 2);
    else if (strcmp(cur_pr, "dock") == 0)   gtk_drop_down_set_selected(GTK_DROP_DOWN(pr_dd), 3);
    PanelEditCtx *ctx_preset = g_new0(PanelEditCtx, 1);
    *ctx_preset = *ctx;
    g_signal_connect_data(pr_dd, "notify::selected",
        G_CALLBACK(on_panel_preset_changed), ctx_preset, panels_ctx_free, 0);
    group_add(group,
        srow("Items", "What this panel shows, use Layout above to move panels", pr_dd, 16));

    GtkWidget *h_spin = new_spin(24, 96, 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(h_spin),
        (double)config_int(pcfg, "size", 32));
    PanelEditCtx *ctx_size = g_new0(PanelEditCtx, 1);
    *ctx_size = *ctx;
    g_signal_connect_data(h_spin, "value-changed",
        G_CALLBACK(on_panel_size_changed), ctx_size, panels_ctx_free, 0);
    group_add(group,
        srow("Height", "Panel thickness in pixels", h_spin, 16));

    GtkWidget *wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(wrapper), hdr);
    gtk_box_append(GTK_BOX(wrapper), group);

    if (strcmp(cur_pr, "custom") == 0) {
        GtkWidget *ihdr = gtk_label_new("Panel Items");
        gtk_widget_add_css_class(ihdr, "heading");
        gtk_widget_set_halign(ihdr, GTK_ALIGN_START);
        gtk_widget_set_margin_top(ihdr, 10);
        gtk_widget_set_margin_bottom(ihdr, 4);
        gtk_box_append(GTK_BOX(wrapper), ihdr);

        GtkWidget *cbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        rebuild_custom_items_box(idx, cbox);
        gtk_box_append(GTK_BOX(wrapper), cbox);
    }

    // ctx is owned by the rem_btn closure, the copies by their own
    return wrapper;
}

// repopulate panels_ui from panel.toml
static void rebuild_panels_ui(GtkWidget *panels_ui) {
    if (!panels_ui) return;  // the home page has no panel list to refresh
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(panels_ui)) != NULL)
        gtk_box_remove(GTK_BOX(panels_ui), child);

    toml_table_t *cfg = config_load(config_path("panel.toml"));
    toml_array_t *arr = config_array(cfg, "panels");
    int n = arr ? toml_array_nelem(arr) : 0;

    if (n > 0) {
        for (int i = 0; i < n; i++) {
            toml_table_t *pcfg = toml_table_at(arr, i);
            gtk_box_append(GTK_BOX(panels_ui),
                build_single_panel_group(i, pcfg, panels_ui));
        }
    } else {
        toml_table_t *pcfg = config_table(cfg, "panel");
        gtk_box_append(GTK_BOX(panels_ui),
            build_single_panel_group(0, pcfg, panels_ui));
    }

    config_free(cfg);
}

static const char *panel_font_labels[] = {
    "8","9","10","11","12","13","14","15","16","17","18","19","20",
    "21","22","23","24","25","26","27","28", NULL
};

static void on_panel_font_size_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    guint i = gtk_drop_down_get_selected(dd);
    if (i > 20) return;
    write_toml_int(config_path("panel.toml"), NULL, "font_size", 8 + (int)i);
    ipc_call("org.obwl.Panel", "/org/obwl/Panel", "org.obwl.Panel", "Reload", NULL);
}

static void on_show_pct_toggled(GtkSwitch *sw, GParamSpec *p, gpointer data) {
    char section[64];
    snprintf(section, sizeof(section), "modules.%s", (const char *)g_object_get_data(G_OBJECT(sw), "module"));
    write_toml_raw(config_path("panel.toml"), section, "show_percentage",
        gtk_switch_get_active(sw) ? "true" : "false");
    broadcast("panel");
}

static GtkWidget *build_panel_page(void) {
    if (ensure_panel_toml_file(getenv("HOME") ?: "/tmp"))
        broadcast("panel");

    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Panel");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 4);
    gtk_box_append(GTK_BOX(page), title);

    GtkWidget *panels_ui = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_set_data(G_OBJECT(page), "panels-ui", panels_ui);
    rebuild_panels_ui(panels_ui);

    GtkWidget *layout_dd = layout_dropdown(panels_ui);
    GtkWidget *layout_group = make_group();
    group_add(layout_group, srow("Layout", "Replaces your panels with a preset arrangement", layout_dd, 16));
    gtk_box_append(GTK_BOX(page), layout_group);

    gtk_box_append(GTK_BOX(page), panels_ui);

    GtkWidget *add_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_margin_top(add_row, 12);
    gtk_widget_set_margin_bottom(add_row, 4);
    GtkWidget *add_btn = gtk_button_new();
    gtk_widget_add_css_class(add_btn, "flat");
    GtkWidget *add_inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *add_ic = gtk_image_new_from_icon_name("list-add-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(add_ic), 16);
    GtkWidget *add_lbl = gtk_label_new("Add Panel");
    gtk_box_append(GTK_BOX(add_inner), add_ic);
    gtk_box_append(GTK_BOX(add_inner), add_lbl);
    gtk_button_set_child(GTK_BUTTON(add_btn), add_inner);
    g_signal_connect(add_btn, "clicked", G_CALLBACK(on_panel_add_clicked), panels_ui);
    gtk_box_append(GTK_BOX(add_row), add_btn);
    gtk_box_append(GTK_BOX(page), add_row);

    // battery shows its percentage by default and volume does not
    gtk_box_append(GTK_BOX(page), section_header("Status Icons"));
    GtkWidget *status_group = make_group();
    toml_table_t *scfg = config_load(config_path("panel.toml"));
    toml_table_t *smods = config_table(scfg, "modules");
    const struct { const char *label, *module; bool def; } pct[] = {
        {"Battery percentage", "battery", true},
        {"Volume percentage", "volume", false},
    };
    for (guint i = 0; i < G_N_ELEMENTS(pct); i++) {
        GtkWidget *sw = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(sw), config_bool(
            smods ? toml_table_in(smods, pct[i].module) : NULL, "show_percentage", pct[i].def));
        g_object_set_data(G_OBJECT(sw), "module", (gpointer)pct[i].module);
        g_signal_connect(sw, "notify::active", G_CALLBACK(on_show_pct_toggled), NULL);
        group_add(status_group, srow(pct[i].label, NULL, sw, 16));
    }
    config_free(scfg);
    gtk_box_append(GTK_BOX(page), status_group);

    gtk_box_append(GTK_BOX(page), section_header("Panel Text"));
    GtkWidget *text_group = make_group();
    toml_table_t *pfcfg = config_load(config_path("panel.toml"));
    long cur_fs = config_int(pfcfg, "font_size", 13);
    config_free(pfcfg);
    GtkWidget *fs_dd = dd_new_strings(panel_font_labels);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(fs_dd),
        (guint)CLAMP(cur_fs, 8, 28) - 8);
    g_signal_connect(fs_dd, "notify::selected",
        G_CALLBACK(on_panel_font_size_changed), NULL);
    group_add(text_group, srow("Font Size",
        "Text size for clock, taskbar, and indicators", fs_dd, 16));
    gtk_box_append(GTK_BOX(page), text_group);

    gtk_box_append(GTK_BOX(page), section_header("App Launcher"));
    GtkWidget *launcher_group = make_group();

    toml_table_t *cfg  = config_load(config_path("panel.toml"));
    toml_table_t *lcfg = config_table(cfg, "launcher");

    GtkWidget *launcher_style_dd = dd_new_strings(
        (const char *[]){"Spotlight  (compact list)", "Grid  (large icons)", NULL});
    const char *cur_ls = config_str(lcfg, "style", "spotlight");
    if (strcmp(cur_ls, "grid") == 0)
        gtk_drop_down_set_selected(GTK_DROP_DOWN(launcher_style_dd), 1);
    g_signal_connect(launcher_style_dd, "notify::selected",
        G_CALLBACK(on_launcher_style_changed), NULL);
    group_add(launcher_group, srow("Launcher Style",
        "How apps are displayed in Super+Space launcher", launcher_style_dd, 16));
    gtk_box_append(GTK_BOX(page), launcher_group);

    gtk_box_append(GTK_BOX(page), section_header("Style"));
    GtkWidget *style_group = make_group();
    GtkWidget *css_btn = gtk_button_new_with_label("Edit panel.css");
    g_signal_connect(css_btn, "clicked", G_CALLBACK(on_edit_css_clicked), NULL);
    group_add(style_group,
        srow("Custom CSS", "Edit ~/.config/obwl/panel.css directly", css_btn, 16));
    gtk_box_append(GTK_BOX(page), style_group);

    config_free(cfg);
    return page;
}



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
        GtkWidget *spin = new_spin(0, 7200, 30);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(spin),
            (double)config_int(idlecfg, rows[i].key, rows[i].def));

        char *key_copy = g_strdup(rows[i].key);
        g_signal_connect_data(spin, "value-changed",
            G_CALLBACK(on_idle_spin_changed),
            key_copy, closure_free, 0);

        group_add(g1, srow(rows[i].label, rows[i].sub, spin, 16));
    }

    gtk_box_append(GTK_BOX(page), g1);

    GtkWidget *info = gtk_label_new("Changes apply immediately.");
    gtk_widget_add_css_class(info, "caption");
    gtk_widget_add_css_class(info, "dim-label");
    gtk_widget_set_halign(info, GTK_ALIGN_START);
    gtk_widget_set_margin_top(info, 8);
    gtk_box_append(GTK_BOX(page), info);

    config_free(cfg);
    return page;
}



// desktop menu appearance from desktop.toml

static void on_desktop_menu_radius_changed(GtkSpinButton *spin, gpointer data) {
    (void)data;
    int val = (int)gtk_spin_button_get_value(spin);
    write_toml_int(config_path("desktop.toml"), "menu", "radius", val);
    ipc_call("org.obwl.Desktop", "/org/obwl/Desktop", "org.obwl.Desktop", "Reload", NULL);
}

static void on_desktop_menu_shadow_toggled(GtkSwitch *sw, GParamSpec *pspec, gpointer data) {
    (void)pspec; (void)data;
    bool active = gtk_switch_get_active(sw);
    write_toml_str(config_path("desktop.toml"), "menu", "shadow", active ? "true" : "false");
    ipc_call("org.obwl.Desktop", "/org/obwl/Desktop", "org.obwl.Desktop", "Reload", NULL);
}

static void on_desktop_menu_border_toggled(GtkSwitch *sw, GParamSpec *pspec, gpointer data) {
    (void)pspec; (void)data;
    bool active = gtk_switch_get_active(sw);
    write_toml_str(config_path("desktop.toml"), "menu", "border", active ? "true" : "false");
    ipc_call("org.obwl.Desktop", "/org/obwl/Desktop", "org.obwl.Desktop", "Reload", NULL);
}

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

    char *ws_str = rc_xml_get_tag("number", "4");
    int ws_n = atoi(ws_str);
    GtkWidget *ws_spin = new_spin(1, 10, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ws_spin), ws_n);
    g_free(ws_str);
    ensure_ws_keybinds(true);
    g_signal_connect(ws_spin, "value-changed",
        G_CALLBACK(on_ws_count_changed), NULL);
    group_add(g1, srow("Number of Workspaces",
        "Applies immediately - switch with Super+1..9, 0",
        ws_spin, 16));

    gtk_box_append(GTK_BOX(page), g1);

    gtk_box_append(GTK_BOX(page), section_header("Workspace Names"));
    g_ws_names = make_group();
    g_ws_entries = g_ptr_array_new();
    fill_ws_names(gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ws_spin)));
    gtk_box_append(GTK_BOX(page), g_ws_names);

    gtk_box_append(GTK_BOX(page), section_header("Window Behaviour"));
    GtkWidget *g2 = make_group();

    char *fm = rc_xml_get_tag("followMouse", "no");
    GtkWidget *focus_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(focus_sw), strcmp(fm, "yes") == 0);
    g_free(fm);
    g_signal_connect(focus_sw, "notify::active",
        G_CALLBACK(on_follow_mouse_toggle), NULL);
    group_add(g2, srow("Focus Follows Mouse",
        "Focus windows by hovering without clicking",
        focus_sw, 16));

    char *rf = rc_xml_get_tag("raiseOnFocus", "yes");
    GtkWidget *raise_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(raise_sw), strcmp(rf, "yes") == 0);
    g_free(rf);
    g_signal_connect(raise_sw, "notify::active",
        G_CALLBACK(on_raise_focus_toggle), NULL);
    group_add(g2, srow("Raise on Focus",
        "Bring window to front when focused",
        raise_sw, 16));

    gtk_box_append(GTK_BOX(page), g2);

    return page;
}

static GtkWidget *build_menu_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Desktop Menu");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Style & Glass Effect"));
    GtkWidget *g = make_group();

    toml_table_t *cfg = config_load(config_path("desktop.toml"));
    toml_table_t *mcfg = config_table(cfg, "menu");
    bool shadow = config_bool(mcfg, "shadow", true);
    bool border = config_bool(mcfg, "border", true);
    long radius = config_int(mcfg, "radius", 12);
    config_free(cfg);

    GtkWidget *rad_spin = new_spin(4, 24, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(rad_spin), (double)radius);
    g_signal_connect(rad_spin, "value-changed",
        G_CALLBACK(on_desktop_menu_radius_changed), NULL);
    group_add(g, srow("Corner Radius",
        "Curvature radius of the menu corners (px)", rad_spin, 16));

    GtkWidget *sw_shadow = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sw_shadow), shadow);
    g_signal_connect(sw_shadow, "notify::active",
        G_CALLBACK(on_desktop_menu_shadow_toggled), NULL);
    group_add(g, srow("Drop Shadow",
        "Subtle ambient depth shadow behind the menu", sw_shadow, 16));

    GtkWidget *sw_border = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(sw_border), border);
    g_signal_connect(sw_border, "notify::active",
        G_CALLBACK(on_desktop_menu_border_toggled), NULL);
    group_add(g, srow("Glass Border",
        "Fine border outline matching current theme", sw_border, 16));

    gtk_box_append(GTK_BOX(page), g);

    GtkWidget *info = gtk_label_new(
        "The desktop right-click menu is a GPU-accelerated GTK4 menu with themed symbolic icons. "
        "Changes apply immediately in real-time.");
    gtk_label_set_wrap(GTK_LABEL(info), true);
    gtk_label_set_xalign(GTK_LABEL(info), 0.0);
    gtk_widget_add_css_class(info, "caption");
    gtk_widget_add_css_class(info, "dim-label");
    gtk_widget_set_margin_top(info, 12);
    gtk_box_append(GTK_BOX(page), info);

    return page;
}

// mouse and touchpad write into the rc.xml <libinput> block. each tag is
// single occurrence so rc_xml_set_tag updates it in place

static void on_pointer_speed_changed(GtkSpinButton *s, gpointer d) {
    (void)d;
    char buf[16];
    snprintf(buf, sizeof(buf), "%.2f", gtk_spin_button_get_value(s));
    rc_xml_set_tag("pointerSpeed", buf);
}

static void on_natural_scroll_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    rc_xml_set_tag("naturalScroll", gtk_switch_get_active(sw) ? "yes" : "no");
}

static void on_tap_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    rc_xml_set_tag("tap", gtk_switch_get_active(sw) ? "yes" : "no");
}

static void on_dwt_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    rc_xml_set_tag("disableWhileTyping", gtk_switch_get_active(sw) ? "yes" : "no");
}

static GtkWidget *build_input_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Mouse & Touchpad");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Mouse"));
    GtkWidget *gm = make_group();

    char *ps = rc_xml_get_tag("pointerSpeed", "0.0");
    GtkWidget *ps_spin = new_spin(-1.0, 1.0, 0.1);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(ps_spin), 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ps_spin), g_ascii_strtod(ps, NULL));
    g_free(ps);
    g_signal_connect(ps_spin, "value-changed",
        G_CALLBACK(on_pointer_speed_changed), NULL);
    group_add(gm, srow("Pointer Speed",
        "Cursor acceleration, -1 slow to 1 fast (0 is the default)",
        ps_spin, 16));

    gtk_box_append(GTK_BOX(page), gm);

    gtk_box_append(GTK_BOX(page), section_header("Touchpad"));
    GtkWidget *gt = make_group();

    char *ns = rc_xml_get_tag("naturalScroll", "yes");
    GtkWidget *ns_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(ns_sw), strcmp(ns, "yes") == 0);
    g_free(ns);
    g_signal_connect(ns_sw, "notify::active",
        G_CALLBACK(on_natural_scroll_toggle), NULL);
    group_add(gt, srow("Natural Scrolling",
        "Content follows finger direction", ns_sw, 16));

    char *tp = rc_xml_get_tag("tap", "yes");
    GtkWidget *tp_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(tp_sw), strcmp(tp, "yes") == 0);
    g_free(tp);
    g_signal_connect(tp_sw, "notify::active",
        G_CALLBACK(on_tap_toggle), NULL);
    group_add(gt, srow("Tap to Click",
        "Tap the touchpad to click", tp_sw, 16));

    char *dwt = rc_xml_get_tag("disableWhileTyping", "yes");
    GtkWidget *dwt_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(dwt_sw), strcmp(dwt, "yes") == 0);
    g_free(dwt);
    g_signal_connect(dwt_sw, "notify::active",
        G_CALLBACK(on_dwt_toggle), NULL);
    group_add(gt, srow("Disable While Typing",
        "Ignore the touchpad while the keyboard is active", dwt_sw, 16));

    gtk_box_append(GTK_BOX(page), gt);

    return page;
}

// repeat and numlock also go in rc.xml <keyboard>

static void on_repeat_rate_changed(GtkSpinButton *s, gpointer d) {
    (void)d;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", (int)gtk_spin_button_get_value(s));
    rc_xml_set_tag("repeatRate", buf);
}

static void on_repeat_delay_changed(GtkSpinButton *s, gpointer d) {
    (void)d;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", (int)gtk_spin_button_get_value(s));
    rc_xml_set_tag("repeatDelay", buf);
}

static void on_numlock_toggle(GtkSwitch *sw, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    rc_xml_set_tag("numlock", gtk_switch_get_active(sw) ? "on" : "off");
}

// the layout lives in XKB_DEFAULT_LAYOUT which labwc reads from its
// environment file at startup so this applies next login
static char *env_file_get(const char *key, const char *fallback) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/environment", home);
    char *content = NULL;
    char *val = g_strdup(fallback);
    if (g_file_get_contents(path, &content, NULL, NULL)) {
        char *prefix = g_strdup_printf("%s=", key);
        char **lines = g_strsplit(content, "\n", -1);
        for (int i = 0; lines[i]; i++) {
            if (g_str_has_prefix(lines[i], prefix)) {
                g_free(val);
                val = g_strdup(lines[i] + strlen(prefix));
                break;
            }
        }
        g_strfreev(lines);
        g_free(prefix);
        g_free(content);
    }
    return val;
}

static void env_file_set(const char *key, const char *value) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/environment", home);
    char *content = NULL;
    if (!g_file_get_contents(path, &content, NULL, NULL))
        content = g_strdup("");

    char *prefix = g_strdup_printf("%s=", key);
    char **lines = g_strsplit(content, "\n", -1);
    g_free(content);
    GString *out = g_string_new("");
    for (int i = 0; lines[i]; i++) {
        if (g_str_has_prefix(lines[i], prefix)) continue;       // drop old
        if (lines[i][0] == '\0' && lines[i + 1] == NULL) continue; // drop trailing blank
        g_string_append_printf(out, "%s\n", lines[i]);
    }
    g_string_append_printf(out, "%s=%s\n", key, value);
    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines);
    g_free(prefix);
    g_string_free(out, true);
}

static const struct { const char *code; const char *label; } KB_LAYOUTS[] = {
    {"us", "English (US)"}, {"gb", "English (UK)"}, {"de", "German"},
    {"fr", "French"}, {"es", "Spanish"}, {"it", "Italian"},
    {"pt", "Portuguese"}, {"ru", "Russian"}, {"ua", "Ukrainian"},
    {"pl", "Polish"}, {"cz", "Czech"}, {"se", "Swedish"},
    {"no", "Norwegian"}, {"dk", "Danish"}, {"fi", "Finnish"},
    {"tr", "Turkish"}, {"gr", "Greek"}, {"jp", "Japanese"}, {"in", "Indian"},
};

static void on_layout_changed(GtkDropDown *dd, GParamSpec *p, gpointer d) {
    (void)p; (void)d;
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel < G_N_ELEMENTS(KB_LAYOUTS))
        env_file_set("XKB_DEFAULT_LAYOUT", KB_LAYOUTS[sel].code);
}

static void on_kbd_backlight(GtkRange *r, gpointer data) {
    (void)data;
    char *cmd = g_strdup_printf("brightnessctl -d '*kbd_backlight*' set %.0f%%", gtk_range_get_value(r));
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

static GtkWidget *build_keyboard_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Keyboard");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Typing"));
    GtkWidget *g = make_group();

    char *rd = rc_xml_get_tag("repeatDelay", "600");
    GtkWidget *rd_spin = new_spin(100, 2000, 50);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(rd_spin), atoi(rd));
    g_free(rd);
    g_signal_connect(rd_spin, "value-changed",
        G_CALLBACK(on_repeat_delay_changed), NULL);
    group_add(g, srow("Repeat Delay",
        "Milliseconds before a held key starts repeating", rd_spin, 16));

    char *rr = rc_xml_get_tag("repeatRate", "25");
    GtkWidget *rr_spin = new_spin(1, 100, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(rr_spin), atoi(rr));
    g_free(rr);
    g_signal_connect(rr_spin, "value-changed",
        G_CALLBACK(on_repeat_rate_changed), NULL);
    group_add(g, srow("Repeat Rate",
        "Repeated characters per second while a key is held", rr_spin, 16));

    gtk_box_append(GTK_BOX(page), g);

    gtk_box_append(GTK_BOX(page), section_header("Behaviour"));
    GtkWidget *g2 = make_group();

    char *nl = rc_xml_get_tag("numlock", "on");
    GtkWidget *nl_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(nl_sw), strcmp(nl, "on") == 0);
    g_free(nl);
    g_signal_connect(nl_sw, "notify::active",
        G_CALLBACK(on_numlock_toggle), NULL);
    group_add(g2, srow("Num Lock at Login",
        "Enable the numeric keypad when a keyboard is connected", nl_sw, 16));

    gtk_box_append(GTK_BOX(page), g2);

    // -m prints name class cur pct max
    char *kb = NULL;
    g_spawn_command_line_sync("brightnessctl -m -d '*kbd_backlight*'", &kb, NULL, NULL, NULL);
    char **f = g_strsplit(kb ? kb : "", ",", -1);
    if (g_strv_length(f) >= 4) {
        gtk_box_append(GTK_BOX(page), section_header("Backlight"));
        GtkWidget *g4 = make_group();
        GtkWidget *kb_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 5);
        gtk_range_set_value(GTK_RANGE(kb_scale), atoi(f[3]));
        gtk_scale_set_draw_value(GTK_SCALE(kb_scale), true);
        gtk_widget_set_size_request(kb_scale, 180, -1);
        gtk_widget_set_valign(kb_scale, GTK_ALIGN_CENTER);
        g_signal_connect(kb_scale, "value-changed", G_CALLBACK(on_kbd_backlight), NULL);
        group_add(g4, srow("Keyboard Brightness", "Backlight level in percent", kb_scale, 16));
        gtk_box_append(GTK_BOX(page), g4);
    }
    g_strfreev(f);
    g_free(kb);

    gtk_box_append(GTK_BOX(page), section_header("Layout"));
    GtkWidget *g3 = make_group();

    GtkStringList *layouts = gtk_string_list_new(NULL);
    char *cur_layout = env_file_get("XKB_DEFAULT_LAYOUT", "us");
    guint layout_sel = 0;
    for (guint i = 0; i < G_N_ELEMENTS(KB_LAYOUTS); i++) {
        gtk_string_list_append(layouts, KB_LAYOUTS[i].label);
        if (strcmp(cur_layout, KB_LAYOUTS[i].code) == 0) layout_sel = i;
    }
    g_free(cur_layout);
    GtkWidget *layout_dd = new_dd(G_LIST_MODEL(layouts));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(layout_dd), layout_sel);
    g_signal_connect(layout_dd, "notify::selected",
        G_CALLBACK(on_layout_changed), NULL);
    group_add(g3, srow("Keyboard Layout",
        "Applied at next login", layout_dd, 16));

    gtk_box_append(GTK_BOX(page), g3);

    return page;
}

// append before </keyboard> rather than rewriting existing binds. values are
// escaped so a stray quote can't corrupt the xml
static void rc_xml_append_keybind(const char *key, const char *cmd) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    if (!g_file_get_contents(path, &rc, NULL, NULL)) return;

    char *ekey = g_markup_escape_text(key, -1);
    char *ecmd = g_markup_escape_text(cmd, -1);
    char *block = g_strdup_printf(
        "    <keybind key=\"%s\">\n"
        "      <action name=\"Execute\"><command>%s</command></action>\n"
        "    </keybind>\n  ", ekey, ecmd);

    GString *out = g_string_new(rc);
    g_free(rc);
    char *close = strstr(out->str, "</keyboard>");
    if (close) {
        g_string_insert(out, close - out->str, block);
        g_file_set_contents(path, out->str, -1, NULL);
        g_spawn_command_line_async("labwc -r", NULL);
    }
    g_string_free(out, true);
    g_free(block); g_free(ekey); g_free(ecmd);
}

// delete the first keybind block matching key verbatim. it came from the
// file so there's no escaping round trip
static void rc_xml_delete_keybind(const char *key) {
    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    if (!g_file_get_contents(path, &rc, NULL, NULL)) return;

    char *needle = g_strdup_printf("<keybind key=\"%s\">", key);
    GString *out = g_string_new(rc);
    g_free(rc);
    char *start = strstr(out->str, needle);
    char *end = start ? strstr(start, "</keybind>") : NULL;
    if (start && end) {
        while (start > out->str && (start[-1] == ' ' || start[-1] == '\t'))
            start--;
        end += strlen("</keybind>");
        if (*end == '\n') end++;
        g_string_erase(out, start - out->str, end - start);
        g_file_set_contents(path, out->str, -1, NULL);
        g_spawn_command_line_async("labwc -r", NULL);
    }
    g_string_free(out, true);
    g_free(needle);
}

typedef struct {
    GtkWidget *key_entry;
    GtkWidget *cmd_entry;
    GtkWidget *list;
} ShortcutCtx;

static void rebuild_shortcuts_list(GtkWidget *list);

static void on_remove_shortcut(GtkButton *btn, gpointer data) {
    (void)data;
    const char *key = g_object_get_data(G_OBJECT(btn), "bind-key");
    GtkWidget *list = gtk_widget_get_ancestor(GTK_WIDGET(btn), GTK_TYPE_LIST_BOX);
    rc_xml_delete_keybind(key);
    if (list) rebuild_shortcuts_list(list);
}

// repopulate the shortcuts list from rc.xml
static void rebuild_shortcuts_list(GtkWidget *list) {
    gtk_list_box_remove_all(GTK_LIST_BOX(list));

    const char *home = getenv("HOME") ?: "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    if (!g_file_get_contents(path, &rc, NULL, NULL)) return;

    const char *open = "<keybind key=\"";
    char *p = rc;
    while ((p = strstr(p, open)) != NULL) {
        p += strlen(open);
        char *kend = strchr(p, '"');
        if (!kend) break;
        char *key = g_strndup(p, kend - p);

        char *kbend = strstr(kend, "</keybind>");
        char *nm = strstr(kend, "name=\"");
        char *action = NULL;
        if (nm && (!kbend || nm < kbend)) {
            nm += strlen("name=\"");
            char *nend = strchr(nm, '"');
            if (nend) action = g_strndup(nm, nend - nm);
        }

        GtkWidget *ctl = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *key_lbl = gtk_label_new(key);
        gtk_widget_add_css_class(key_lbl, "dim-label");
        gtk_box_append(GTK_BOX(ctl), key_lbl);

        if (action && strcmp(action, "Execute") == 0) {
            GtkWidget *rm = gtk_button_new_from_icon_name("user-trash-symbolic");
            gtk_widget_add_css_class(rm, "flat");
            g_object_set_data_full(G_OBJECT(rm), "bind-key", g_strdup(key), g_free);
            g_signal_connect(rm, "clicked", G_CALLBACK(on_remove_shortcut), NULL);
            gtk_box_append(GTK_BOX(ctl), rm);
        }
        group_add(list, srow(action ? action : "Action", NULL, ctl, 16));

        g_free(key);
        g_free(action);
        p = kbend ? kbend : kend;
    }
    g_free(rc);
}

// labwc wants dash separated modifiers like W-e or A-S-Return. a space
// or '+' means the user typed a different convention
static bool shortcut_key_valid(const char *key) {
    return !strchr(key, ' ') && !strchr(key, '+');
}

static void on_add_shortcut(GtkButton *btn, gpointer data) {
    (void)btn;
    ShortcutCtx *c = data;
    const char *key = gtk_editable_get_text(GTK_EDITABLE(c->key_entry));
    const char *cmd = gtk_editable_get_text(GTK_EDITABLE(c->cmd_entry));
    if (!key || !*key || !cmd || !*cmd) return;
    if (!shortcut_key_valid(key)) {
        gtk_widget_add_css_class(c->key_entry, "error");
        gtk_widget_set_tooltip_text(c->key_entry,
            "Use dash-separated modifiers like W-e or A-S-Return");
        return;
    }
    gtk_widget_remove_css_class(c->key_entry, "error");
    gtk_widget_set_tooltip_text(c->key_entry, NULL);
    rc_xml_append_keybind(key, cmd);
    gtk_editable_set_text(GTK_EDITABLE(c->key_entry), "");
    gtk_editable_set_text(GTK_EDITABLE(c->cmd_entry), "");
    rebuild_shortcuts_list(c->list);
}

static GtkWidget *build_shortcuts_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Shortcuts");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Add Custom Shortcut"));
    GtkWidget *add_group = make_group();

    GtkWidget *key_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(key_entry), "e.g. W-e");
    group_add(add_group, srow("Key Combination",
        "Modifiers W super, A alt, S shift, C ctrl (e.g. W-S-Return)",
        key_entry, 16));

    GtkWidget *cmd_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(cmd_entry), "e.g. foot");
    group_add(add_group, srow("Command",
        "Program to run when the keys are pressed", cmd_entry, 16));

    GtkWidget *add_btn = gtk_button_new_with_label("Add Shortcut");
    gtk_widget_add_css_class(add_btn, "suggested-action");
    gtk_widget_set_halign(add_btn, GTK_ALIGN_END);
    gtk_widget_set_margin_top(add_btn, 8);
    ShortcutCtx *ctx = g_new0(ShortcutCtx, 1);
    ctx->key_entry = key_entry;
    ctx->cmd_entry = cmd_entry;
    g_object_set_data_full(G_OBJECT(add_btn), "sc", ctx, g_free);
    g_signal_connect(add_btn, "clicked", G_CALLBACK(on_add_shortcut), ctx);

    gtk_box_append(GTK_BOX(page), add_group);
    gtk_box_append(GTK_BOX(page), add_btn);

    gtk_box_append(GTK_BOX(page), section_header("Current Shortcuts"));
    GtkWidget *list = make_group();
    ctx->list = list;
    rebuild_shortcuts_list(list);

    gtk_box_append(GTK_BOX(page), list);

    return page;
}

// network and bluetooth reuse the control center panels so libnm and bluez
// stay in one place. they live as long as the settings window
static GtkWidget *build_network_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Wi-Fi");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    WifiPanel *wifi = wifi_panel_new_flat();
    gtk_box_append(GTK_BOX(page), wifi_panel_get_widget(wifi));
    return page;
}

static GtkWidget *build_bluetooth_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Bluetooth");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    BluetoothPanel *bt = bluetooth_panel_new_flat();
    gtk_box_append(GTK_BOX(page), bluetooth_panel_get_widget(bt));
    return page;
}

static GtkWidget *build_sound_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Sound");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    AudioPanel *audio = audio_panel_new();
    const char *sections[] = {"Output", "Input"};
    for (int i = 0; i < 2; i++) {
        AudioControls c;
        audio_panel_controls(audio, i, &c);
        gtk_box_append(GTK_BOX(page), section_header(sections[i]));
        GtkWidget *g = make_group();
        gtk_widget_set_size_request(c.device, 260, -1);
        group_add(g, srow("Device", NULL, c.device, 16));
        GtkWidget *vol = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        gtk_widget_set_size_request(c.slider, 220, -1);
        gtk_box_append(GTK_BOX(vol), c.mute);
        gtk_box_append(GTK_BOX(vol), c.slider);
        gtk_box_append(GTK_BOX(vol), c.percent);
        group_add(g, srow("Volume", NULL, vol, 16));
        gtk_box_append(GTK_BOX(page), g);
    }
    return page;
}

typedef struct { char *name; GtkWidget *px, *py; } DispCtx;

static void disp_ctx_free(gpointer p) {
    DispCtx *c = p;
    g_free(c->name);
    g_free(c);
}

// wlr-randr dies with the session so mirror it into kanshi
// shortcut: one profile per output so multi monitor layouts are not saved
static void save_output(const char *name, const char *key, const char *val) {
    char *path = g_build_filename(g_get_user_config_dir(), "kanshi", "config", NULL);
    char *contents = NULL;
    if (!g_file_get_contents(path, &contents, NULL, NULL)) contents = g_strdup("");
    bool flag = strcmp(key, "enable") == 0;
    char *item = flag ? g_strdup(val) : g_strdup_printf("%s %s", key, val);
    char *head = g_strdup_printf("profile obwl-%s {", name);
    char **lines = g_strsplit(g_strchomp(contents), "\n", -1);
    GString *out = g_string_new("");
    bool found = false;

    for (int i = 0; lines[i]; i++) {
        g_string_append_printf(out, "%s\n", lines[i]);
        if (strcmp(lines[i], head) != 0 || !lines[i + 1]) continue;
        found = true;
        char **tok = g_strsplit(g_strstrip(lines[++i]), " ", -1);
        GString *ln = g_string_new("    output");
        bool set = false;
        for (int t = 1; tok[t]; t++) {
            bool is_flag = !strcmp(tok[t], "enable") || !strcmp(tok[t], "disable");
            if ((flag && is_flag) || (!flag && !strcmp(tok[t], key) && tok[t + 1])) {
                g_string_append_printf(ln, " %s", item);
                t += !flag;
                set = true;
            } else {
                g_string_append_printf(ln, " %s", tok[t]);
            }
        }
        if (!set) g_string_append_printf(ln, " %s", item);
        g_string_append_printf(out, "%s\n", ln->str);
        g_string_free(ln, true);
        g_strfreev(tok);
    }
    if (!found)
        g_string_append_printf(out, "%s%s\n    output \"%s\" %s\n}\n",
            out->len > 1 ? "\n" : "", head, name, item);

    char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0755);
    g_file_set_contents(path, out->str, -1, NULL);
    g_free(dir);
    g_strfreev(lines);
    g_string_free(out, true);
    g_free(head);
    g_free(item);
    g_free(contents);
    g_free(path);
}

static void on_disp_scale(GtkSpinButton *s, gpointer data) {
    DispCtx *c = data;
    double sc = gtk_spin_button_get_value(s);
    disp_apply(c->name, 0, 0, sc, -1, false, 0, 0);
    char val[16];
    g_ascii_formatd(val, sizeof(val), "%.2f", sc);
    save_output(c->name, "scale", val);
}

static void on_disp_mode(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p;
    DispCtx *c = data;
    GtkStringObject *o = gtk_drop_down_get_selected_item(dd);
    if (!o) return;
    const char *m = gtk_string_object_get_string(o);
    int w = 0, h = 0;
    if (sscanf(m, "%dx%d", &w, &h) == 2)
        disp_apply(c->name, w, h, 0, -1, false, 0, 0);
    save_output(c->name, "mode", m);
}

static void on_disp_enabled(GtkSwitch *sw, GParamSpec *p, gpointer data) {
    (void)p;
    DispCtx *c = data;
    bool on = gtk_switch_get_active(sw);
    disp_apply(c->name, 0, 0, 0, on ? 1 : 0, false, 0, 0);
    save_output(c->name, "enable", on ? "enable" : "disable");
}

static void on_disp_pos(GtkSpinButton *s, gpointer data) {
    (void)s;
    DispCtx *c = data;
    int x = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(c->px));
    int y = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(c->py));
    disp_apply(c->name, 0, 0, 0, -1, true, x, y);
    char val[32];
    snprintf(val, sizeof(val), "%d,%d", x, y);
    save_output(c->name, "position", val);
}

static void displays_add_output(GtkWidget *page, DispOutput *o, bool multi) {
    gtk_box_append(GTK_BOX(page), section_header(o->name));
    GtkWidget *g = make_group();

    if (o->modes && g_list_model_get_n_items(G_LIST_MODEL(o->modes)) > 0) {
        GtkWidget *dd = new_dd(G_LIST_MODEL(o->modes));
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), o->cur_mode);
        DispCtx *c = g_new0(DispCtx, 1); c->name = g_strdup(o->name);
        g_object_set_data_full(G_OBJECT(dd), "d", c, disp_ctx_free);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(on_disp_mode), c);
        group_add(g, srow("Resolution", o->desc ? o->desc : "Screen resolution", dd, 16));
    }

    GtkWidget *sc = new_spin(0.5, 3.0, 0.25);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(sc), 2);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(sc), o->scale);
    DispCtx *cs = g_new0(DispCtx, 1); cs->name = g_strdup(o->name);
    g_object_set_data_full(G_OBJECT(sc), "d", cs, disp_ctx_free);
    g_signal_connect(sc, "value-changed", G_CALLBACK(on_disp_scale), cs);
    group_add(g, srow("Scale", "Fractional scaling factor", sc, 16));

    if (multi) {
        GtkWidget *pb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
        GtkWidget *px = new_spin(-15360, 15360, 10);
        GtkWidget *py = new_spin(-8640, 8640, 10);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(px), o->x);
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(py), o->y);
        DispCtx *cp = g_new0(DispCtx, 1);
        cp->name = g_strdup(o->name); cp->px = px; cp->py = py;
        g_object_set_data_full(G_OBJECT(pb), "d", cp, disp_ctx_free);
        g_signal_connect(px, "value-changed", G_CALLBACK(on_disp_pos), cp);
        g_signal_connect(py, "value-changed", G_CALLBACK(on_disp_pos), cp);
        gtk_box_append(GTK_BOX(pb), px);
        gtk_box_append(GTK_BOX(pb), gtk_label_new("x"));
        gtk_box_append(GTK_BOX(pb), py);
        group_add(g, srow("Position", "Layout offset in pixels", pb, 16));
    }

    GtkWidget *en = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(en), o->enabled);
    DispCtx *ce = g_new0(DispCtx, 1); ce->name = g_strdup(o->name);
    g_object_set_data_full(G_OBJECT(en), "d", ce, disp_ctx_free);
    g_signal_connect(en, "notify::active", G_CALLBACK(on_disp_enabled), ce);
    group_add(g, srow("Enabled", "Turn this display on or off", en, 16));

    gtk_box_append(GTK_BOX(page), g);
}

// night light tints the whole output so it belongs here even when wlr-randr is missing
static void on_nightlight_switch(GtkSwitch *sw, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    ipc_call("org.obwl.Control", "/org/obwl/Control", "org.obwl.Control",
        "SetNightLight", g_variant_new("(b)", gtk_switch_get_active(sw)));
}

static void on_nightlight_strength(GtkRange *r, gpointer data) {
    (void)data;
    write_toml_int(config_path("control.toml"), "nightlight", "strength",
        (int)gtk_range_get_value(r));
    ipc_call("org.obwl.Control", "/org/obwl/Control", "org.obwl.Control", "Reload", NULL);
}

static GtkWidget *build_displays_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Displays");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Night Light"));
    GtkWidget *nl_group = make_group();
    GVariant *nl_state = ipc_call_sync("org.obwl.Control", "/org/obwl/Control",
        "org.obwl.Control", "GetNightLight", NULL, NULL);
    gboolean nl_on = false;
    if (nl_state) {
        g_variant_get(nl_state, "(b)", &nl_on);
        g_variant_unref(nl_state);
    }
    GtkWidget *nl_sw = gtk_switch_new();
    gtk_switch_set_active(GTK_SWITCH(nl_sw), nl_on);
    g_signal_connect(nl_sw, "notify::active", G_CALLBACK(on_nightlight_switch), NULL);
    group_add(nl_group, srow("Enabled", "Warm tint across the screen", nl_sw, 16));
    toml_table_t *ccfg = config_load(config_path("control.toml"));
    int strength = (int)config_int(config_table(ccfg, "nightlight"), "strength", 16);
    config_free(ccfg);
    GtkWidget *nl_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 5, 40, 1);
    gtk_range_set_value(GTK_RANGE(nl_scale), CLAMP(strength, 5, 40));
    gtk_scale_set_draw_value(GTK_SCALE(nl_scale), true);
    gtk_widget_set_size_request(nl_scale, 180, -1);
    gtk_widget_set_valign(nl_scale, GTK_ALIGN_CENTER);
    g_signal_connect(nl_scale, "value-changed", G_CALLBACK(on_nightlight_strength), NULL);
    group_add(nl_group, srow("Intensity", "Tint strength when enabled", nl_scale, 16));
    gtk_box_append(GTK_BOX(page), nl_group);

    GPtrArray *outs = disp_query();
    if (!outs || outs->len == 0) {
        disp_outputs_free(outs);
        GtkWidget *note = gtk_label_new("No displays found via wlr-output-management.");
        gtk_label_set_wrap(GTK_LABEL(note), true);
        gtk_label_set_xalign(GTK_LABEL(note), 0.0);
        gtk_widget_add_css_class(note, "dim-label");
        gtk_box_append(GTK_BOX(page), note);
        return page;
    }
    bool multi = outs->len > 1;
    for (guint i = 0; i < outs->len; i++)
        displays_add_output(page, g_ptr_array_index(outs, i), multi);
    disp_outputs_free(outs);

    return page;
}



static GtkWidget *build_about_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 20);
    gtk_widget_set_halign(page, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(page, GTK_ALIGN_START);
    gtk_widget_set_margin_top(page, 32);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);

    GtkWidget *icon = gtk_image_new_from_icon_name("preferences-desktop");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 72);
    gtk_widget_set_opacity(GTK_WIDGET(icon), 0.7);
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



static void on_control_section_toggle(GtkSwitch *sw, GParamSpec *p, gpointer data) {
    (void)p;
    const char *key = data;
    bool active = gtk_switch_get_active(sw);
    write_toml_str(config_path("control.toml"), "sections", key,
        active ? "true" : "false");
    ipc_call("org.obwl.Control", "/org/obwl/Control", "org.obwl.Control", "Reload", NULL);
}

static GtkWidget *build_control_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Control Center");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    gtk_box_append(GTK_BOX(page), section_header("Visible Sections"));
    GtkWidget *group = make_group();

    toml_table_t *cfg  = config_load(config_path("control.toml"));
    toml_table_t *secs = config_table(cfg, "sections");

    struct { const char *key; const char *label; const char *sub; } rows[] = {
        {"wifi",       "Wi-Fi",       "Wireless network controls"},
        {"bluetooth",  "Bluetooth",   "Bluetooth device controls"},
        {"audio",      "Audio",       "Volume and output device"},
        {"brightness", "Brightness",  "Display brightness slider"},
        {"nightlight", "Night Light", "Warm color temperature toggle"},
        {"media",      "Media Player","Now-playing transport controls"},
    };

    for (int i = 0; i < (int)G_N_ELEMENTS(rows); i++) {
        GtkWidget *sw = gtk_switch_new();
        gtk_switch_set_active(GTK_SWITCH(sw), config_bool(secs, rows[i].key, true));
        char *key_copy = g_strdup(rows[i].key);
        g_signal_connect_data(sw, "notify::active",
            G_CALLBACK(on_control_section_toggle), key_copy, closure_free, 0);
        group_add(group, srow(rows[i].label, rows[i].sub, sw, 16));
    }

    config_free(cfg);
    gtk_box_append(GTK_BOX(page), group);
    return page;
}



typedef struct {
    const char *label;
    const char *icon;
    const char *stack_name;
} NavItem;

// the first page shows what this machine is plus the few things people change most
static GtkWidget *build_home_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    // scaled on load so a 4k wallpaper doesn't sit full size in memory
    toml_table_t *wcfg = config_load(config_path("wallpaper.toml"));
    const char *img = config_str(wcfg, "image", "");
    GtkWidget *hero = gtk_picture_new();
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GdkPixbuf *pb = *img ? gdk_pixbuf_new_from_file_at_scale(img, 1120, -1, true, NULL) : NULL;
    if (pb) {
        GdkTexture *tex = gdk_texture_new_for_pixbuf(pb);
        gtk_picture_set_paintable(GTK_PICTURE(hero), GDK_PAINTABLE(tex));
        g_object_unref(tex);
        g_object_unref(pb);
    }
    G_GNUC_END_IGNORE_DEPRECATIONS
    config_free(wcfg);
    gtk_picture_set_content_fit(GTK_PICTURE(hero), GTK_CONTENT_FIT_COVER);
    gtk_picture_set_can_shrink(GTK_PICTURE(hero), true);
    gtk_widget_set_size_request(hero, -1, 200);
    gtk_widget_add_css_class(hero, "home-hero");
    gtk_widget_set_overflow(hero, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(page), hero);

    char *os = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME);
    GtkWidget *title = gtk_label_new(os ? os : "Linux");
    g_free(os);
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_top(title, 16);
    gtk_box_append(GTK_BOX(page), title);
    char *who = g_strdup_printf("%s on %s", g_get_real_name(), g_get_host_name());
    GtkWidget *sub = gtk_label_new(who);
    g_free(who);
    gtk_widget_add_css_class(sub, "dim-label");
    gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(page), sub);

    gtk_box_append(GTK_BOX(page), section_header("Quick settings"));
    GtkWidget *group = make_group();

    group_add(group, srow("Dark style", NULL, dark_switch(), 16));

    GtkWidget *wp = gtk_button_new_with_label("Change...");
    g_signal_connect(wp, "clicked", G_CALLBACK(on_wallpaper_btn), NULL);
    group_add(group, srow("Wallpaper", NULL, wp, 16));

    GtkWidget *layout_dd = layout_dropdown(NULL);
    group_add(group, srow("Panel layout", NULL, layout_dd, 16));

    gtk_box_append(GTK_BOX(page), group);
    return page;
}

static const struct { const char *label; const char *mimes[5]; } DEFAULT_APPS[] = {
    {"Web Browser", {"x-scheme-handler/http", "x-scheme-handler/https", "text/html"}},
    {"Email", {"x-scheme-handler/mailto"}},
    {"File Manager", {"inode/directory"}},
    {"Text Editor", {"text/plain"}},
    {"Images", {"image/png", "image/jpeg", "image/webp", "image/gif"}},
    {"Video", {"video/mp4", "video/x-matroska", "video/webm"}},
    {"Music", {"audio/mpeg", "audio/flac", "audio/ogg"}},
    {"PDF", {"application/pdf"}},
};

static void on_default_app(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    GList *apps = g_object_get_data(G_OBJECT(dd), "apps");
    GAppInfo *app = g_list_nth_data(apps, gtk_drop_down_get_selected(dd));
    if (!app) return;
    for (const char * const *m = DEFAULT_APPS[GPOINTER_TO_INT(data)].mimes; *m; m++)
        g_app_info_set_as_default_for_type(app, *m, NULL);
}

static void free_app_list(gpointer list) {
    g_list_free_full(list, g_object_unref);
}

static GtkWidget *build_apps_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_start(page, 24);
    gtk_widget_set_margin_end(page, 24);
    gtk_widget_set_margin_top(page, 20);
    gtk_widget_set_margin_bottom(page, 20);

    GtkWidget *title = gtk_label_new("Default Apps");
    gtk_widget_add_css_class(title, "title-2");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_set_margin_bottom(title, 16);
    gtk_box_append(GTK_BOX(page), title);

    GtkWidget *g = make_group();
    for (guint i = 0; i < G_N_ELEMENTS(DEFAULT_APPS); i++) {
        const char *mime = DEFAULT_APPS[i].mimes[0];
        GList *apps = g_app_info_get_all_for_type(mime);
        if (!apps) continue;
        GAppInfo *cur = g_app_info_get_default_for_type(mime, false);
        GtkStringList *names = gtk_string_list_new(NULL);
        guint sel = GTK_INVALID_LIST_POSITION, n = 0;
        for (GList *l = apps; l; l = l->next, n++) {
            gtk_string_list_append(names, g_app_info_get_display_name(l->data));
            if (cur && g_app_info_equal(cur, l->data)) sel = n;
        }
        if (cur) g_object_unref(cur);
        GtkWidget *dd = new_dd(G_LIST_MODEL(names));
        gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), sel);
        g_object_set_data_full(G_OBJECT(dd), "apps", apps, free_app_list);
        g_signal_connect(dd, "notify::selected", G_CALLBACK(on_default_app), GINT_TO_POINTER(i));
        group_add(g, srow(DEFAULT_APPS[i].label, NULL, dd, 16));
    }
    gtk_box_append(GTK_BOX(page), g);
    return page;
}

static const NavItem NAV[] = {
    {"Home",       "go-home-symbolic",          "home"},
    {"Wi-Fi",      "network-wireless-symbolic", "network"},
    {"Bluetooth",  "bluetooth-active-symbolic", "bluetooth"},
    {"Sound",      "audio-volume-high-symbolic", "sound"},
    {"Appearance", "preferences-desktop-appearance-symbolic", "appearance"},
    {"Fonts",      "font-x-generic-symbolic", "fonts"},
    {"Panel",      "view-dual-symbolic", "panel"},
    {"Desktop",    "user-desktop-symbolic", "desktop"},
    {"Desktop Menu", "open-menu-symbolic", "menu"},
    {"Control Center", "view-grid-symbolic", "control"},
    {"Displays",   "video-display-symbolic", "displays"},
    {"Mouse & Touchpad", "input-mouse-symbolic", "input"},
    {"Keyboard",   "input-keyboard-symbolic", "keyboard"},
    {"Shortcuts",  "preferences-desktop-keyboard-shortcuts-symbolic", "shortcuts"},
    {"Default Apps", "application-x-executable-symbolic", "apps"},
    {"Power",      "power-profile-balanced-symbolic", "power"},
    {"About",      "help-about-symbolic", "about"},
};

// pages are built on first visit so the stack starts with empty placeholders
static GtkWidget *(*page_builder(const char *name))(void) {
    static const struct { const char *name; GtkWidget *(*build)(void); } pages[] = {
        {"home", build_home_page}, {"appearance", build_appearance_page},
        {"network", build_network_page}, {"bluetooth", build_bluetooth_page},
        {"sound", build_sound_page},
        {"displays", build_displays_page}, {"fonts", build_fonts_page},
        {"panel", build_panel_page}, {"desktop", build_desktop_page},
        {"menu", build_menu_page}, {"input", build_input_page},
        {"keyboard", build_keyboard_page}, {"shortcuts", build_shortcuts_page},
        {"apps", build_apps_page},
        {"power", build_power_page}, {"control", build_control_page},
        {"about", build_about_page},
    };
    for (guint i = 0; i < G_N_ELEMENTS(pages); i++)
        if (strcmp(pages[i].name, name) == 0) return pages[i].build;
    return NULL;
}

// rows that start the connectivity look devices and about groups
static void nav_header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data) {
    int i = gtk_list_box_row_get_index(row);
    bool starts = i == 1 || i == 3 || i == 9 || i == 14;
    if (starts && !gtk_list_box_row_get_header(row)) {
        GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep, "nav-sep");
        gtk_list_box_row_set_header(row, sep);
    }
}

static void on_nav_selected(GtkListBox *lb, GtkListBoxRow *row, gpointer stack) {
    (void)lb;
    if (!row) return;
    int idx = gtk_list_box_row_get_index(row);
    if (idx < 0 || idx >= (int)G_N_ELEMENTS(NAV)) return;
    const char *name = NAV[idx].stack_name;
    GtkWidget *page = gtk_stack_get_child_by_name(GTK_STACK(stack), name);
    GtkWidget *(*build)(void) = page_builder(name);
    if (page && build && !gtk_widget_get_first_child(page))
        gtk_box_append(GTK_BOX(page), build());
    gtk_stack_set_visible_child_name(GTK_STACK(stack), name);
}

// labwc draws the decorations so no CSD css

static gboolean on_settings_key_pressed(GtkEventControllerKey *ctrl,
                                        guint keyval,
                                        guint keycode,
                                        GdkModifierType state,
                                        gpointer data)
{
    (void)ctrl;
    (void)keycode;
    GtkWindow *win = GTK_WINDOW(data);
    if (keyval == GDK_KEY_Escape ||
        ((state & GDK_CONTROL_MASK) && (keyval == GDK_KEY_w || keyval == GDK_KEY_W))) {
        gtk_window_close(win);
        return TRUE;
    }
    return FALSE;
}

static void app_activate(GtkApplication *app, gpointer data) {
    obwl_follow_color_scheme();
    (void)data;

    // relaunching should focus the existing window not build another
    GtkWindow *existing = gtk_application_get_active_window(app);
    if (existing) {
        gtk_window_present(existing);
        return;
    }

    // no regen on open. generate_labwc_theme always runs labwc -r so that
    // would reconfigure the compositor on every launch

    GtkWindow *win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_default_size(win, 820, 580);
    gtk_window_set_title(win, "Settings");

    GtkWidget *hb = gtk_header_bar_new();
    GtkWidget *hb_title = gtk_label_new("Settings");
    gtk_widget_add_css_class(hb_title, "heading");
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(hb), hb_title);
    gtk_window_set_titlebar(win, hb);

    GtkEventController *key_ctrl = gtk_event_controller_key_new();
    g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_settings_key_pressed), win);
    gtk_widget_add_controller(GTK_WIDGET(win), key_ctrl);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, SETTINGS_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(win)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    // plain box not a paned. shrink_start_child=false makes the paned
    // refuse to shrink the sidebar so the rows overflow instead of scroll
    GtkWidget *hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(hbox, "settings-hbox");

    GtkWidget *sidebar = gtk_list_box_new();
    gtk_widget_add_css_class(sidebar, "navigation-sidebar");
    gtk_list_box_set_header_func(GTK_LIST_BOX(sidebar), nav_header, NULL, NULL);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(sidebar), GTK_SELECTION_BROWSE);

    for (int i = 0; i < (int)G_N_ELEMENTS(NAV); i++) {
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_margin_start(row, 8);
        gtk_widget_set_margin_end(row, 8);
        gtk_widget_set_margin_top(row, 7);
        gtk_widget_set_margin_bottom(row, 7);

        GtkWidget *ic = gtk_image_new_from_icon_name(NAV[i].icon);
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
        gtk_box_append(GTK_BOX(row), ic);

        GtkWidget *lbl = gtk_label_new(NAV[i].label);
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(row), lbl);

        gtk_list_box_append(GTK_LIST_BOX(sidebar), row);
    }

    GtkWidget *stack = gtk_stack_new();
    // short pages would otherwise inherit the tallest page height
    gtk_stack_set_vhomogeneous(GTK_STACK(stack), false);
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 150);

    for (guint i = 0; i < G_N_ELEMENTS(NAV); i++)
        gtk_stack_add_named(GTK_STACK(stack), gtk_box_new(GTK_ORIENTATION_VERTICAL, 0),
            NAV[i].stack_name);

    g_signal_connect(sidebar, "row-selected", G_CALLBACK(on_nav_selected), stack);
    gtk_list_box_select_row(GTK_LIST_BOX(sidebar),
        gtk_list_box_get_row_at_index(GTK_LIST_BOX(sidebar), 0));

    GtkWidget *side_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(side_scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(side_scroll), sidebar);
    gtk_widget_set_size_request(side_scroll, 210, -1);
    gtk_widget_set_vexpand(side_scroll, true);

    GtkWidget *content_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(content_scroll),
        GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_widget_set_hexpand(stack, true);
    gtk_widget_set_vexpand(stack, true);
    gtk_widget_set_size_request(stack, 560, -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(content_scroll), stack);
    gtk_widget_set_vexpand(content_scroll, true);
    gtk_widget_set_hexpand(content_scroll, true);

    gtk_box_append(GTK_BOX(hbox), side_scroll);
    gtk_box_append(GTK_BOX(hbox), content_scroll);

    gtk_window_set_child(win, hbox);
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
