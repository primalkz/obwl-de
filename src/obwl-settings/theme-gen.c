#include "theme-gen.h"
#include "../common/log.h"
#include "../common/config.h"

#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static void hex(const GdkRGBA *c, char out[8]) {
    snprintf(out, 8, "#%02x%02x%02x",
        (int)(CLAMP(c->red,   0.0, 1.0) * 255 + 0.5),
        (int)(CLAMP(c->green, 0.0, 1.0) * 255 + 0.5),
        (int)(CLAMP(c->blue,  0.0, 1.0) * 255 + 0.5));
}
static void hexaa(const GdkRGBA *c, char out[10]) {
    snprintf(out, 10, "#%02x%02x%02x%02x",
        (int)(CLAMP(c->red,   0.0, 1.0) * 255 + 0.5),
        (int)(CLAMP(c->green, 0.0, 1.0) * 255 + 0.5),
        (int)(CLAMP(c->blue,  0.0, 1.0) * 255 + 0.5),
        (int)(CLAMP(c->alpha, 0.0, 1.0) * 255 + 0.5));
}
static double lum(const GdkRGBA *c) {
    return 0.2126*c->red + 0.7152*c->green + 0.0722*c->blue;
}
static GdkRGBA mix(GdkRGBA a, GdkRGBA b, double t) {
    return (GdkRGBA){a.red+(b.red-a.red)*t, a.green+(b.green-a.green)*t,
                     a.blue+(b.blue-a.blue)*t, 1.0};
}
static GdkRGBA clamp_rgb(GdkRGBA c) {
    return (GdkRGBA){CLAMP(c.red,0,1), CLAMP(c.green,0,1),
                     CLAMP(c.blue,0,1), 1};
}

/* labwc-theme(5): window.button.hover.bg.color is ignored when a hover SVG
 * exists so the bg has to live in the SVG. a rounded rect filled with
 * BTNCOLOR keeps it theme adaptive.
 *
 * 20x20 render from a 24 viewBox so scale is 0.833. stroke 1.9 lands at
 * 1.58px and 2.4 on hover lands at 2.0px which holds up at any DPI */

static void write_svg(const char *dir, const char *name, const char *svg) {
    char path[600];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    if (f) { fputs(svg, f); fclose(f); }
}

static void write_button_svgs(const char *theme_dir, const char *color) {
    char buf[1536];

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'>"
        "<g stroke='%s' stroke-width='1.9' stroke-linecap='round' fill='none' opacity='0.65'>"
        "<line x1='8' y1='8' x2='16' y2='16'/>"
        "<line x1='16' y1='8' x2='8' y2='16'/>"
        "</g></svg>", color);
    write_svg(theme_dir, "close.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'>"
        "<rect x='1' y='1' width='22' height='22' rx='5'"
        " fill='%s' fill-opacity='0.14'/>"
        "<g stroke='%s' stroke-width='2.4' stroke-linecap='round' fill='none'>"
        "<line x1='8' y1='8' x2='16' y2='16'/>"
        "<line x1='16' y1='8' x2='8' y2='16'/>"
        "</g></svg>", color, color);
    write_svg(theme_dir, "close_hover-active.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'>"
        "<g stroke='%s' stroke-width='1.9' stroke-linecap='round'"
        " stroke-linejoin='round' fill='none' opacity='0.65'>"
        "<path d='M11.5 9 L9 9 L9 11.5'/>"
        "<path d='M12.5 15 L15 15 L15 12.5'/>"
        "</g></svg>", color);
    write_svg(theme_dir, "max.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'>"
        "<rect x='1' y='1' width='22' height='22' rx='5'"
        " fill='%s' fill-opacity='0.14'/>"
        "<g stroke='%s' stroke-width='2.4' stroke-linecap='round'"
        " stroke-linejoin='round' fill='none'>"
        "<path d='M11.5 9 L9 9 L9 11.5'/>"
        "<path d='M12.5 15 L15 15 L15 12.5'/>"
        "</g></svg>", color, color);
    write_svg(theme_dir, "max_hover-active.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'>"
        "<line x1='8' y1='12' x2='16' y2='12'"
        " stroke='%s' stroke-width='2' stroke-linecap='round' opacity='0.65'/>"
        "</svg>", color);
    write_svg(theme_dir, "iconify.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' width='24' height='24'>"
        "<rect x='1' y='1' width='22' height='22' rx='5'"
        " fill='%s' fill-opacity='0.14'/>"
        "<line x1='8' y1='12' x2='16' y2='12'"
        " stroke='%s' stroke-width='2.4' stroke-linecap='round'/>"
        "</svg>", color, color);
    write_svg(theme_dir, "iconify_hover-active.svg", buf);
}

