#include "audio.h"
#include <gio/gio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

/* audio panel using WirePlumber's pipewire-session-manager DBus API.
 * we talk to the PipeWire session manager (wireplumber or pipewirePulse)
 * through wpctl/pactl shell-outs for simplicity and zero extra deps.
 *
 * a full libnm-style approach would use libwireplumber GObject API but
 * that adds a large dep. wpctl is always present when pipewire is running.
 *
 * features: output device selector, volume slider, mute, mic level + mute. */

struct AudioPanel {
    GtkWidget *root;

    // output section
    GtkWidget *out_vol_slider;
    GtkWidget *out_vol_lbl;
    GtkWidget *out_mute_btn;
    GtkWidget *out_device_dd;  // gtkDropDown of sinks

    // input/mic section
    GtkWidget *in_vol_slider;
    GtkWidget *in_vol_lbl;
    GtkWidget *in_mute_btn;
    GtkWidget *in_device_dd;  // gtkDropDown of sources

    guint      poll_id;
    bool       updating;  // suppress slider -> wpctl feedback loop
};

// read volume and mute state for a sink/source
static void read_volume(const char *target, double *vol_out, bool *muted_out) {
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl get-volume %s", target);
    char *out = NULL;
    g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
    if (!out) { *vol_out = 0.5; *muted_out = false; return; }
    double v = 0.5;
    sscanf(out, "Volume: %lf", &v);
    *muted_out = strstr(out, "[MUTED]") != NULL;
    *vol_out   = v;
    g_free(out);
}

// list sinks or sources via pactl (returns newline-separated names)
static char **list_devices(bool sources) {
    char *out = NULL;
    const char *cmd = sources
        ? "pactl list short sources | awk '{print $2}'"
        : "pactl list short sinks   | awk '{print $2}'";
    g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
    if (!out) return NULL;
    char **lines = g_strsplit(g_strstrip(out), "\n", -1);
    g_free(out);
    return lines;
}

static int get_default_device_index(char **devices, bool sources) {
    char *out = NULL;
    const char *cmd = sources
        ? "pactl get-default-source"
        : "pactl get-default-sink";
    g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
    if (!out) return 0;
    g_strstrip(out);
    for (int i = 0; devices[i]; i++) {
        if (strcmp(devices[i], out) == 0) {
            g_free(out);
            return i;
        }
    }
    g_free(out);
    return 0;
}

static void populate_device_dropdown(GtkDropDown *dd, bool sources) {
    char **devs = list_devices(sources);
    if (!devs) return;

    GtkStringList *list = gtk_string_list_new(NULL);
    for (int i = 0; devs[i]; i++) {
        // strip the long pipewire name to just the readable part
        const char *name = devs[i];
        const char *last_dot = strrchr(name, '.');
        gtk_string_list_append(list, last_dot ? last_dot + 1 : name);
    }

    int default_idx = get_default_device_index(devs, sources);
    gtk_drop_down_set_model(dd, G_LIST_MODEL(list));
    gtk_drop_down_set_selected(dd, default_idx);

    g_strfreev(devs);
}

static void apply_ui(AudioPanel *p) {
    p->updating = true;

    double out_vol; bool out_muted;
    read_volume("@DEFAULT_AUDIO_SINK@", &out_vol, &out_muted);
    gtk_range_set_value(GTK_RANGE(p->out_vol_slider), out_vol * 100.0);
    char vol_buf[16]; snprintf(vol_buf, sizeof(vol_buf), "%d%%", (int)round(out_vol * 100.0));
    gtk_label_set_text(GTK_LABEL(p->out_vol_lbl), vol_buf);
    if (out_muted) gtk_widget_add_css_class(p->out_mute_btn, "destructive-action");
    else           gtk_widget_remove_css_class(p->out_mute_btn, "destructive-action");

    double in_vol; bool in_muted;
    read_volume("@DEFAULT_AUDIO_SOURCE@", &in_vol, &in_muted);
    gtk_range_set_value(GTK_RANGE(p->in_vol_slider), in_vol * 100.0);
    snprintf(vol_buf, sizeof(vol_buf), "%d%%", (int)round(in_vol * 100.0));
    gtk_label_set_text(GTK_LABEL(p->in_vol_lbl), vol_buf);
    if (in_muted) gtk_widget_add_css_class(p->in_mute_btn, "destructive-action");
    else          gtk_widget_remove_css_class(p->in_mute_btn, "destructive-action");

    p->updating = false;
}

