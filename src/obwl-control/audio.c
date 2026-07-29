#include "audio.h"
#include <gio/gio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

/* audio via wpctl/pactl instead of the libwireplumber API since wpctl is
 * always present when pipewire runs. device selector, volume, mute, mic */

struct AudioPanel {
    GtkWidget *root;

    GtkWidget *out_vol_slider;
    GtkWidget *out_vol_lbl;
    GtkWidget *out_mute_btn;
    GtkWidget *out_device_dd;

    GtkWidget *in_vol_slider;
    GtkWidget *in_vol_lbl;
    GtkWidget *in_mute_btn;
    GtkWidget *in_device_dd;

    GSubprocess   *subscribe_proc;
    GCancellable  *cancel;
    GInputStream  *stdout_stream;
    char           read_buf[256];

    bool       updating;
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

/* g_spawn_command_line_sync has no shell so parse the tab separated
 * "pactl list short" output directly */
static char **list_devices(bool sources) {
    char *out = NULL;
    const char *cmd = sources ? "pactl list short sources" : "pactl list short sinks";
    g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
    if (!out) return NULL;

    GPtrArray *names = g_ptr_array_new();
    char **lines = g_strsplit(g_strstrip(out), "\n", -1);
    g_free(out);

    for (int i = 0; lines[i] && *lines[i]; i++) {
        char **fields = g_strsplit(lines[i], "\t", 3);
        if (fields[0] && fields[1] && *fields[1])
            g_ptr_array_add(names, g_strdup(fields[1]));
        g_strfreev(fields);
    }
    g_strfreev(lines);
    g_ptr_array_add(names, NULL);
    return (char **)g_ptr_array_free(names, false);
}

static int get_default_device_index(char **devices, bool sources) {
    char *out = NULL;
    const char *cmd = sources ? "pactl get-default-source" : "pactl get-default-sink";
    g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
    if (!out) return 0;
    char *name = g_strstrip(out);
    for (int i = 0; devices[i]; i++) {
        if (strcmp(devices[i], name) == 0) {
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

static void subscribe_read_line(AudioPanel *p);

static void on_subscribe_line(GObject *src, GAsyncResult *res, gpointer data) {
    AudioPanel *p = data;
    GError *err = NULL;
    gssize n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, &err);
    if (n <= 0 || err) {
        if (err) g_error_free(err);
        return;  // stream ended (e.g. pactl exited)
    }

    p->read_buf[n] = '\0';
    if (strstr(p->read_buf, "on sink #") || strstr(p->read_buf, "on source #") || strstr(p->read_buf, "on server"))
        apply_ui(p);

    subscribe_read_line(p);
}

static void subscribe_read_line(AudioPanel *p) {
    g_input_stream_read_async(p->stdout_stream,
        p->read_buf, sizeof(p->read_buf) - 1,
        G_PRIORITY_DEFAULT_IDLE, p->cancel,
        on_subscribe_line, p);
}

static void start_subscribe(AudioPanel *p) {
    GError *err = NULL;
    const char *argv[] = {"pactl", "subscribe", NULL};
    p->cancel          = g_cancellable_new();
    p->subscribe_proc  = g_subprocess_newv(argv,
        G_SUBPROCESS_FLAGS_STDOUT_PIPE, &err);
    if (err || !p->subscribe_proc) {
        if (err) g_error_free(err);
        return;
    }
    p->stdout_stream = g_subprocess_get_stdout_pipe(p->subscribe_proc);
    subscribe_read_line(p);
}

static void on_out_vol_changed(GtkRange *r, gpointer data) {
    AudioPanel *p = data;
    if (p->updating) return;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %.2f",
        gtk_range_get_value(r) / 100.0);
    g_spawn_command_line_async(cmd, NULL);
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

static gboolean apply_ui_once(gpointer data) {
    apply_ui(data);
    return G_SOURCE_REMOVE;
}

static void on_out_mute(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    g_spawn_command_line_async("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle", NULL);
    g_timeout_add(80, apply_ui_once, data);
}

static void on_in_mute(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    g_spawn_command_line_async("wpctl set-mute @DEFAULT_AUDIO_SOURCE@ toggle", NULL);
    g_timeout_add(80, apply_ui_once, data);
}

static void on_sink_changed(GtkDropDown *dd, GParamSpec *param, gpointer data) {
    (void)param;
    AudioPanel *ap = data;
    if (ap->updating) return;
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel == GTK_INVALID_LIST_POSITION) return;
    char **devs = list_devices(false);
    if (!devs) return;
    guint n = (guint)g_strv_length(devs);
    if (sel < n && devs[sel] && devs[sel][0]) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "pactl set-default-sink '%s'", devs[sel]);
        g_spawn_command_line_async(cmd, NULL);
    }
    g_strfreev(devs);
}

