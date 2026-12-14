#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include "../common/layer.h"
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>

#include "wifi.h"
#include "bluetooth.h"
#include "audio.h"
#include "mpris.h"
#include "../common/log.h"
#include "../common/ipc.h"
#include "../obwl-settings/theme-gen.h"
#include "../common/config.h"

/* obwl-control: control center overlay started once by the supervisor and
 * toggled over DBus. sections are wifi, bluetooth, audio and media */

static const char CONTROL_CSS[] =
    "window.obwl-control, window.obwl-control.background, window.obwl-control.csd { background: none; border: none; box-shadow: none; }"
    "window.obwl-control popover, window.obwl-control popover.background, window.obwl-control popover.menu {"
    "  background: none; background-image: none; border: none; box-shadow: none; outline: none;"
    "}"
    "window.obwl-control popover > contents, window.obwl-control popover.background > contents,"
    "window.obwl-control popover.menu > contents, window.obwl-control popover.menu.background > contents,"
    "window.obwl-control popover > arrow, window.obwl-control popover.background > arrow,"
    "window.obwl-control dropdown > popover.menu.background > contents {"
    "  box-shadow: none;"
    "  border: 1px solid alpha(@theme_fg_color, 0.14);"
    "}"
    ".ctrl-card {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  border-radius: 16px;"
    "  border: 1px solid alpha(@theme_fg_color, 0.10);"
    "  box-shadow: 0 8px 16px -4px rgba(0, 0, 0, 0.40),"
    "              0 2px 4px rgba(0, 0, 0, 0.20),"
    "              inset 0 1px 0 alpha(@theme_fg_color, 0.06);"
    "}"
    ".ctrl-sep { margin: 6px 14px; background-color: alpha(@theme_fg_color, 0.08); }"
    "window.obwl-control scale trough {"
    "  background-color: alpha(@theme_fg_color, 0.14);"
    "  min-height: 4px;"
    "  border-radius: 2px;"
    "}"
    "window.obwl-control scale highlight {"
    "  background-color: @theme_selected_bg_color;"
    "  border-radius: 2px;"
    "}"
    "window.obwl-control scale slider {"
    "  all: unset;"
    "  background-color: @theme_fg_color;"
    "  border-radius: 50%;"
    "  min-width: 14px;"
    "  min-height: 14px;"
    "  margin: -5px 0;"
    "}"
    ".media-card {"
    "  background-color: alpha(@theme_fg_color, 0.06);"
    "  border-radius: 14px;"
    "  padding: 8px;"
    "}"
    ".media-art {"
    "  border-radius: 10px;"
    "  background-color: alpha(@theme_fg_color, 0.08);"
    "}"
    ".night-overlay { background-color: mix(@warning_color, red, 0.35); }"  // warm amber and the overlay opacity sets alpha
    ".ctrl-action {"
    "  border-radius: 8px;"
    "  padding: 4px 2px;"
    "}"
    ".ctrl-card .heading { font-size: 1rem; font-weight: 500; }"
    ".ctrl-card .caption, .ctrl-card label.dim-label, .ctrl-card dropdown { font-size: 0.93rem; }"
    // some themes frame flat buttons and the circle already shows state
    ".ctrl-action, .ctrl-action:hover, .ctrl-action:checked, .ctrl-action:focus {"
    "  background: none; box-shadow: none; border-color: transparent; outline: none;"
    "}"
    ".ctrl-icon {"
    "  min-width: 40px;"
    "  min-height: 40px;"
    "  border-radius: 20px;"
    "  background-color: alpha(@theme_fg_color, 0.10);"
    "}"
    ".ctrl-action:hover .ctrl-icon { background-color: alpha(@theme_fg_color, 0.16); }"
    ".ctrl-action:checked .ctrl-icon {"
    "  background-color: @theme_selected_bg_color;"
    "  color: @theme_selected_fg_color;"
    "}"
    ".row-menu-item {"
    "  all: unset;"
    "  min-height: 28px;"
    "  padding: 0 8px;"
    "  border-radius: 8px;"
    "}"
    ".row-menu-item:hover, .row-menu-item:focus-visible { background-color: alpha(@theme_fg_color, 0.08); }"
    ".row-menu-item.danger { color: @error_color; }"
    ".row-menu-item.danger:hover, .row-menu-item.danger:focus-visible { background-color: alpha(@error_color, 0.14); }"
    "row:not(:hover):not(:focus-within) .row-menu-reveal { opacity: 0; }"
    ;

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    bool            visible;

    WifiPanel      *wifi;
    BluetoothPanel *bt;
    AudioPanel     *audio;
    MprisPanel     *mpris;
    GtkWindow      *nightlight;  // warm overlay or NULL when off
    GtkWidget      *nightlight_sw;

    /* each section's root plus its trailing separator so Reload can flip
     * both from control.toml */
    GtkWidget *sec_wifi;       GtkWidget *sep_wifi;
    GtkWidget *sec_bt;         GtkWidget *sep_bt;
    GtkWidget *sec_audio;      GtkWidget *sep_audio;
    GtkWidget *sec_brightness;  // NULL when no backlight device exists
    GtkWidget *sec_nightlight; GtkWidget *sep_nightlight;
    GtkWidget *sec_media;

    GtkWidget *actions_reveal;
    GtkWidget *actions_expand_btn;
} ControlState;