void generate_labwc_theme(void) {
    GtkWidget *dummy = gtk_window_new();
    gtk_widget_realize(dummy);

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkStyleContext *ctx = gtk_widget_get_style_context(dummy);
    GdkRGBA bg   = {0.12,0.12,0.12,1}, fg  = {0.90,0.90,0.90,1};
    GdkRGBA sel  = {0.24,0.52,0.83,1}, bord = {0.25,0.25,0.25,1};
    GdkRGBA tmp;
    if (gtk_style_context_lookup_color(ctx, "theme_bg_color",          &tmp)) bg   = tmp;
    if (gtk_style_context_lookup_color(ctx, "theme_fg_color",          &tmp)) fg   = tmp;
    if (gtk_style_context_lookup_color(ctx, "theme_selected_bg_color", &tmp)) sel  = tmp;
    G_GNUC_END_IGNORE_DEPRECATIONS
    gtk_window_destroy(GTK_WINDOW(dummy));

    bool is_dark = lum(&fg) > lum(&bg);
    GdkRGBA white = {1,1,1,1}, black = {0,0,0,1};

    // derive the border from bg. @borders is white on plenty of dark themes
    // since it doubles as the input focus ring
    bord = is_dark ? clamp_rgb(mix(bg, white, 0.22))
                   : clamp_rgb(mix(bg, black, 0.18));
    GdkRGBA tb_active = is_dark ? clamp_rgb(mix(bg,white,0.08)) : clamp_rgb(mix(bg,black,0.06));
    GdkRGBA tb_dim    = is_dark ? clamp_rgb(mix(bg,black,0.10)) : clamp_rgb(mix(bg,black,0.02));
    GdkRGBA menu_bg   = is_dark ? clamp_rgb(mix(bg,white,0.04)) : clamp_rgb(mix(bg,black,0.02));
    GdkRGBA shadow    = {0,0,0, is_dark ? 0.50 : 0.18};
    GdkRGBA sel_fg    = lum(&sel) > 0.4 ? black : white;
    GdkRGBA btn_hover = {fg.red, fg.green, fg.blue, 0.10};

    char s_tb[8], s_tb_dim[8], s_bord[8], s_sel[8], s_sel_fg[8];
    char s_menu_bg[8], s_fg[8], s_shadow[10], s_btn_hover[10];
    hex(&tb_active, s_tb);  hex(&tb_dim, s_tb_dim);  hex(&bord, s_bord);
    hex(&sel, s_sel);       hex(&sel_fg, s_sel_fg);  hex(&menu_bg, s_menu_bg);
    hex(&fg, s_fg);         hexaa(&shadow, s_shadow); hexaa(&btn_hover, s_btn_hover);

    toml_table_t *tcfg = config_load(config_path("theme.toml"));
    int radius = (int)config_int(config_table(tcfg, "geometry"), "radius", 8);
    // menus take a border but no radius so that's the only knob
    int menu_border = (int)config_int(config_table(tcfg, "menu"), "border_width", 0);
    config_free(tcfg);

    const char *home = getenv("HOME") ?: "/tmp";
    char theme_dir[512];
    snprintf(theme_dir, sizeof(theme_dir),
        "%s/.local/share/themes/obwl-gtk/openbox-3", home);
    g_mkdir_with_parents(theme_dir, 0755);

    write_button_svgs(theme_dir, s_fg);

    char path[600];
    snprintf(path, sizeof(path), "%s/themerc", theme_dir);
    FILE *f = fopen(path, "w");
    if (!f) { log_error("theme-gen: %s", path); return; }

    fputs("# auto-generated - matches GTK theme\n\n", f);
    fprintf(f, "border.width: 1\n"
               "window.titlebar.padding.width:  10\n"
               "window.titlebar.padding.height: 5\n"
               "window.active.border.color:   %s\n"
               "window.inactive.border.color: %s\n\n", s_bord, s_bord);
    fprintf(f, "window.active.title.bg:         Solid\n"
               "window.active.title.bg.color:   %s\n"
               "window.inactive.title.bg:       Solid\n"
               "window.inactive.title.bg.color: %s\n\n", s_tb, s_tb_dim);
    fprintf(f, "window.active.label.text.color:   %s\n"
               "window.inactive.label.text.color: %s\n"
               "window.label.text.justify: center\n\n", s_fg, s_fg);
    // 0.833 from a 24 viewBox gives ~1.6px strokes at 20x20
    fprintf(f, "window.button.width:  20\n"
               "window.button.height: 20\n"
               "window.button.spacing: 6\n"
               "window.button.hover.bg.color: transparent\n"
               "window.button.hover.bg.corner-radius: 0\n"
               "window.active.button.unpressed.image.color:   %s\n"
               "window.inactive.button.unpressed.image.color: %s\n\n",
               s_btn_hover, s_fg);
    fprintf(f, "window.active.shadow.size:   48\n"
               "window.inactive.shadow.size: 18\n"
               "window.active.shadow.color:   %s\n"
               "window.inactive.shadow.color: #00000018\n\n", s_shadow);
    // separator padding indents the line so it reads as a soft divider
    // active selection is a neutral overlay not the accent color so the
    // menu doesn't inherit the theme hue
    char s_sel_neutral[10];
    snprintf(s_sel_neutral, sizeof(s_sel_neutral), "%s",
        is_dark ? "#404040" : "#e0e0e0");  // neutral selection, theme-independent
    char s_sel_neutral_fg[8];
    snprintf(s_sel_neutral_fg, sizeof(s_sel_neutral_fg), "%s", s_fg);

    fprintf(f, "menu.border.width: %d\n"
               "menu.border.color: %s\n"
               "menu.items.bg.color:           %s\n"
               "menu.items.text.color:         %s\n"
               "menu.items.active.bg.color:    %s\n"
               "menu.items.active.text.color:  %s\n"
               "menu.items.padding.x: 20\n"
               "menu.items.padding.y: 9\n"
               "menu.separator.color: %s\n"
               "menu.separator.width: 1\n"
               "menu.separator.padding.width:  20\n"
               "menu.separator.padding.height: 5\n"
               "menu.title.bg.color:   %s\n"
               "menu.title.text.color: %s\n"
               "menu.title.text.justify: left\n"
               "menu.width.min: 230\n"
               "menu.width.max: 400\n\n",
               menu_border, s_bord, s_menu_bg, s_fg,
               s_sel_neutral, s_sel_neutral_fg,
               s_bord, s_menu_bg, s_bord);
    fprintf(f, "osd.bg.color:     %s\n"
               "osd.border.color: %s\n"
               "osd.border.width: 1\n"
               "osd.label.text.color: %s\n", s_tb, s_bord, s_fg);
    GdkRGBA sel_tint = {sel.red, sel.green, sel.blue, 0.22};
    char s_sel_tint[10];
    hexaa(&sel_tint, s_sel_tint);
    fprintf(f, "\nsnapping.overlay.edge.border.enabled: yes\n"
               "snapping.overlay.region.border.enabled: yes\n"
               "snapping.overlay.edge.bg.color: %s\n"
               "snapping.overlay.region.bg.color: %s\n"
               "snapping.overlay.edge.border.color: %s\n"
               "snapping.overlay.region.border.color: %s\n"
               "snapping.overlay.edge.border.width: 2\n"
               "snapping.overlay.region.border.width: 2\n",
               s_sel_tint, s_sel_tint, s_sel, s_sel);
    fclose(f);

    char rc_path[512];
    snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    g_file_get_contents(rc_path, &rc, NULL, NULL);
    if (rc) {
        GString *out = g_string_new(rc);
        char *p = strstr(out->str, "<name>");
        if (p) {
            char *e = strstr(p, "</name>");
            if (e) {
                gsize s = p - out->str, l = (e + strlen("</name>")) - p;
                g_string_erase(out, s, l);
                g_string_insert(out, s, "<name>obwl-gtk</name>");
            }
        }
        char cr_new[64];
        snprintf(cr_new, sizeof(cr_new), "<cornerRadius>%d</cornerRadius>", radius);
        p = strstr(out->str, "<cornerRadius>");
        if (p) {
            char *e = strstr(p, "</cornerRadius>");
            if (e) {
                gsize s = p - out->str, l = (e + strlen("</cornerRadius>")) - p;
                g_string_erase(out, s, l);
                g_string_insert(out, s, cr_new);
            }
        }
        char *icon_theme_name = NULL;
        g_object_get(gtk_settings_get_default(),
            "gtk-icon-theme-name", &icon_theme_name, NULL);
        if (icon_theme_name) {
            gchar *icon_start = strstr(out->str, "<icon>");
            gchar *icon_end   = icon_start ? strstr(icon_start, "</icon>") : NULL;
            if (icon_start && icon_end) {
                gsize s = icon_start - out->str;
                gsize l = (icon_end + strlen("</icon>")) - icon_start;
                char icon_replacement[256];
                snprintf(icon_replacement, sizeof(icon_replacement),
                    "<icon>%s</icon>", icon_theme_name);
                g_string_erase(out, s, l);
                g_string_insert(out, s, icon_replacement);
            }
            g_free(icon_theme_name);
        }

        g_file_set_contents(rc_path, out->str, -1, NULL);
        g_string_free(out, true);
        g_free(rc);
    }

    g_spawn_command_line_async("labwc -r", NULL);
    log_info("generated labwc theme: obwl-gtk (radius=%d, %s)",
        radius, is_dark ? "dark" : "light");
}