static void on_source_changed(GtkDropDown *dd, GParamSpec *param, gpointer data) {
    (void)param;
    AudioPanel *ap = data;
    if (ap->updating) return;
    guint sel = gtk_drop_down_get_selected(dd);
    if (sel == GTK_INVALID_LIST_POSITION) return;
    char **devs = list_devices(true);
    if (!devs) return;
    guint n = (guint)g_strv_length(devs);
    if (sel < n && devs[sel] && devs[sel][0]) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "pactl set-default-source '%s'", devs[sel]);
        g_spawn_command_line_async(cmd, NULL);
    }
    g_strfreev(devs);
}

static GtkWidget *make_volume_row(const char *icon_name, const char *mute_icon,
    GtkWidget **slider_out, GtkWidget **lbl_out, GtkWidget **mute_out,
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

    GtkWidget *mute = gtk_button_new_from_icon_name(mute_icon);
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

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(hdr, 14);
    gtk_widget_set_margin_end(hdr, 14);
    gtk_widget_set_margin_top(hdr, 10);
    gtk_widget_set_margin_bottom(hdr, 4);
    GtkWidget *audio_ic = gtk_image_new_from_icon_name("audio-volume-high-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(audio_ic), 16);
    gtk_box_append(GTK_BOX(hdr), audio_ic);
    GtkWidget *title = gtk_label_new("Audio");
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(hdr), title);
    gtk_box_append(GTK_BOX(p->root), hdr);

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

    GtkWidget *out_vol_row = make_volume_row(
        "audio-volume-high-symbolic", "audio-volume-muted-symbolic",
        &p->out_vol_slider, &p->out_vol_lbl, &p->out_mute_btn,
        G_CALLBACK(on_out_vol_changed), G_CALLBACK(on_out_mute), p);
    gtk_box_append(GTK_BOX(p->root), out_vol_row);

    gtk_box_append(GTK_BOX(p->root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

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

    GtkWidget *in_vol_row = make_volume_row(
        "microphone-sensitivity-high-symbolic", "microphone-sensitivity-muted-symbolic",
        &p->in_vol_slider, &p->in_vol_lbl, &p->in_mute_btn,
        G_CALLBACK(on_in_vol_changed), G_CALLBACK(on_in_mute), p);
    gtk_box_append(GTK_BOX(p->root), in_vol_row);

    p->updating = true;
    populate_device_dropdown(GTK_DROP_DOWN(p->out_device_dd), false);
    populate_device_dropdown(GTK_DROP_DOWN(p->in_device_dd), true);
    p->updating = false;

    // pactl subscribe fires on every change so no poll timer
    apply_ui(p);
    start_subscribe(p);

    return p;
}

GtkWidget *audio_panel_get_widget(AudioPanel *p) { return p->root; }

void audio_panel_free(AudioPanel *p) {
    if (p->cancel) {
        g_cancellable_cancel(p->cancel);
        g_object_unref(p->cancel);
    }
    if (p->subscribe_proc) {
        g_subprocess_force_exit(p->subscribe_proc);
        g_object_unref(p->subscribe_proc);
    }
    g_free(p);
}
