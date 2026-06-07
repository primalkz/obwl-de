#include "panel-window.h"
#include "module.h"
#include "../common/config.h"
#include "../common/log.h"

#include <string.h>

struct PanelWindow {
    GtkApplication *app;
    GtkWindow      *win;

    GtkWidget *box_start;
    GtkWidget *box_center;
    GtkWidget *box_end;
    GtkWidget *box_main;

    ObwlEdge edge;
    int      size;
    char     preset[32];
    int      panel_idx;  // index into [[panels]] array, or -1 for legacy
};

// CSS is loaded from ~/.config/obwl/panel.css (installed from data/default-config)
// fallback inline CSS ensures the panel is usable even without the file
static const char PANEL_CSS_FALLBACK[] =
    "window.panel {"
    "  border-bottom: 1px solid alpha(#ffffff, 0.10);"
    "  font-family: Inter, system-ui, sans-serif;"
    "  font-size: 13px;"
    "  color: #ffffff;"
    "}"
    "window.panel.bottom { border-bottom: none; border-top: 1px solid alpha(#ffffff, 0.10); }"
    "window.panel.left   { border-bottom: none; border-right: 1px solid alpha(#ffffff, 0.10); }"
    "window.panel.right  { border-bottom: none; border-left: 1px solid alpha(#ffffff, 0.10); }"

    // inner padding for each section
    ".panel-box { padding: 0 6px; }"

    // every widget in the panel inherits white text
    ".panel-module * { color: #ffffff; }"
    ".panel-module label { color: #ffffff; font-size: 13px; }"

    // generic flat button style used by all panel modules
    ".panel-module button {"
    "  background: none;"
    "  border: none;"
    "  border-radius: 6px;"
    "  padding: 3px 7px;"
    "  color: #ffffff;"
    "  min-height: 0;"
    "  min-width: 0;"
    "}"
    ".panel-module button:hover { background-color: alpha(#ffffff, 0.12); }"
    ".panel-module button:active { background-color: alpha(#ffffff, 0.20); }"

    // menu button - the apple/start button
    ".panel-menu-button { border-radius: 6px; padding: 3px 8px; }"
    ".panel-menu-button:hover { background-color: alpha(#ffffff, 0.14); }"
    ".panel-launcher-button { border-radius: 6px; padding: 3px 8px; }"

    // clock - slightly bolder, dead center
    ".panel-clock {"
    "  font-size: 13px;"
    "  font-weight: 500;"
    "  color: #ffffff;"
    "  padding: 0 8px;"
    "}"

    // active app label
    ".panel-active-app {"
    "  font-size: 13px;"
    "  font-weight: 600;"
    "  color: #ffffff;"
    "  padding: 0 4px;"
    "}"

    // status icons: network, battery, volume
    ".panel-network, .panel-battery, .panel-volume {"
    "  padding: 0 4px;"
    "  border-radius: 6px;"
    "}"
    ".panel-network:hover, .panel-battery:hover, .panel-volume:hover {"
    "  background-color: alpha(#ffffff, 0.10);"
    "}"
    ".panel-network image, .panel-battery image, .panel-volume image {"
    "  -gtk-icon-size: 16px;"
    "  color: #ffffff;"
    "}"
    ".panel-network label, .panel-battery label, .panel-volume label {"
    "  font-size: 12px;"
    "  color: rgba(255,255,255,0.85);"
    "}"
    ".battery-warning image { color: #e6a817; }"
    ".battery-critical image { color: #c0392b; }"

    // workspace buttons
    ".panel-workspaces { padding: 0 2px; }"
    ".panel-workspace-button {"
    "  border-radius: 4px;"
    "  padding: 2px 7px;"
    "  font-size: 12px;"
    "  color: rgba(255,255,255,0.55);"
    "  min-height: 0;"
    "  min-width: 0;"
    "}"
    ".panel-workspace-button.active {"
    "  background-color: alpha(#ffffff, 0.18);"
    "  color: #ffffff;"
    "  font-weight: 600;"
    "}"
    ".panel-workspace-button:hover { background-color: alpha(#ffffff, 0.10); }"

    // window list
    ".panel-window-list { padding: 0 2px; }"
    ".panel-window-button {"
    "  border-radius: 6px;"
    "  padding: 2px 10px;"
    "  font-size: 12px;"
    "  color: rgba(255,255,255,0.7);"
    "  min-height: 0;"
    "}"
    ".panel-window-button.active {"
    "  background-color: alpha(#ffffff, 0.15);"
    "  color: #ffffff;"
    "  font-weight: 500;"
    "}"

    // quick-settings button
    ".panel-qs-btn { border-radius: 6px; padding: 3px 7px; }"
    ".panel-qs-btn:hover { background-color: alpha(#ffffff, 0.12); }"

    ".panel-tray { padding: 0 2px; }"
    ".panel-tray-item { border-radius: 5px; padding: 2px 4px; }"
    ".panel-tray-item:hover { background-color: alpha(#ffffff, 0.12); }"
    ".panel-tray-item image { color: #f2f2f7; }"
    ;