// gtk4 apps follow color-scheme live through the settings portal
bool dark_style_active(void) {
    GSettingsSchema *schema = g_settings_schema_source_lookup(
        g_settings_schema_source_get_default(), "org.gnome.desktop.interface", true);
    if (!schema) return false;
    g_settings_schema_unref(schema);
    GSettings *gs = g_settings_new("org.gnome.desktop.interface");
    char *scheme = g_settings_get_string(gs, "color-scheme");
    bool dark = strcmp(scheme, "prefer-dark") == 0;
    g_free(scheme);
    g_object_unref(gs);
    return dark;
}

static bool theme_exists(const char *name) {
    char *user = g_build_filename(g_get_user_data_dir(), "themes", name, NULL);
    bool ok = g_file_test(user, G_FILE_TEST_IS_DIR);
    g_free(user);
    for (const char * const *d = g_get_system_data_dirs(); !ok && *d; d++) {
        char *sys = g_build_filename(*d, "themes", name, NULL);
        ok = g_file_test(sys, G_FILE_TEST_IS_DIR);
        g_free(sys);
    }
    return ok;
}

// gtk3 ignores color-scheme so flip to the themes -dark sibling when it ships one
static char *theme_for_style(GSettings *gs, bool dark) {
    char *cur = g_settings_get_string(gs, "gtk-theme");
    char *base = g_str_has_suffix(cur, "-dark") ? g_strndup(cur, strlen(cur) - 5) : g_strdup(cur);
    char *want = dark ? g_strconcat(base, "-dark", NULL) : g_strdup(base);
    g_free(base);
    if (strcmp(want, cur) == 0 || !theme_exists(want)) {
        g_free(want);
        g_free(cur);
        return NULL;
    }
    g_free(cur);
    return want;
}