static ControlState *g_ctrl = NULL;

static void ctrl_hide(void);

static void set_actions_open(bool open) {
    gtk_revealer_set_reveal_child(GTK_REVEALER(g_ctrl->actions_reveal), open);
    GtkWidget *btn = g_ctrl->actions_expand_btn;
    gtk_image_set_from_icon_name(g_object_get_data(G_OBJECT(btn), "icon"),
        open ? "pan-up-symbolic" : "pan-down-symbolic");
    gtk_label_set_text(g_object_get_data(G_OBJECT(btn), "label"), open ? "Less" : "More");
}

static void on_expand_clicked(GtkButton *btn, gpointer data) {
    if (!g_ctrl || !g_ctrl->actions_reveal) return;
    set_actions_open(!gtk_revealer_get_reveal_child(GTK_REVEALER(g_ctrl->actions_reveal)));
}

static void actions_panel_collapse(void) {
    if (g_ctrl && g_ctrl->actions_reveal && g_ctrl->actions_expand_btn)
        set_actions_open(false);
}


static void apply_section_visibility(void);
static double nightlight_opacity(void);
static void nightlight_apply(bool state);
static gboolean on_nightlight_toggled(GtkSwitch *sw, gboolean state, gpointer data);

// g_free needs two args to fit GClosureNotify
static void closure_free_cmd(gpointer data, GClosure *closure) {
    (void)closure; g_free(data);
}

static void on_quick_action_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    ctrl_hide();  // first or a screenshot catches the panel itself
    g_spawn_command_line_async((const char *)data, NULL);
}

static gboolean disarm(gpointer lbl) {
    gtk_label_set_text(GTK_LABEL(lbl), g_object_get_data(G_OBJECT(lbl), "orig"));
    g_object_set_data(G_OBJECT(lbl), "armed", NULL);
    return G_SOURCE_REMOVE;
}

// log out reboot and shutdown want a second click within 3s
static void on_power_clicked(GtkButton *btn, gpointer cmd) {
    GtkWidget *lbl = g_object_get_data(G_OBJECT(btn), "label");
    if (g_object_get_data(G_OBJECT(lbl), "armed")) {
        on_quick_action_clicked(btn, cmd);
        return;
    }
    g_object_set_data(G_OBJECT(lbl), "armed", GINT_TO_POINTER(1));
    gtk_label_set_text(GTK_LABEL(lbl), "Click again");
    g_timeout_add_seconds(3, disarm, lbl);
}

static void ctrl_hide(void) {
    if (!g_ctrl || !g_ctrl->visible) return;
    g_ctrl->visible = false;
    gtk_widget_set_visible(GTK_WIDGET(g_ctrl->win), false);
}

static void ctrl_show(void) {
    if (!g_ctrl || g_ctrl->visible) return;
    if (g_ctrl->wifi) wifi_panel_collapse(g_ctrl->wifi);
    if (g_ctrl->bt)   bluetooth_panel_collapse(g_ctrl->bt);
    actions_panel_collapse();
    g_ctrl->visible = true;
    gtk_widget_set_visible(GTK_WIDGET(g_ctrl->win), true);
    gtk_window_present(g_ctrl->win);
}

static void ctrl_toggle(void) {
    if (g_ctrl && g_ctrl->visible) ctrl_hide();
    else ctrl_show();
}

static gboolean on_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
    guint keycode, GdkModifierType state, gpointer data)
{
    (void)ctrl; (void)keycode; (void)state; (void)data;
    if (keyval == GDK_KEY_Escape) {
        ctrl_hide();
        return true;
    }
    return false;
}

static guint g_hide_timer = 0;

static gboolean on_hide_check(gpointer data) {
    (void)data;
    g_hide_timer = 0;
    if (g_ctrl && g_ctrl->visible && !gtk_window_is_active(g_ctrl->win))
        ctrl_hide();
    return G_SOURCE_REMOVE;
}