static void on_panel_rclick(GtkGestureClick *g, int n,
    double x, double y, gpointer d)
{
    (void)g; (void)n; (void)x; (void)y; (void)d;
    g_spawn_command_line_async("obwl-settings", NULL);
}

static void load_css(GtkWindow *win) {
    GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(win));

    // try the user's panel.css first
    const char *css_path = config_path("panel.css");
    GtkCssProvider *css = gtk_css_provider_new();

    GError *err = NULL;
    GFile *f = g_file_new_for_path(css_path);
    gtk_css_provider_load_from_file(css, f);
    g_object_unref(f);
    if (err) {
        // file not found or parse error - fall back to built-in
        log_debug("panel.css not loaded (%s), using fallback", err->message);
        g_error_free(err);
        g_object_unref(css);
        css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css, PANEL_CSS_FALLBACK);
    }

    // gtk loads theme providers at THEME priority (200), so our app-level variables like @theme_bg_color come from
    // the GTK theme at THEME priority (200), so they resolve correctly here
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

// build one section (start/center/end) from a toml array of module names
static void populate_section(GtkWidget *box, toml_array_t *module_names,
    toml_table_t *modules_cfg, GtkOrientation orient)
{
    if (!module_names) return;

    int n = toml_array_nelem(module_names);
    for (int i = 0; i < n; i++) {
        toml_datum_t d = toml_string_at(module_names, i);
        if (!d.ok) continue;

        const ObwlModule *mod = module_find(d.u.s);
        if (!mod) {
            log_warn("unknown panel module: %s", d.u.s);
            free(d.u.s);
            continue;
        }

        // pass the [modules.name] subtable as options (can be NULL)
        toml_table_t *opts = modules_cfg
            ? toml_table_in(modules_cfg, d.u.s)
            : NULL;

        GtkWidget *widget = mod->build(orient, opts);
        if (widget) {
            gtk_widget_add_css_class(widget, "panel-module");
            gtk_box_append(GTK_BOX(box), widget);
        }

        free(d.u.s);
    }
}

static void clear_box(GtkWidget *box) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box)) != NULL) {
        gtk_box_remove(GTK_BOX(box), child);
    }
}

static void build_layout(PanelWindow *p, toml_table_t *cfg) {
    clear_box(p->box_start);
    clear_box(p->box_center);
    clear_box(p->box_end);

    GtkOrientation orient = (p->edge == OBWL_EDGE_LEFT || p->edge == OBWL_EDGE_RIGHT)
        ? GTK_ORIENTATION_VERTICAL
        : GTK_ORIENTATION_HORIZONTAL;

    // pick the right layout table based on preset
    char layout_key[64];
    snprintf(layout_key, sizeof(layout_key), "layout.%s", p->preset);

    // tomlc99 doesn't support dotted keys directly, we get the nested table
    toml_table_t *layouts = config_table(cfg, "layout");
    toml_table_t *layout  = layouts ? toml_table_in(layouts, p->preset) : NULL;

    if (!layout) {
        log_warn("preset '%s' not found in panel.toml, falling back to mac", p->preset);
        layout = layouts ? toml_table_in(layouts, "mac") : NULL;
    }

    toml_table_t *modules_cfg = config_table(cfg, "modules");

    if (layout) {
        populate_section(p->box_start,  toml_array_in(layout, "start"),  modules_cfg, orient);
        populate_section(p->box_center, toml_array_in(layout, "center"), modules_cfg, orient);
        populate_section(p->box_end,    toml_array_in(layout, "end"),    modules_cfg, orient);
    }
}

