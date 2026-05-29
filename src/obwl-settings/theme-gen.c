#include "theme-gen.h"
#include "../common/log.h"
#include "../common/config.h"

#include <gtk/gtk.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

// ── color math helpers ───────────────────────────────────────────────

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
    return 0.2126 * c->red + 0.7152 * c->green + 0.0722 * c->blue;
}

static GdkRGBA mix(GdkRGBA a, GdkRGBA b, double t) {
    return (GdkRGBA){ a.red+(b.red-a.red)*t, a.green+(b.green-a.green)*t,
                      a.blue+(b.blue-a.blue)*t, 1.0 };
}

static GdkRGBA clamp_rgb(GdkRGBA c) {
    return (GdkRGBA){CLAMP(c.red,0,1), CLAMP(c.green,0,1), CLAMP(c.blue,0,1), 1};
}

/* ── SVG button generation ──────────────────────────────────────────── *
 * Clean minimal symbols — no colored circles.                           *
 * Color is injected from the theme's titlebar foreground.               *
 * Hover background is handled by themerc, not by the SVG itself.       */

static void write_svg(const char *dir, const char *name,
    const char *svg_content)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    if (f) { fputs(svg_content, f); fclose(f); }
}

static void write_button_svgs(const char *theme_dir, const char *btn_color) {
    char buf[2048];

    // ── close: thin X, no background ──
    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<g stroke='%s' stroke-width='1.6' stroke-linecap='round' opacity='0.55'>"
        "<line x1='8' y1='8' x2='16' y2='16'/>"
        "<line x1='16' y1='8' x2='8' y2='16'/>"
        "</g></svg>", btn_color);
    write_svg(theme_dir, "close.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<g stroke='%s' stroke-width='1.8' stroke-linecap='round'>"
        "<line x1='8' y1='8' x2='16' y2='16'/>"
        "<line x1='16' y1='8' x2='8' y2='16'/>"
        "</g></svg>", btn_color);
    write_svg(theme_dir, "close_hover-active.svg", buf);

    // ── maximize: square outline, clean ──
    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<rect x='7.5' y='7.5' width='9' height='9' rx='2'"
        " stroke='%s' stroke-width='1.6' fill='none' opacity='0.55'/>"
        "</svg>", btn_color);
    write_svg(theme_dir, "max.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<rect x='7.5' y='7.5' width='9' height='9' rx='2'"
        " stroke='%s' stroke-width='1.8' fill='none'/>"
        "</svg>", btn_color);
    write_svg(theme_dir, "max_hover-active.svg", buf);

    // ── iconify: short horizontal line ──
    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<line x1='7' y1='12' x2='17' y2='12'"
        " stroke='%s' stroke-width='1.8' stroke-linecap='round' opacity='0.55'/>"
        "</svg>", btn_color);
    write_svg(theme_dir, "iconify.svg", buf);

    snprintf(buf, sizeof(buf),
        "<svg xmlns='http://www.w3.org/2000/svg' width='24' height='24' viewBox='0 0 24 24'>"
        "<line x1='7' y1='12' x2='17' y2='12'"
        " stroke='%s' stroke-width='2.0' stroke-linecap='round'/>"
        "</svg>", btn_color);
    write_svg(theme_dir, "iconify_hover-active.svg", buf);
}

// ── main entry point ─────────────────────────────────────────────────