static void on_focus_change(GtkWindow *win, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    if (!gtk_window_is_active(win) && g_ctrl && g_ctrl->visible) {
        // a GtkDropDown popup steals focus briefly so wait before hiding
        if (!g_hide_timer)
            g_hide_timer = g_timeout_add(300, on_hide_check, NULL);
    } else if (g_hide_timer) {
        g_source_remove(g_hide_timer);
        g_hide_timer = 0;
    }
}

// org.obwl.Control: Toggle, Show, Hide, SetTheme(s), SetIconTheme(s)
static void handle_method(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *method,
    GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)data;

    if (strcmp(method, "Toggle") == 0) {
        layer_popup_anchor(g_ctrl->win, NULL, -1);
        ctrl_toggle();
    }
    else if (strcmp(method, "ToggleAt") == 0) {
        const char *edge;
        int pos;
        g_variant_get(params, "(&si)", &edge, &pos);
        layer_popup_anchor(g_ctrl->win, edge, pos);
        ctrl_toggle();
    }
    else if (strcmp(method, "Show")   == 0) ctrl_show();
    else if (strcmp(method, "Hide")   == 0) ctrl_hide();
    else if (strcmp(method, "SetTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-theme-name", name, NULL);
    } else if (strcmp(method, "SetIconTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-icon-theme-name", name, NULL);
    } else if (strcmp(method, "SetFont") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-font-name", name, NULL);
    } else if (strcmp(method, "SetCursorTheme") == 0) {
        const char *name = NULL;
        g_variant_get(params, "(&s)", &name);
        if (name) g_object_set(gtk_settings_get_default(), "gtk-cursor-theme-name", name, NULL);
    } else if (strcmp(method, "SetNightLight") == 0) {
        gboolean on = false;
        g_variant_get(params, "(b)", &on);
        nightlight_apply(on);
        if (g_ctrl->nightlight_sw) {
            g_signal_handlers_block_by_func(g_ctrl->nightlight_sw, on_nightlight_toggled, NULL);
            gtk_switch_set_active(GTK_SWITCH(g_ctrl->nightlight_sw), on);
            g_signal_handlers_unblock_by_func(g_ctrl->nightlight_sw, on_nightlight_toggled, NULL);
        }
    } else if (strcmp(method, "GetNightLight") == 0) {
        g_dbus_method_invocation_return_value(inv,
            g_variant_new("(b)", g_ctrl->nightlight != NULL));
        return;
    } else if (strcmp(method, "Reload") == 0) {
        apply_section_visibility();
        if (g_ctrl->nightlight)
            gtk_widget_set_opacity(GTK_WIDGET(g_ctrl->nightlight), nightlight_opacity());
    } else {
        g_dbus_method_invocation_return_error(inv,
            G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
            "unknown method: %s", method);
        return;
    }
    g_dbus_method_invocation_return_value(inv, NULL);
}

static const GDBusInterfaceVTable vtable = { .method_call = handle_method };

static const char iface_xml[] =
    "<node>"
    "  <interface name='org.obwl.Control'>"
    "    <method name='Toggle'/>"
    "    <method name='SetNightLight'><arg type='b' direction='in'/></method>"
    "    <method name='GetNightLight'><arg type='b' direction='out'/></method>"
    "    <method name='ToggleAt'><arg type='s' direction='in'/><arg type='i' direction='in'/></method>"
    "    <method name='Show'/>"
    "    <method name='Hide'/>"
    "    <method name='SetTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetIconTheme'><arg type='s' direction='in'/></method>"
    "    <method name='SetFont'><arg type='s' direction='in'/></method>"
    "    <method name='SetCursorTheme'><arg type='s' direction='in'/></method>"
    "    <method name='Reload'/>"
    "  </interface>"
    "</node>";

static gboolean brightness_apply(gpointer data) {
    GtkRange *r = data;
    double val = gtk_range_get_value(r);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "brightnessctl set %.0f", val);
    g_spawn_command_line_async(cmd, NULL);
    return G_SOURCE_REMOVE;
}

static guint g_brightness_timer = 0;

static void on_brightness_changed(GtkRange *r, gpointer data) {
    (void)data;
    if (g_brightness_timer) g_source_remove(g_brightness_timer);
    g_brightness_timer = g_timeout_add(80, brightness_apply, r);
}

#define PPD "org.freedesktop.UPower.PowerProfiles"
static const char *PROFILES[] = {"power-saver", "balanced", "performance"};