static gboolean poll_audio(gpointer data) {
    AudioPanel *p = data;
    apply_ui(p);
    return G_SOURCE_CONTINUE;
}

static void on_out_vol_changed(GtkRange *r, gpointer data) {
    AudioPanel *p = data;
    if (p->updating) return;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %.2f",
        gtk_range_get_value(r) / 100.0);
    g_spawn_command_line_async(cmd, NULL);
    // update label immediately
    char buf[16]; snprintf(buf, sizeof(buf), "%d%%", (int)gtk_range_get_value(r));
    gtk_label_set_text(GTK_LABEL(p->out_vol_lbl), buf);
}

static void on_in_vol_changed(GtkRange *r, gpointer data) {
    AudioPanel *p = data;
    if (p->updating) return;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SOURCE@ %.2f",
        gtk_range_get_value(r) / 100.0);
    g_spawn_command_line_async(cmd, NULL);
    char buf[16]; snprintf(buf, sizeof(buf), "%d%%", (int)gtk_range_get_value(r));
    gtk_label_set_text(GTK_LABEL(p->in_vol_lbl), buf);
}

static void on_out_mute(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    g_spawn_command_line_async("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle", NULL);
    g_timeout_add(80, (GSourceFunc)apply_ui, data);
}

static void on_in_mute(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    g_spawn_command_line_async("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle", NULL);
    g_timeout_add(80, (GSourceFunc)apply_ui, data);
}

static void on_sink_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    char **devs = list_devices(false);
    if (!devs) return;
    guint sel = gtk_drop_down_get_selected(dd);
    if (devs[sel]) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "pactl set-default-sink '%s'", devs[sel]);
        g_spawn_command_line_async(cmd, NULL);
    }
    g_strfreev(devs);
}

static void on_source_changed(GtkDropDown *dd, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    char **devs = list_devices(true);
    if (!devs) return;
    guint sel = gtk_drop_down_get_selected(dd);
    if (devs[sel]) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "pactl set-default-source '%s'", devs[sel]);
        g_spawn_command_line_async(cmd, NULL);
    }
    g_strfreev(devs);
}

static GtkWidget *make_volume_row(const char *icon_name, GtkWidget **slider_out,
    GtkWidget **lbl_out, GtkWidget **mute_out,
    GCallback slider_cb, GCallback mute_cb, gpointer data)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(row, 14);
    gtk_widget_set_margin_end(row, 14);
    gtk_widget_set_margin_top(row, 6);
    gtk_widget_set_margin_bottom(row, 6);

    GtkWidget *ic = gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
    gtk_box_append(GTK_BOX(row), ic);

    GtkWidget *sl = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 150, 1);
    gtk_scale_set_draw_value(GTK_SCALE(sl), false);
    gtk_scale_add_mark(GTK_SCALE(sl), 100, GTK_POS_BOTTOM, NULL);  // 100% mark
    gtk_widget_set_hexpand(sl, true);
    g_signal_connect(sl, "value-changed", slider_cb, data);
    gtk_box_append(GTK_BOX(row), sl);

    GtkWidget *lbl = gtk_label_new("--");
    gtk_widget_set_size_request(lbl, 38, -1);
    gtk_widget_set_halign(lbl, GTK_ALIGN_END);
    gtk_widget_add_css_class(lbl, "dim-label");
    gtk_box_append(GTK_BOX(row), lbl);

    GtkWidget *mute = gtk_button_new_from_icon_name("microphone-sensitivity-muted-symbolic");
    gtk_widget_add_css_class(mute, "flat");
    gtk_widget_add_css_class(mute, "circular");
    g_signal_connect(mute, "clicked", mute_cb, data);
    gtk_box_append(GTK_BOX(row), mute);

    *slider_out = sl;
    *lbl_out    = lbl;
    *mute_out   = mute;
    return row;
}