void generate_labwc_theme(void) {
    /* use GtkStyleContext (deprecated in 4.10 but still functional in 4.22)
     * to read the actual computed theme colors */
    GtkWidget *dummy = gtk_window_new();
    gtk_widget_realize(dummy);

    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    GtkStyleContext *ctx = gtk_widget_get_style_context(dummy);

    GdkRGBA bg   = {0.12, 0.12, 0.12, 1};
    GdkRGBA fg   = {0.90, 0.90, 0.90, 1};
    GdkRGBA sel  = {0.24, 0.52, 0.83, 1};
    GdkRGBA bord = {0.25, 0.25, 0.25, 1};

    GdkRGBA tmp;
    if (gtk_style_context_lookup_color(ctx, "theme_bg_color",          &tmp)) bg   = tmp;
    if (gtk_style_context_lookup_color(ctx, "theme_fg_color",          &tmp)) fg   = tmp;
    if (gtk_style_context_lookup_color(ctx, "theme_selected_bg_color", &tmp)) sel  = tmp;
    if (gtk_style_context_lookup_color(ctx, "borders",                 &tmp)) bord = tmp;
    G_GNUC_END_IGNORE_DEPRECATIONS

    gtk_window_destroy(GTK_WINDOW(dummy));

    bool is_dark = lum(&fg) > lum(&bg);

    // derive titlebar colors
    GdkRGBA white     = {1, 1, 1, 1};
    GdkRGBA black     = {0, 0, 0, 1};
    GdkRGBA tb_active = is_dark
        ? clamp_rgb(mix(bg, white, 0.08))
        : clamp_rgb(mix(bg, black, 0.06));
    GdkRGBA tb_dim    = is_dark
        ? clamp_rgb(mix(bg, black, 0.10))
        : clamp_rgb(mix(bg, black, 0.02));
    GdkRGBA menu_bg   = is_dark
        ? clamp_rgb(mix(bg, white, 0.04))
        : clamp_rgb(mix(bg, black, 0.02));
    GdkRGBA shadow    = {0, 0, 0, is_dark ? 0.50 : 0.18};

    // button icon color = titlebar fg
    GdkRGBA btn_color = fg;
    // button hover bg = subtle overlay
    GdkRGBA btn_hover = {fg.red, fg.green, fg.blue, 0.12};

    // for text on selected items
    GdkRGBA sel_fg = lum(&sel) > 0.4 ? black : white;

    char s_tb_active[8], s_tb_dim[8], s_bord[8], s_sel[8], s_sel_fg[8];
    char s_menu_bg[8], s_fg[8], s_btn[8];
    char s_shadow[10], s_btn_hover[10];

    hex(&tb_active, s_tb_active);
    hex(&tb_dim,    s_tb_dim);
    hex(&bord,      s_bord);
    hex(&sel,       s_sel);
    hex(&sel_fg,    s_sel_fg);
    hex(&menu_bg,   s_menu_bg);
    hex(&fg,        s_fg);
    hex(&btn_color, s_btn);
    hexaa(&shadow,   s_shadow);
    hexaa(&btn_hover, s_btn_hover);

    // read corner radius preference from obwl config
    toml_table_t *theme_cfg = config_load(config_path("theme.toml"));
    toml_table_t *geom = config_table(theme_cfg, "geometry");
    int corner_radius = (int)config_int(geom, "radius", 8);
    config_free(theme_cfg);

    // ── create theme directory ──
    const char *home = getenv("HOME") ?: "/tmp";
    char theme_dir[512];
    snprintf(theme_dir, sizeof(theme_dir),
        "%s/.local/share/themes/obwl-gtk/openbox-3", home);
    g_mkdir_with_parents(theme_dir, 0755);

    // ── write SVG buttons ──
    write_button_svgs(theme_dir, s_btn);

    // ── write themerc ──
    char path[600];
    snprintf(path, sizeof(path), "%s/themerc", theme_dir);
    FILE *f = fopen(path, "w");
    if (!f) { log_error("theme-gen: can't write %s", path); return; }

    fputs("# auto-generated by obwl-settings — matches current GTK theme\n\n", f);

    fprintf(f,
        "border.width: 1\n"
        // horizontal padding gives buttons more breathing room from the edge
        "window.titlebar.padding.width: 6\n"
        "window.titlebar.padding.height: 4\n"
        "window.active.border.color:   %s\n"
        "window.inactive.border.color: %s\n\n",
        s_bord, s_bord);

    fprintf(f,
        "window.active.title.bg:         Solid\n"
        "window.active.title.bg.color:   %s\n"
        "window.inactive.title.bg:       Solid\n"
        "window.inactive.title.bg.color: %s\n\n",
        s_tb_active, s_tb_dim);

    fprintf(f,
        "window.active.label.text.color:   %s\n"
        "window.inactive.label.text.color: %s\n"
        "window.label.text.justify: center\n\n",
        s_fg, s_bord);

    // button size: 20x20, spacing between buttons
    fprintf(f,
        "window.button.width:  20\n"
        "window.button.height: 20\n"
        "window.button.spacing: 6\n"
        // hover: subtle rounded rectangle, no colored circle
        "window.button.hover.bg.color: %s\n"
        "window.button.hover.bg.corner-radius: 5\n"
        "window.active.button.unpressed.image.color:   %s\n"
        "window.inactive.button.unpressed.image.color: %s\n\n",
        s_btn_hover, s_btn, s_bord);

    // shadow
    fprintf(f,
        "window.active.shadow.size:   36\n"
        "window.inactive.shadow.size: 16\n"
        "window.active.shadow.color:   %s\n"
        "window.inactive.shadow.color: #00000020\n\n",
        s_shadow);

    // menu
    fprintf(f,
        "menu.border.width: 1\n"
        "menu.border.color: %s\n"
        "menu.items.bg.color:           %s\n"
        "menu.items.text.color:         %s\n"
        "menu.items.active.bg.color:    %s\n"
        "menu.items.active.text.color:  %s\n"
        "menu.items.padding.x: 14\n"
        "menu.items.padding.y: 6\n"
        "menu.separator.color: %s\n"
        "menu.separator.width: 1\n"
        "menu.separator.padding.width:  10\n"
        "menu.separator.padding.height: 3\n"
        "menu.title.bg.color:   %s\n"
        "menu.title.text.color: %s\n"
        "menu.title.text.justify: left\n"
        "menu.width.min: 200\n"
        "menu.width.max: 400\n\n",
        s_bord, s_menu_bg, s_fg,
        s_sel, s_sel_fg,
        s_bord,
        is_dark ? s_tb_dim : s_tb_active, s_bord);

    // OSD
    fprintf(f,
        "osd.bg.color:     %s\n"
        "osd.border.color: %s\n"
        "osd.border.width: 1\n"
        "osd.label.text.color: %s\n",
        s_tb_active, s_bord, s_fg);

    fclose(f);

    // ── patch rc.xml: set theme name and corner radius ──
    char rc_path[512];
    snprintf(rc_path, sizeof(rc_path), "%s/.config/labwc/rc.xml", home);
    char *rc = NULL;
    g_file_get_contents(rc_path, &rc, NULL, NULL);
    if (rc) {
        GString *out = g_string_new(rc);

        // replace <name>...</name> in the theme section
        gchar *old_name_start = g_strstr_len(out->str, -1, "<name>");
        if (old_name_start) {
            gchar *old_name_end = g_strstr_len(old_name_start, -1, "</name>");
            if (old_name_end) {
                gsize start_pos = old_name_start - out->str;
                gsize len = (old_name_end + strlen("</name>")) - old_name_start;
                g_string_erase(out, start_pos, len);
                g_string_insert(out, start_pos, "<name>obwl-gtk</name>");
            }
        }

        // replace <cornerRadius>N</cornerRadius>
        char cr_new[64];
        snprintf(cr_new, sizeof(cr_new), "<cornerRadius>%d</cornerRadius>", corner_radius);
        gchar *cr_start = g_strstr_len(out->str, -1, "<cornerRadius>");
        if (cr_start) {
            gchar *cr_end = g_strstr_len(cr_start, -1, "</cornerRadius>");
            if (cr_end) {
                gsize start_pos = cr_start - out->str;
                gsize len = (cr_end + strlen("</cornerRadius>")) - cr_start;
                g_string_erase(out, start_pos, len);
                g_string_insert(out, start_pos, cr_new);
            }
        }

        g_file_set_contents(rc_path, out->str, -1, NULL);
        g_string_free(out, true);
        g_free(rc);
    }

    // live reload
    g_spawn_command_line_async("labwc -r", NULL);
    log_info("generated labwc theme: obwl-gtk (radius=%d)", corner_radius);
}
