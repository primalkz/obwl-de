#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-layer-shell.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <string.h>
#include <signal.h>

#include "wifi.h"
#include "bluetooth.h"
#include "audio.h"
#include "mpris.h"
#include "../common/log.h"
#include "../common/ipc.h"
#include "../common/config.h"

/* obwl-control: control center overlay started once by the supervisor and
 * toggled over DBus. sections are wifi, bluetooth, audio and media */

static const char CONTROL_CSS[] =
    "window.obwl-control {"
    "  background-color: mix(@theme_bg_color, @theme_fg_color, 0.07);"
    "  border-radius: 16px;"
    "  border: 1px solid alpha(@theme_fg_color, 0.10);"
    "  box-shadow: 0 8px 28px rgba(0, 0, 0, 0.40),"
    "              0 2px 6px rgba(0, 0, 0, 0.24),"
    "              inset 0 1px 0 alpha(@theme_fg_color, 0.06);"
    "}"
    ".ctrl-sep { margin: 6px 14px; }"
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
    ".ctrl-action {"
    "  border-radius: 8px;"
    "  padding: 6px 10px;"
    "  font-size: 11px;"
    "}"
    ;

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    bool            visible;

    WifiPanel      *wifi;
    BluetoothPanel *bt;
    AudioPanel     *audio;
    MprisPanel     *mpris;
    GPid            nightlight_pid;  // wlsunset child, 0 = not running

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

static void on_expand_clicked(GtkButton *btn, gpointer data) {
    (void)data;
    if (!g_ctrl || !g_ctrl->actions_reveal) return;
    gboolean revealed = !gtk_revealer_get_reveal_child(GTK_REVEALER(g_ctrl->actions_reveal));
    gtk_revealer_set_reveal_child(GTK_REVEALER(g_ctrl->actions_reveal), revealed);
    gtk_button_set_icon_name(btn, revealed ? "pan-down-symbolic" : "pan-end-symbolic");
}

static void actions_panel_collapse(void) {
    if (!g_ctrl) return;
    if (g_ctrl->actions_reveal)
        gtk_revealer_set_reveal_child(GTK_REVEALER(g_ctrl->actions_reveal), false);
    if (g_ctrl->actions_expand_btn)
        gtk_button_set_icon_name(GTK_BUTTON(g_ctrl->actions_expand_btn), "pan-end-symbolic");
}


static void apply_section_visibility(void);

// g_free needs two args to fit GClosureNotify
static void closure_free_cmd(gpointer data, GClosure *closure) {
    (void)closure; g_free(data);
}