PanelWindow *panel_window_new(GtkApplication *app, int panel_idx) {
    PanelWindow *p = g_new0(PanelWindow, 1);
    p->app = app;

    const char *cfg_file = config_path("panel.toml");
    toml_table_t *cfg = config_load(cfg_file);

    /* try [[panels]] array first (new multi-panel format).
     * fall back to legacy [panel] section if array not present. */
    toml_table_t *panel_cfg = NULL;
    toml_array_t *panels_arr = config_array(cfg, "panels");
    if (panels_arr && panel_idx >= 0 && panel_idx < toml_array_nelem(panels_arr)) {
        panel_cfg = toml_table_at(panels_arr, panel_idx);
    } else {
        panel_cfg = config_table(cfg, "panel");
    }

    p->panel_idx = panel_idx;
    p->edge = layer_edge_from_str(config_str(panel_cfg, "edge", "top"));
    p->size = (int)config_int(panel_cfg, "size", 32);
    snprintf(p->preset, sizeof(p->preset), "%s",
        config_str(panel_cfg, "preset", "mac"));

    // create window
    p->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(p->win, "obwl-panel");
    gtk_widget_add_css_class(GTK_WIDGET(p->win), "panel");

    // add edge class for CSS targeting
    const char *edge_class[] = {"top", "bottom", "left", "right"};
    gtk_widget_add_css_class(GTK_WIDGET(p->win), edge_class[p->edge]);

    load_css(p->win);

    // set up layer shell
    // -1 = auto exclusive zone: uses the actual rendered height, same approach as Waybar
    layer_window_init(p->win, GTK_LAYER_SHELL_LAYER_TOP,
        p->edge, p->size, -1, "obwl-panel");
    gtk_layer_set_keyboard_mode(p->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);

    // layout structure - three boxes inside a center box
    // center box defaults to horizontal and needs explicit orientation update for left/right panels
    GtkOrientation orient = (p->edge == OBWL_EDGE_LEFT || p->edge == OBWL_EDGE_RIGHT)
        ? GTK_ORIENTATION_VERTICAL
        : GTK_ORIENTATION_HORIZONTAL;

    p->box_main = gtk_center_box_new();
    gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_main), orient);
    p->box_start  = gtk_box_new(orient, 4);
    p->box_center = gtk_box_new(orient, 4);
    p->box_end    = gtk_box_new(orient, 4);

    gtk_widget_add_css_class(p->box_start,  "panel-box");
    gtk_widget_add_css_class(p->box_center, "panel-box");
    gtk_widget_add_css_class(p->box_end,    "panel-box");

    gtk_center_box_set_start_widget( GTK_CENTER_BOX(p->box_main), p->box_start);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(p->box_main), p->box_center);
    gtk_center_box_set_end_widget(   GTK_CENTER_BOX(p->box_main), p->box_end);

    gtk_window_set_child(p->win, p->box_main);

    // right-click on the panel → open settings app
    GtkGesture *rclick = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rclick), GDK_BUTTON_SECONDARY);
    g_signal_connect(rclick, "pressed", G_CALLBACK(on_panel_rclick), NULL);
    gtk_widget_add_controller(GTK_WIDGET(p->win), GTK_EVENT_CONTROLLER(rclick));

    build_layout(p, cfg);
    config_free(cfg);

    gtk_window_present(p->win);
    log_info("panel started on edge=%d size=%d preset=%s", p->edge, p->size, p->preset);

    return p;
}

void panel_window_reload(PanelWindow *p) {
    const char *cfg_file = config_path("panel.toml");
    toml_table_t *cfg = config_load(cfg_file);

    // find the correct panel config entry
    toml_table_t *panel_cfg = NULL;
    toml_array_t *panels_arr = config_array(cfg, "panels");
    if (panels_arr && p->panel_idx >= 0 && p->panel_idx < toml_array_nelem(panels_arr))
        panel_cfg = toml_table_at(panels_arr, p->panel_idx);
    else
        panel_cfg = config_table(cfg, "panel");

    ObwlEdge new_edge = layer_edge_from_str(config_str(panel_cfg, "edge", "top"));
    int new_size = (int)config_int(panel_cfg, "size", 32);
    const char *new_preset = config_str(panel_cfg, "preset", "mac");

    if (new_edge != p->edge || new_size != p->size) {
        p->edge = new_edge;
        p->size = new_size;
        layer_window_set_edge(p->win, p->edge, p->size);

        // update box orientations - when switching between top/bottom and
        // left/right the inner boxes need to flip from horizontal to vertical
        GtkOrientation new_orient =
            (p->edge == OBWL_EDGE_LEFT || p->edge == OBWL_EDGE_RIGHT)
                ? GTK_ORIENTATION_VERTICAL
                : GTK_ORIENTATION_HORIZONTAL;

        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_main),   new_orient);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_start),  new_orient);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_center), new_orient);
        gtk_orientable_set_orientation(GTK_ORIENTABLE(p->box_end),    new_orient);

        // swap the edge CSS class too
        const char *edge_classes[] = {"top", "bottom", "left", "right"};
        for (int i = 0; i < 4; i++)
            gtk_widget_remove_css_class(GTK_WIDGET(p->win), edge_classes[i]);
        gtk_widget_add_css_class(GTK_WIDGET(p->win), edge_classes[p->edge]);
    }

    snprintf(p->preset, sizeof(p->preset), "%s", new_preset);

    build_layout(p, cfg);
    config_free(cfg);

    log_info("panel reloaded");
}

void panel_window_free(PanelWindow *p) {
    gtk_window_destroy(p->win);
    g_free(p);
}

/* create all panels from the [[panels]] array in panel.toml.
 * falls back to a single panel from legacy [panel] if no array. */
GPtrArray *panels_create_all(GtkApplication *app) {
    GPtrArray *arr = g_ptr_array_new();

    const char *cfg_file = config_path("panel.toml");
    toml_table_t *cfg = config_load(cfg_file);
    toml_array_t *panels_arr = config_array(cfg, "panels");
    int n = panels_arr ? toml_array_nelem(panels_arr) : 0;
    config_free(cfg);

    if (n > 0) {
        for (int i = 0; i < n; i++) {
            PanelWindow *pw = panel_window_new(app, i);
            g_ptr_array_add(arr, pw);
        }
    } else {
        // legacy format: one panel from [panel] section
        PanelWindow *pw = panel_window_new(app, -1);
        g_ptr_array_add(arr, pw);
    }

    log_info("created %u panel(s)", arr->len);
    return arr;
}

void panels_reload_all(GPtrArray *panels) {
    for (guint i = 0; i < panels->len; i++)
        panel_window_reload(g_ptr_array_index(panels, i));
}