static void on_profile_changed(GtkDropDown *dd, GParamSpec *p, gpointer sys) {
    guint s = gtk_drop_down_get_selected(dd);
    if (s >= G_N_ELEMENTS(PROFILES)) return;
    g_dbus_connection_call(sys, PPD, "/org/freedesktop/UPower/PowerProfiles",
        "org.freedesktop.DBus.Properties", "Set",
        g_variant_new("(ssv)", PPD, "ActiveProfile", g_variant_new_string(PROFILES[s])),
        NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

// NULL when no power-profiles-daemon or tuned-ppd is running
static GtkWidget *power_mode_row(void) {
    GDBusConnection *sys = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    GVariant *r = sys ? g_dbus_connection_call_sync(sys, PPD, "/org/freedesktop/UPower/PowerProfiles",
        "org.freedesktop.DBus.Properties", "Get", g_variant_new("(ss)", PPD, "ActiveProfile"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, NULL, NULL) : NULL;
    if (!r) {
        g_clear_object(&sys);
        return NULL;
    }

    GVariant *v;
    g_variant_get(r, "(v)", &v);
    const char *cur = g_variant_get_string(v, NULL);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(row, 14);
    gtk_widget_set_margin_end(row, 14);
    gtk_widget_set_margin_top(row, 6);
    gtk_widget_set_margin_bottom(row, 6);
    GtkWidget *ic = gtk_image_new_from_icon_name("power-profile-balanced-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
    gtk_box_append(GTK_BOX(row), ic);
    GtkWidget *lbl = gtk_label_new("Power Mode");
    gtk_widget_add_css_class(lbl, "heading");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_widget_set_hexpand(lbl, true);
    gtk_box_append(GTK_BOX(row), lbl);

    const char *names[] = {"Power Saver", "Balanced", "Performance", NULL};
    GtkWidget *dd = gtk_drop_down_new_from_strings(names);
    gtk_widget_set_valign(dd, GTK_ALIGN_CENTER);
    for (guint i = 0; i < G_N_ELEMENTS(PROFILES); i++)
        if (strcmp(cur, PROFILES[i]) == 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), i);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(on_profile_changed), sys);
    gtk_box_append(GTK_BOX(row), dd);

    g_variant_unref(v);
    g_variant_unref(r);
    return row;
}

// dcp panels reject gamma so use a warm click through overlay instead
static void click_through(GtkWidget *w) {
    cairo_region_t *none = cairo_region_create();
    gdk_surface_set_input_region(gtk_native_get_surface(GTK_NATIVE(w)), none);
    cairo_region_destroy(none);
}

static double nightlight_opacity(void) {
    toml_table_t *cfg = config_load(config_path("control.toml"));
    int v = (int)config_int(config_table(cfg, "nightlight"), "strength", 16);
    config_free(cfg);
    return CLAMP(v, 5, 40) / 100.0;
}

static void nightlight_apply(bool state) {
    if (state && !g_ctrl->nightlight) {
        // shortcut: one overlay for all outputs until per monitor overlays land
        g_ctrl->nightlight = layer_overlay_new(gdk_display_get_default(), nightlight_opacity());
        GtkWidget *tint = gtk_window_get_child(g_ctrl->nightlight);
        gtk_widget_remove_css_class(tint, "dim-overlay");
        gtk_widget_add_css_class(tint, "night-overlay");
        g_signal_connect(g_ctrl->nightlight, "realize", G_CALLBACK(click_through), NULL);
        gtk_window_present(g_ctrl->nightlight);
    } else if (!state && g_ctrl->nightlight) {
        gtk_window_destroy(g_ctrl->nightlight);
        g_ctrl->nightlight = NULL;
    }
}

static gboolean on_nightlight_toggled(GtkSwitch *sw, gboolean state, gpointer data) {
    (void)sw; (void)data;
    nightlight_apply(state);
    return false;
}

// themes pad their larger symbolic sizes so icons stay 16px and the circle gives the size
static GtkWidget *action_icon(GtkWidget *img) {
    GtkWidget *circle = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(circle, "ctrl-icon");
    gtk_widget_set_halign(circle, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(img, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand(img, true);
    gtk_box_append(GTK_BOX(circle), img);
    return circle;
}

// fixed width labels give both rows one column grid
static GtkWidget *action_label(const char *text) {
    GtkWidget *lbl = gtk_label_new(text);
    gtk_widget_add_css_class(lbl, "caption");
    gtk_label_set_wrap(GTK_LABEL(lbl), true);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 10);  // columns are a fifth of the panel so only real phrases wrap
    gtk_label_set_justify(GTK_LABEL(lbl), GTK_JUSTIFY_CENTER);
    return lbl;
}

static void top_align(GtkWidget *row) {
    for (GtkWidget *c = gtk_widget_get_first_child(row); c; c = gtk_widget_get_next_sibling(c))
        gtk_widget_set_valign(c, GTK_ALIGN_START);
}

static void on_dark_toggled(GtkToggleButton *btn, gpointer data) {
    set_dark_style(gtk_toggle_button_get_active(btn));
}

static void on_dnd_toggled(GtkToggleButton *btn, gpointer data) {
    GtkWidget *icon = data;
    bool dnd = gtk_toggle_button_get_active(btn);
    gtk_image_set_from_icon_name(GTK_IMAGE(icon),
        dnd ? "notifications-disabled-symbolic" : "preferences-system-notifications-symbolic");
    GDBusConnection *bus = g_application_get_dbus_connection(
        G_APPLICATION(g_ctrl->app));
    g_dbus_connection_call(bus,
        "org.obwl.Notify", "/org/obwl/Notify", "org.obwl.Notify",
        "SetDoNotDisturb", g_variant_new("(b)", dnd),
        NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* apply control.toml [sections] to the built widgets. every key defaults true
 * so a missing file keeps everything visible. sep_wifi follows wifi so hiding
 * a section takes its separator with it */
static void apply_section_visibility(void) {
    if (!g_ctrl) return;

    toml_table_t *cfg = config_load(config_path("control.toml"));
    toml_table_t *sec = config_table(cfg, "sections");

    bool show_wifi       = config_bool(sec, "wifi",       true);
    bool show_bt         = config_bool(sec, "bluetooth",  true);
    bool show_audio      = config_bool(sec, "audio",      true);
    bool show_brightness = config_bool(sec, "brightness", true);
    bool show_nightlight = config_bool(sec, "nightlight", true);
    bool show_media      = config_bool(sec, "media",      true);

    if (g_ctrl->sec_wifi)       gtk_widget_set_visible(g_ctrl->sec_wifi, show_wifi);
    if (g_ctrl->sep_wifi)       gtk_widget_set_visible(g_ctrl->sep_wifi, show_wifi);
    if (g_ctrl->sec_bt)         gtk_widget_set_visible(g_ctrl->sec_bt, show_bt);
    if (g_ctrl->sep_bt)         gtk_widget_set_visible(g_ctrl->sep_bt, show_bt);
    if (g_ctrl->sec_audio)      gtk_widget_set_visible(g_ctrl->sec_audio, show_audio);
    if (g_ctrl->sep_audio)      gtk_widget_set_visible(g_ctrl->sep_audio, show_audio);
    if (g_ctrl->sec_brightness) gtk_widget_set_visible(g_ctrl->sec_brightness, show_brightness);
    if (g_ctrl->sec_nightlight) gtk_widget_set_visible(g_ctrl->sec_nightlight, show_nightlight);
    if (g_ctrl->sep_nightlight) gtk_widget_set_visible(g_ctrl->sep_nightlight, show_nightlight);
    if (g_ctrl->sec_media)      gtk_widget_set_visible(g_ctrl->sec_media, show_media);

    config_free(cfg);
}

static void build_window(GtkApplication *app) {
    g_ctrl->win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_decorated(g_ctrl->win, false);
    gtk_window_set_default_size(g_ctrl->win, 340, -1);
    gtk_widget_add_css_class(GTK_WIDGET(g_ctrl->win), "obwl-control");

    gtk_layer_init_for_window(g_ctrl->win);
    gtk_layer_set_layer(g_ctrl->win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(g_ctrl->win, "obwl-control");
    gtk_layer_set_keyboard_mode(g_ctrl->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    layer_popup_anchor(g_ctrl->win, NULL, -1);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CONTROL_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_ctrl->win)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(vbox, 6);
    gtk_widget_set_margin_bottom(vbox, 6);

    g_ctrl->wifi = wifi_panel_new();
    g_ctrl->sec_wifi = wifi_panel_get_widget(g_ctrl->wifi);
    gtk_box_append(GTK_BOX(vbox), g_ctrl->sec_wifi);

    GtkWidget *sep1 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep1, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep1);
    g_ctrl->sep_wifi = sep1;

    g_ctrl->bt = bluetooth_panel_new();
    g_ctrl->sec_bt = bluetooth_panel_get_widget(g_ctrl->bt);
    gtk_box_append(GTK_BOX(vbox), g_ctrl->sec_bt);

    GtkWidget *sep2 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep2, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep2);
    g_ctrl->sep_bt = sep2;

    g_ctrl->audio = audio_panel_new();
    g_ctrl->sec_audio = audio_panel_get_widget(g_ctrl->audio);
    gtk_box_append(GTK_BOX(vbox), g_ctrl->sec_audio);

    GtkWidget *sep3 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep3, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep3);
    g_ctrl->sep_audio = sep3;

    {
        char *max_str = NULL;
        g_spawn_command_line_sync("brightnessctl max", &max_str, NULL, NULL, NULL);
        if (max_str && atoi(g_strstrip(max_str)) > 0) {
            char *cur_str = NULL;
            g_spawn_command_line_sync("brightnessctl get", &cur_str, NULL, NULL, NULL);
            double max_val = atof(max_str);
            double cur_val = cur_str ? atof(g_strstrip(cur_str)) : max_val;

            GtkWidget *br_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            gtk_widget_set_margin_start(br_row, 14);
            gtk_widget_set_margin_end(br_row, 14);
            gtk_widget_set_margin_top(br_row, 6);
            gtk_widget_set_margin_bottom(br_row, 6);
            GtkWidget *br_ic = gtk_image_new_from_icon_name("display-brightness-symbolic");
            gtk_image_set_pixel_size(GTK_IMAGE(br_ic), 16);
            gtk_box_append(GTK_BOX(br_row), br_ic);
            GtkWidget *br_sl = gtk_scale_new_with_range(
                GTK_ORIENTATION_HORIZONTAL, 0, max_val, 1);
            gtk_scale_set_draw_value(GTK_SCALE(br_sl), false);
            gtk_widget_set_hexpand(br_sl, true);
            gtk_range_set_value(GTK_RANGE(br_sl), cur_val);
            g_signal_connect(br_sl, "value-changed", G_CALLBACK(on_brightness_changed), NULL);
            gtk_box_append(GTK_BOX(br_row), br_sl);
            gtk_box_append(GTK_BOX(vbox), br_row);
            g_ctrl->sec_brightness = br_row;

            g_free(cur_str);
        }
        g_free(max_str);
    }

    GtkWidget *nl_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(nl_row, 14);
    gtk_widget_set_margin_end(nl_row, 14);
    gtk_widget_set_margin_top(nl_row, 6);
    gtk_widget_set_margin_bottom(nl_row, 6);
    gtk_widget_set_size_request(nl_row, -1, 28);
    GtkWidget *nl_icon = gtk_image_new_from_icon_name("weather-clear-night-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(nl_icon), 16);
    gtk_box_append(GTK_BOX(nl_row), nl_icon);
    GtkWidget *nl_label_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(nl_label_col, true);
    GtkWidget *nl_title = gtk_label_new("Night Light");
    gtk_widget_set_halign(nl_title, GTK_ALIGN_START);
    gtk_widget_add_css_class(nl_title, "heading");
    gtk_box_append(GTK_BOX(nl_label_col), nl_title);
    gtk_widget_set_valign(nl_label_col, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(nl_row), nl_label_col);
    GtkWidget *nl_sw = gtk_switch_new();
    gtk_widget_set_valign(nl_sw, GTK_ALIGN_CENTER);
    g_ctrl->nightlight_sw = nl_sw;
    g_signal_connect(nl_sw, "state-set", G_CALLBACK(on_nightlight_toggled), NULL);
    gtk_box_append(GTK_BOX(nl_row), nl_sw);
    gtk_box_append(GTK_BOX(vbox), nl_row);
    g_ctrl->sec_nightlight = nl_row;

    // power mode after the display pair so it doesn't split them
    GtkWidget *pm_row = power_mode_row();
    if (pm_row) {
        GtkWidget *sep = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
        gtk_widget_add_css_class(sep, "ctrl-sep");
        gtk_box_append(GTK_BOX(vbox), sep);
        gtk_box_append(GTK_BOX(vbox), pm_row);
    }

    GtkWidget *sep4 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep4, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep4);
    g_ctrl->sep_nightlight = sep4;

    g_ctrl->mpris = mpris_panel_new();
    g_ctrl->sec_media = mpris_panel_get_widget(g_ctrl->mpris);
    gtk_box_append(GTK_BOX(vbox), g_ctrl->sec_media);

    // 4 always visible plus an expand button that reveals the power row
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_top(actions, 6);

    GtkWidget *row1_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_hexpand(row1_box, true);

    GtkWidget *row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_box_set_homogeneous(GTK_BOX(row1), true);
    gtk_widget_set_hexpand(row1, true);

    GtkWidget *dnd_btn = gtk_toggle_button_new();
    gtk_widget_add_css_class(dnd_btn, "flat");
    gtk_widget_add_css_class(dnd_btn, "ctrl-action");
    GtkWidget *dnd_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *dnd_ic  = gtk_image_new_from_icon_name("preferences-system-notifications-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(dnd_ic), 16);
    gtk_widget_set_halign(dnd_ic, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(dnd_ic, GTK_ALIGN_CENTER);
    GtkWidget *dnd_lbl = action_label("DND");
    gtk_widget_set_tooltip_text(dnd_btn, "Do Not Disturb");
    gtk_label_set_justify(GTK_LABEL(dnd_lbl), GTK_JUSTIFY_CENTER);
    gtk_box_append(GTK_BOX(dnd_col), action_icon(dnd_ic));
    gtk_box_append(GTK_BOX(dnd_col), dnd_lbl);
    gtk_button_set_child(GTK_BUTTON(dnd_btn), dnd_col);
    g_signal_connect(dnd_btn, "toggled", G_CALLBACK(on_dnd_toggled), dnd_ic);
    gtk_box_append(GTK_BOX(row1), dnd_btn);

    GtkWidget *dark_btn = gtk_toggle_button_new();
    gtk_widget_add_css_class(dark_btn, "flat");
    gtk_widget_add_css_class(dark_btn, "ctrl-action");
    GtkWidget *dark_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    // theme's own dark icon when it has one else ours from hicolor
    GIcon *dark_gicon = g_themed_icon_new_from_names(
        (char *[]){"dark-mode-symbolic", "obwl-dark-style-symbolic", NULL}, -1);
    GtkWidget *dark_ic = gtk_image_new_from_gicon(dark_gicon);
    g_object_unref(dark_gicon);
    gtk_image_set_pixel_size(GTK_IMAGE(dark_ic), 16);
    GtkWidget *dark_lbl = action_label("Dark Mode");
    gtk_box_append(GTK_BOX(dark_col), action_icon(dark_ic));
    gtk_box_append(GTK_BOX(dark_col), dark_lbl);
    gtk_button_set_child(GTK_BUTTON(dark_btn), dark_col);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(dark_btn), dark_style_active());
    g_signal_connect(dark_btn, "toggled", G_CALLBACK(on_dark_toggled), NULL);
    gtk_box_append(GTK_BOX(row1), dark_btn);

    const struct { const char *icon; const char *label; const char *cmd; } top_btns[] = {
        { "camera-photo-symbolic",         "Screenshot", "sh -c 'grim -g \"$(slurp)\" ~/Pictures/screenshot-$(date +%Y%m%d-%H%M%S).png'" },
        { "preferences-system-symbolic",   "Settings",   "obwl-settings"                                },
        { NULL, NULL, NULL }
    };

    for (int i = 0; top_btns[i].icon; i++) {
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_add_css_class(btn, "ctrl-action");

        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *ic  = gtk_image_new_from_icon_name(top_btns[i].icon);
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
        gtk_widget_set_halign(ic, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(ic, GTK_ALIGN_CENTER);
        GtkWidget *lbl = action_label(top_btns[i].label);
        gtk_box_append(GTK_BOX(col), action_icon(ic));
        gtk_box_append(GTK_BOX(col), lbl);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        char *cmd_copy = g_strdup(top_btns[i].cmd);
        g_signal_connect_data(btn, "clicked",
            G_CALLBACK(on_quick_action_clicked),
            cmd_copy, closure_free_cmd, 0);

        gtk_box_append(GTK_BOX(row1), btn);
    }

    GtkWidget *expand_btn = gtk_button_new();
    gtk_widget_add_css_class(expand_btn, "flat");
    gtk_widget_add_css_class(expand_btn, "ctrl-action");
    GtkWidget *expand_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *expand_ic = gtk_image_new_from_icon_name("pan-down-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(expand_ic), 16);
    GtkWidget *expand_lbl = action_label("More");
    gtk_box_append(GTK_BOX(expand_col), action_icon(expand_ic));
    gtk_box_append(GTK_BOX(expand_col), expand_lbl);
    gtk_button_set_child(GTK_BUTTON(expand_btn), expand_col);
    g_object_set_data(G_OBJECT(expand_btn), "icon", expand_ic);
    g_object_set_data(G_OBJECT(expand_btn), "label", expand_lbl);
    g_ctrl->actions_expand_btn = expand_btn;
    gtk_box_append(GTK_BOX(row1), expand_btn);
    top_align(row1);
    gtk_box_append(GTK_BOX(row1_box), row1);

    gtk_box_append(GTK_BOX(actions), row1_box);

    GtkWidget *reveal = gtk_revealer_new();
    gtk_revealer_set_reveal_child(GTK_REVEALER(reveal), false);
    gtk_revealer_set_transition_type(GTK_REVEALER(reveal),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(reveal), 200);
    g_ctrl->actions_reveal = reveal;

    GtkWidget *row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_box_set_homogeneous(GTK_BOX(row2), true);
    // full width plus homogeneous gives both rows the same fifth
    gtk_widget_set_hexpand(row2, true);
    gtk_widget_set_margin_top(row2, 2);

    const struct { const char *icon; const char *label; const char *cmd; } bot_btns[] = {
        /* labwc --exit makes the compositor quit which SIGTERMs
         * obwl-session-children and unwinds the session cleanly */
        { "selection-mode-symbolic",       "Snip",       "obwl-snip"                                    },
        { "system-lock-screen-symbolic",   "Lock",       "loginctl lock-session"                        },
        { "system-log-out-symbolic",       "Log Out",    "labwc --exit"                                 },
        { "system-reboot-symbolic",        "Reboot",
          "dbus-send --system --print-reply --dest=org.freedesktop.login1 "
          "/org/freedesktop/login1 org.freedesktop.login1.Manager.Reboot boolean:true" },
        { "system-shutdown-symbolic",      "Shutdown",
          "dbus-send --system --print-reply --dest=org.freedesktop.login1 "
          "/org/freedesktop/login1 org.freedesktop.login1.Manager.PowerOff boolean:true" },
        { NULL, NULL, NULL }
    };

    for (int i = 0; bot_btns[i].icon; i++) {
        GtkWidget *btn = gtk_button_new();
        gtk_widget_add_css_class(btn, "flat");
        gtk_widget_add_css_class(btn, "ctrl-action");

        GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget *ic  = gtk_image_new_from_icon_name(bot_btns[i].icon);
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
        gtk_widget_set_halign(ic, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(ic, GTK_ALIGN_CENTER);
        GtkWidget *lbl = action_label(bot_btns[i].label);
        gtk_box_append(GTK_BOX(col), action_icon(ic));
        gtk_box_append(GTK_BOX(col), lbl);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        char *cmd_copy = g_strdup(bot_btns[i].cmd);
        g_object_set_data(G_OBJECT(btn), "label", lbl);
        g_object_set_data_full(G_OBJECT(lbl), "orig", g_strdup(bot_btns[i].label), g_free);
        g_signal_connect_data(btn, "clicked",
            G_CALLBACK(i < 2 ? on_quick_action_clicked : on_power_clicked),
            cmd_copy, closure_free_cmd, 0);

        gtk_box_append(GTK_BOX(row2), btn);
    }
    top_align(row2);
    gtk_revealer_set_child(GTK_REVEALER(reveal), row2);
    gtk_box_append(GTK_BOX(actions), reveal);

    g_signal_connect(expand_btn, "clicked", G_CALLBACK(on_expand_clicked), NULL);

    gtk_box_append(GTK_BOX(vbox), actions);

    layer_popup_card(g_ctrl->win, vbox, "ctrl-card");
    g_signal_connect(g_ctrl->win, "notify::is-active",
        G_CALLBACK(on_focus_change), NULL);

    GtkEventController *kp = gtk_event_controller_key_new();
    g_signal_connect(kp, "key-pressed", G_CALLBACK(on_key_pressed), NULL);
    gtk_widget_add_controller(GTK_WIDGET(g_ctrl->win), kp);

    apply_section_visibility();

    gtk_widget_set_visible(GTK_WIDGET(g_ctrl->win), false);
}

static void app_activate(GtkApplication *app, gpointer data) {
    (void)data;
    if (g_ctrl)
        return;
    g_ctrl = g_new0(ControlState, 1);
    g_ctrl->app = app;

    build_window(app);

    GDBusConnection *conn = g_application_get_dbus_connection(G_APPLICATION(app));
    GDBusNodeInfo *node = g_dbus_node_info_new_for_xml(iface_xml, NULL);
    GError *err = NULL;
    g_dbus_connection_register_object(conn, "/org/obwl/Control",
        node->interfaces[0], &vtable, NULL, NULL, &err);
    g_dbus_node_info_unref(node);
    if (err) { log_error("dbus register: %s", err->message); g_error_free(err); }

    g_application_hold(G_APPLICATION(app));
    log_info("obwl-control ready");
}

#ifdef OBWL_SHELL
// hosted by obwl-shell
void obwl_control_start(GtkApplication *app) { app_activate(app, NULL); }
#else
static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("control", LOG_INFO);

    if (argc >= 1 && strstr(argv[0], "toggle")) {
        GError *err = NULL;
        GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
        if (bus) {
            g_dbus_connection_call_sync(bus,
                "org.obwl.Control", "/org/obwl/Control", "org.obwl.Control",
                "Toggle", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
            g_object_unref(bus);
        }
        if (err) g_error_free(err);
        return 0;
    }

    GtkApplication *app = gtk_application_new("org.obwl.Control",
        G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT,  on_sigterm, app);

    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
#endif