static void on_quick_action_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    g_spawn_command_line_async((const char *)data, NULL);
    ctrl_hide();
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

    if      (strcmp(method, "Toggle") == 0) ctrl_toggle();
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
    } else if (strcmp(method, "Reload") == 0) {
        apply_section_visibility();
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

static void on_nightlight_toggled(GtkSwitch *sw, gboolean state, gpointer data) {
    (void)sw; (void)data;
    if (state) {
        /* wlsunset drives wlr-gamma-control. -t is the evening minimum
         * and -T the daytime maximum */
        const char *argv[] = {
            "wlsunset", "-l", "48.8", "-L", "2.3",
            "-t", "3500", "-T", "5500", NULL
        };
        GError *err = NULL;
        if (!g_spawn_async(NULL, (char **)argv, NULL,
                G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
                NULL, NULL, &g_ctrl->nightlight_pid, &err)) {
            log_warn("night light: wlsunset not found - install it first");
            if (err) g_error_free(err);
            gtk_switch_set_active(sw, false);
            g_ctrl->nightlight_pid = 0;
        }
    } else {
        if (g_ctrl->nightlight_pid > 0) {
            kill(g_ctrl->nightlight_pid, SIGTERM);
            g_spawn_close_pid(g_ctrl->nightlight_pid);
            g_ctrl->nightlight_pid = 0;
        }
    }
}

static void on_dnd_toggled(GtkToggleButton *btn, gpointer data) {
    GtkWidget *icon = data;
    bool dnd = gtk_toggle_button_get_active(btn);
    gtk_image_set_from_icon_name(GTK_IMAGE(icon),
        dnd ? "notification-disabled-symbolic" : "notification-alert-symbolic");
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
    gtk_layer_set_exclusive_zone(g_ctrl->win, -1);
    gtk_layer_set_keyboard_mode(g_ctrl->win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    gtk_layer_set_anchor(g_ctrl->win, GTK_LAYER_SHELL_EDGE_TOP,   true);
    gtk_layer_set_anchor(g_ctrl->win, GTK_LAYER_SHELL_EDGE_RIGHT, true);
    gtk_layer_set_margin(g_ctrl->win, GTK_LAYER_SHELL_EDGE_TOP,   44);  // below panel
    gtk_layer_set_margin(g_ctrl->win, GTK_LAYER_SHELL_EDGE_RIGHT, 8);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CONTROL_CSS);
    gtk_style_context_add_provider_for_display(
        gtk_widget_get_display(GTK_WIDGET(g_ctrl->win)),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(vbox, 6);
    gtk_widget_set_margin_bottom(vbox, 10);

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
    gtk_widget_set_margin_top(nl_row, 10);
    gtk_widget_set_margin_bottom(nl_row, 10);
    GtkWidget *nl_icon = gtk_image_new_from_icon_name("night-light-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(nl_icon), 16);
    gtk_box_append(GTK_BOX(nl_row), nl_icon);
    GtkWidget *nl_label_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(nl_label_col, true);
    GtkWidget *nl_title = gtk_label_new("Night Light");
    gtk_widget_set_halign(nl_title, GTK_ALIGN_START);
    gtk_widget_add_css_class(nl_title, "heading");
    gtk_box_append(GTK_BOX(nl_label_col), nl_title);
    GtkWidget *nl_sub = gtk_label_new("Warm color temperature (needs wlsunset)");
    gtk_widget_set_halign(nl_sub, GTK_ALIGN_START);
    gtk_widget_add_css_class(nl_sub, "caption");
    gtk_widget_add_css_class(nl_sub, "dim-label");
    gtk_box_append(GTK_BOX(nl_label_col), nl_sub);
    gtk_box_append(GTK_BOX(nl_row), nl_label_col);
    GtkWidget *nl_sw = gtk_switch_new();
    gtk_widget_set_valign(nl_sw, GTK_ALIGN_CENTER);
    g_signal_connect(nl_sw, "state-set", G_CALLBACK(on_nightlight_toggled), NULL);
    gtk_box_append(GTK_BOX(nl_row), nl_sw);
    gtk_box_append(GTK_BOX(vbox), nl_row);
    g_ctrl->sec_nightlight = nl_row;

    GtkWidget *sep4 = gtk_separator_new(GTK_ORIENTATION_HORIZONTAL);
    gtk_widget_add_css_class(sep4, "ctrl-sep");
    gtk_box_append(GTK_BOX(vbox), sep4);
    g_ctrl->sep_nightlight = sep4;

    g_ctrl->mpris = mpris_panel_new();
    g_ctrl->sec_media = mpris_panel_get_widget(g_ctrl->mpris);
    gtk_box_append(GTK_BOX(vbox), g_ctrl->sec_media);

    // 4 always visible plus an expand button that reveals the power row
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(actions, 14);
    gtk_widget_set_margin_end(actions, 14);
    gtk_widget_set_margin_top(actions, 6);

    GtkWidget *row1_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(row1_box, GTK_ALIGN_CENTER);

    GtkWidget *row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);

    GtkWidget *dnd_btn = gtk_toggle_button_new();
    gtk_widget_add_css_class(dnd_btn, "flat");
    gtk_widget_add_css_class(dnd_btn, "ctrl-action");
    GtkWidget *dnd_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *dnd_ic  = gtk_image_new_from_icon_name("notification-alert-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(dnd_ic), 22);
    gtk_widget_set_halign(dnd_ic, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(dnd_ic, GTK_ALIGN_CENTER);
    GtkWidget *dnd_lbl = gtk_label_new("Do Not\nDisturb");
    gtk_widget_add_css_class(dnd_lbl, "caption");
    gtk_label_set_justify(GTK_LABEL(dnd_lbl), GTK_JUSTIFY_CENTER);
    gtk_box_append(GTK_BOX(dnd_col), dnd_ic);
    gtk_box_append(GTK_BOX(dnd_col), dnd_lbl);
    gtk_button_set_child(GTK_BUTTON(dnd_btn), dnd_col);
    g_signal_connect(dnd_btn, "toggled", G_CALLBACK(on_dnd_toggled), dnd_ic);
    gtk_box_append(GTK_BOX(row1), dnd_btn);

    const struct { const char *icon; const char *label; const char *cmd; } top_btns[] = {
        { "system-lock-screen-symbolic",   "Lock",       "loginctl lock-session"                        },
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
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 22);
        gtk_widget_set_halign(ic, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(ic, GTK_ALIGN_CENTER);
        GtkWidget *lbl = gtk_label_new(top_btns[i].label);
        gtk_widget_add_css_class(lbl, "caption");
        gtk_box_append(GTK_BOX(col), ic);
        gtk_box_append(GTK_BOX(col), lbl);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        char *cmd_copy = g_strdup(top_btns[i].cmd);
        g_signal_connect_data(btn, "clicked",
            G_CALLBACK(on_quick_action_clicked),
            cmd_copy, closure_free_cmd, 0);

        gtk_box_append(GTK_BOX(row1), btn);
    }
    gtk_box_append(GTK_BOX(row1_box), row1);

    GtkWidget *expand_btn = gtk_button_new_from_icon_name("pan-end-symbolic");
    gtk_widget_add_css_class(expand_btn, "flat");
    gtk_widget_add_css_class(expand_btn, "circular");
    gtk_widget_set_valign(expand_btn, GTK_ALIGN_CENTER);
    g_ctrl->actions_expand_btn = expand_btn;
    gtk_box_append(GTK_BOX(row1_box), expand_btn);

    gtk_box_append(GTK_BOX(actions), row1_box);

    GtkWidget *reveal = gtk_revealer_new();
    gtk_revealer_set_reveal_child(GTK_REVEALER(reveal), false);
    gtk_revealer_set_transition_type(GTK_REVEALER(reveal),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(reveal), 200);
    g_ctrl->actions_reveal = reveal;

    GtkWidget *row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(row2, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(row2, 2);

    const struct { const char *icon; const char *label; const char *cmd; } bot_btns[] = {
        /* labwc --exit makes the compositor quit which SIGTERMs
         * obwl-session-children and unwinds the session cleanly */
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
        gtk_image_set_pixel_size(GTK_IMAGE(ic), 22);
        gtk_widget_set_halign(ic, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(ic, GTK_ALIGN_CENTER);
        GtkWidget *lbl = gtk_label_new(bot_btns[i].label);
        gtk_widget_add_css_class(lbl, "caption");
        gtk_box_append(GTK_BOX(col), ic);
        gtk_box_append(GTK_BOX(col), lbl);
        gtk_button_set_child(GTK_BUTTON(btn), col);

        char *cmd_copy = g_strdup(bot_btns[i].cmd);
        g_signal_connect_data(btn, "clicked",
            G_CALLBACK(on_quick_action_clicked),
            cmd_copy, closure_free_cmd, 0);

        gtk_box_append(GTK_BOX(row2), btn);
    }
    gtk_revealer_set_child(GTK_REVEALER(reveal), row2);
    gtk_box_append(GTK_BOX(actions), reveal);

    g_signal_connect(expand_btn, "clicked", G_CALLBACK(on_expand_clicked), NULL);

    gtk_box_append(GTK_BOX(vbox), actions);

    gtk_window_set_child(g_ctrl->win, vbox);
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