// foot holds both palettes so signal the running ones and set the start theme for new ones
static void sync_foot(bool dark) {
    g_spawn_command_line_async(dark ? "pkill -USR1 -x foot" : "pkill -USR2 -x foot", NULL);
    char *path = g_build_filename(g_get_user_config_dir(), "foot", "foot.ini", NULL);
    char *ini = NULL;
    if (g_file_get_contents(path, &ini, NULL, NULL)) {
        GRegex *re = g_regex_new("^initial-color-theme=.*$", G_REGEX_MULTILINE, 0, NULL);
        char *out = g_regex_replace_literal(re, ini, -1, 0,
            dark ? "initial-color-theme=dark" : "initial-color-theme=light", 0, NULL);
        if (out && strcmp(out, ini) != 0) g_file_set_contents(path, out, -1, NULL);
        g_free(out);
        g_regex_unref(re);
        g_free(ini);
    }
    g_free(path);
}

// prefer-dark in settings.ini pins apps dark forever so drop it and let color-scheme decide
// the titlebar theme reads gtk colors so it waits for gtk to switch first
void set_dark_style(bool dark) {
    GSettingsSchema *schema = g_settings_schema_source_lookup(
        g_settings_schema_source_get_default(), "org.gnome.desktop.interface", true);
    char *theme = NULL;
    if (schema) {
        g_settings_schema_unref(schema);
        GSettings *gs = g_settings_new("org.gnome.desktop.interface");
        g_settings_set_string(gs, "color-scheme", dark ? "prefer-dark" : "default");
        theme = theme_for_style(gs, dark);
        if (theme) g_settings_set_string(gs, "gtk-theme", theme);
        g_settings_sync();
        g_object_unref(gs);
    }
    const char *dirs[] = {"gtk-4.0", "gtk-3.0"};
    for (int i = 0; i < 2; i++) {
        char *path = g_build_filename(g_get_user_config_dir(), dirs[i], "settings.ini", NULL);
        GKeyFile *kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, path, G_KEY_FILE_KEEP_COMMENTS, NULL)) {
            g_key_file_remove_key(kf, "Settings", "gtk-application-prefer-dark-theme", NULL);
            if (theme) g_key_file_set_string(kf, "Settings", "gtk-theme-name", theme);
            g_key_file_save_to_file(kf, path, NULL);
        }
        g_key_file_free(kf);
        g_free(path);
    }
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", false, NULL);
    g_free(theme);
    sync_foot(dark);
    g_timeout_add_once(400, (GSourceOnceFunc)generate_labwc_theme, NULL);
}
