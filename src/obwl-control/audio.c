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

// LC_ALL=C keeps field names untranslated and monitor sources are skipped
static char **list_devices(bool sources, char ***descs) {
    const char *argv[] = {"pactl", "list", sources ? "sources" : "sinks", NULL};
    char **env = g_environ_setenv(g_get_environ(), "LC_ALL", "C", true);
    char *out = NULL;
    g_spawn_sync(NULL, (char **)argv, env, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, &out, NULL, NULL, NULL);
    g_strfreev(env);
    if (!out) return NULL;

    GPtrArray *names = g_ptr_array_new(), *labels = g_ptr_array_new();
    char **lines = g_strsplit(out, "\n", -1);
    const char *name = NULL;
    for (int i = 0; lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        if (g_str_has_prefix(l, "Name: ")) {
            name = l + 6;
        } else if (name && g_str_has_prefix(l, "Description: ")) {
            if (!g_str_has_suffix(name, ".monitor")) {
                g_ptr_array_add(names, g_strdup(name));
                g_ptr_array_add(labels, g_strdup(l + 13));
            }
            name = NULL;
        }
    }
    g_strfreev(lines);
    g_free(out);
    g_ptr_array_add(names, NULL);
    g_ptr_array_add(labels, NULL);
    char **lab = (char **)g_ptr_array_free(labels, false);
    if (descs) *descs = lab;
    else g_strfreev(lab);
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
    char **descs = NULL;
    char **devs = list_devices(sources, &descs);
    if (!devs) return;

    GtkStringList *list = gtk_string_list_new((const char * const *)descs);
    g_strfreev(descs);

    int default_idx = get_default_device_index(devs, sources);
    gtk_drop_down_set_model(dd, G_LIST_MODEL(list));
    gtk_drop_down_set_selected(dd, default_idx);

    g_strfreev(devs);
}

static void set_mute_ui(GtkWidget *btn, bool muted);

static void apply_ui(AudioPanel *p) {
    p->updating = true;

    double out_vol; bool out_muted;
    read_volume("@DEFAULT_AUDIO_SINK@", &out_vol, &out_muted);
    gtk_range_set_value(GTK_RANGE(p->out_vol_slider), out_vol * 100.0);
    char vol_buf[16]; snprintf(vol_buf, sizeof(vol_buf), "%d%%", (int)round(out_vol * 100.0));
    gtk_label_set_text(GTK_LABEL(p->out_vol_lbl), vol_buf);
    set_mute_ui(p->out_mute_btn, out_muted);

    double in_vol; bool in_muted;
    read_volume("@DEFAULT_AUDIO_SOURCE@", &in_vol, &in_muted);
    gtk_range_set_value(GTK_RANGE(p->in_vol_slider), in_vol * 100.0);
    snprintf(vol_buf, sizeof(vol_buf), "%d%%", (int)round(in_vol * 100.0));
    gtk_label_set_text(GTK_LABEL(p->in_vol_lbl), vol_buf);
    set_mute_ui(p->in_mute_btn, in_muted);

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
    char **devs = list_devices(false, NULL);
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
    char **devs = list_devices(true, NULL);
    if (!devs) return;
    guint n = (guint)g_strv_length(devs);
    if (sel < n && devs[sel] && devs[sel][0]) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "pactl set-default-source '%s'", devs[sel]);
        g_spawn_command_line_async(cmd, NULL);
    }
    g_strfreev(devs);
}

// left icon mutes and swaps to its muted glyph like the gnome quick settings
static void set_mute_ui(GtkWidget *btn, bool muted) {
    gtk_button_set_icon_name(GTK_BUTTON(btn), g_object_get_data(G_OBJECT(btn), muted ? "icon-off" : "icon-on"));
}

static void on_picker_toggled(GtkButton *btn, gpointer reveal) {
    bool show = !gtk_revealer_get_reveal_child(reveal);
    gtk_revealer_set_reveal_child(reveal, show);
    gtk_button_set_icon_name(btn, show ? "pan-down-symbolic" : "pan-end-symbolic");
}