AudioPanel *audio_panel_new(void) {
    AudioPanel *p = g_new0(AudioPanel, 1);
    p->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    // section header
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(hdr, 14);
    gtk_widget_set_margin_end(hdr, 14);
    gtk_widget_set_margin_top(hdr, 10);
    gtk_widget_set_margin_bottom(hdr, 4);
    GtkWidget *audio_ic = gtk_image_new_from_icon_name("audio-volume-high-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(audio_ic), 18);
    gtk_box_append(GTK_BOX(hdr), audio_ic);
    GtkWidget *title = gtk_label_new("Audio");
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(hdr), title);
    gtk_box_append(GTK_BOX(p->root), hdr);

    // output device selector
    GtkWidget *out_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(out_row, 14);
    gtk_widget_set_margin_end(out_row, 14);
    gtk_widget_set_margin_bottom(out_row, 4);
    GtkWidget *out_lbl = gtk_label_new("Output");
    gtk_widget_add_css_class(out_lbl, "caption");
    gtk_widget_add_css_class(out_lbl, "dim-label");
    gtk_widget_set_hexpand(out_lbl, true);
    gtk_widget_set_halign(out_lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(out_row), out_lbl);

    p->out_device_dd = gtk_drop_down_new(NULL, NULL);
    gtk_widget_set_size_request(p->out_device_dd, 180, -1);
    g_signal_connect(p->out_device_dd, "notify::selected",
        G_CALLBACK(on_sink_changed), p);
    gtk_box_append(GTK_BOX(out_row), p->out_device_dd);
    gtk_box_append(GTK_BOX(p->root), out_row);

    // output volume row
    GtkWidget *out_vol_row = make_volume_row(
        "audio-volume-high-symbolic",
        &p->out_vol_slider, &p->out_vol_lbl, &p->out_mute_btn,
        G_CALLBACK(on_out_vol_changed), G_CALLBACK(on_out_mute), p);
    gtk_box_append(GTK_BOX(p->root), out_vol_row);

    gtk_box_append(GTK_BOX(p->root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    // input device selector
    GtkWidget *in_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_margin_start(in_row, 14);
    gtk_widget_set_margin_end(in_row, 14);
    gtk_widget_set_margin_top(in_row, 4);
    gtk_widget_set_margin_bottom(in_row, 4);
    GtkWidget *in_lbl = gtk_label_new("Microphone");
    gtk_widget_add_css_class(in_lbl, "caption");
    gtk_widget_add_css_class(in_lbl, "dim-label");
    gtk_widget_set_hexpand(in_lbl, true);
    gtk_widget_set_halign(in_lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(in_row), in_lbl);

    p->in_device_dd = gtk_drop_down_new(NULL, NULL);
    gtk_widget_set_size_request(p->in_device_dd, 180, -1);
    g_signal_connect(p->in_device_dd, "notify::selected",
        G_CALLBACK(on_source_changed), p);
    gtk_box_append(GTK_BOX(in_row), p->in_device_dd);
    gtk_box_append(GTK_BOX(p->root), in_row);

    // mic volume row
    GtkWidget *in_vol_row = make_volume_row(
        "microphone-sensitivity-high-symbolic",
        &p->in_vol_slider, &p->in_vol_lbl, &p->in_mute_btn,
        G_CALLBACK(on_in_vol_changed), G_CALLBACK(on_in_mute), p);
    gtk_box_append(GTK_BOX(p->root), in_vol_row);

    // populate device dropdowns
    populate_device_dropdown(GTK_DROP_DOWN(p->out_device_dd), false);
    populate_device_dropdown(GTK_DROP_DOWN(p->in_device_dd), true);

    // initial state + 5s poll for volume/device updates
    apply_ui(p);
    p->poll_id = g_timeout_add_seconds(5, (GSourceFunc)poll_audio, p);

    return p;
}

GtkWidget *audio_panel_get_widget(AudioPanel *p) { return p->root; }

void audio_panel_free(AudioPanel *p) {
    if (p->poll_id) g_source_remove(p->poll_id);
    g_free(p);
}