static void make_controls(const char *icon_name, const char *mute_icon,
    GtkWidget **slider_out, GtkWidget **lbl_out, GtkWidget **mute_out,
    GCallback slider_cb, GCallback mute_cb, gpointer data)
{
    GtkWidget *mute = gtk_button_new_from_icon_name(icon_name);
    gtk_widget_add_css_class(mute, "flat");
    gtk_widget_add_css_class(mute, "circular");
    gtk_widget_set_valign(mute, GTK_ALIGN_CENTER);
    g_object_set_data_full(G_OBJECT(mute), "icon-on", g_strdup(icon_name), g_free);
    g_object_set_data_full(G_OBJECT(mute), "icon-off", g_strdup(mute_icon), g_free);
    g_signal_connect(mute, "clicked", mute_cb, data);

    GtkWidget *sl = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 150, 1);
    gtk_scale_set_draw_value(GTK_SCALE(sl), false);
    gtk_widget_set_hexpand(sl, true);
    g_signal_connect(sl, "value-changed", slider_cb, data);

    GtkWidget *lbl = gtk_label_new("--");
    gtk_widget_set_size_request(lbl, 38, -1);
    gtk_label_set_xalign(GTK_LABEL(lbl), 1);
    gtk_widget_add_css_class(lbl, "dim-label");

    *slider_out = sl;
    *lbl_out    = lbl;
    *mute_out   = mute;
}

// icon column then slider then percent then the device picker
static GtkWidget *pack_row(GtkWidget *mute, GtkWidget *sl, GtkWidget *lbl, GtkWidget *picker) {
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    // 5 + half a 34px button centers the icon on the wifi icon column
    gtk_widget_set_margin_start(row, 5);
    gtk_widget_set_margin_end(row, 8);
    gtk_widget_set_margin_top(row, 4);
    gtk_widget_set_margin_bottom(row, 4);
    gtk_box_append(GTK_BOX(row), mute);
    gtk_box_append(GTK_BOX(row), sl);
    gtk_box_append(GTK_BOX(row), lbl);

    GtkWidget *reveal = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(reveal), GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_widget_set_margin_start(picker, 45);
    gtk_widget_set_margin_end(picker, 14);
    gtk_widget_set_margin_bottom(picker, 6);
    gtk_revealer_set_child(GTK_REVEALER(reveal), picker);

    GtkWidget *more = gtk_button_new_from_icon_name("pan-end-symbolic");
    gtk_widget_add_css_class(more, "flat");
    gtk_widget_add_css_class(more, "circular");
    gtk_widget_set_valign(more, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(more, "Choose device");
    g_signal_connect(more, "clicked", G_CALLBACK(on_picker_toggled), reveal);
    gtk_box_append(GTK_BOX(row), more);

    GtkWidget *col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(col), row);
    gtk_box_append(GTK_BOX(col), reveal);
    return col;
}

AudioPanel *audio_panel_new(void) {
    AudioPanel *p = g_new0(AudioPanel, 1);

    p->out_device_dd = gtk_drop_down_new(NULL, NULL);
    g_signal_connect(p->out_device_dd, "notify::selected", G_CALLBACK(on_sink_changed), p);
    make_controls("audio-volume-high-symbolic", "audio-volume-muted-symbolic",
        &p->out_vol_slider, &p->out_vol_lbl, &p->out_mute_btn,
        G_CALLBACK(on_out_vol_changed), G_CALLBACK(on_out_mute), p);

    p->in_device_dd = gtk_drop_down_new(NULL, NULL);
    g_signal_connect(p->in_device_dd, "notify::selected", G_CALLBACK(on_source_changed), p);
    make_controls("microphone-sensitivity-high-symbolic", "microphone-sensitivity-muted-symbolic",
        &p->in_vol_slider, &p->in_vol_lbl, &p->in_mute_btn,
        G_CALLBACK(on_in_vol_changed), G_CALLBACK(on_in_mute), p);

    p->updating = true;
    populate_device_dropdown(GTK_DROP_DOWN(p->out_device_dd), false);
    populate_device_dropdown(GTK_DROP_DOWN(p->in_device_dd), true);
    p->updating = false;

    // pactl subscribe fires on every change so no poll timer
    apply_ui(p);
    start_subscribe(p);

    return p;
}

GtkWidget *audio_panel_get_widget(AudioPanel *p) {
    if (!p->root) {
        p->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_box_append(GTK_BOX(p->root), pack_row(p->out_mute_btn, p->out_vol_slider, p->out_vol_lbl, p->out_device_dd));
        gtk_box_append(GTK_BOX(p->root), pack_row(p->in_mute_btn, p->in_vol_slider, p->in_vol_lbl, p->in_device_dd));
    }
    return p->root;
}

void audio_panel_controls(AudioPanel *p, bool input, AudioControls *c) {
    *c = input ? (AudioControls){p->in_mute_btn, p->in_vol_slider, p->in_vol_lbl, p->in_device_dd}
               : (AudioControls){p->out_mute_btn, p->out_vol_slider, p->out_vol_lbl, p->out_device_dd};
}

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
