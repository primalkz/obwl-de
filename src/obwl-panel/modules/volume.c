#include "../module.h"
#include "../panel-window.h"
#include "../../common/config.h"
#include "../../common/ipc.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

/* volume from pactl subscribe, no polling. click opens the control center
 * and scroll changes volume without opening anything */

typedef struct {
    GtkWidget *btn;
    GtkWidget *icon;
    GtkWidget *label;
    int        scroll_step;
    double     current_vol;
    bool       muted;

    GSubprocess  *sub_proc;
    GCancellable *cancel;
    GInputStream *sub_out;
    char          sub_buf[256];
} VolumeData;

static void apply_ui(VolumeData *d) {
    int pct = (int)round(d->current_vol * 100.0);

    const char *icon;
    if (d->muted || pct == 0)  icon = "audio-volume-muted-symbolic";
    else if (pct < 34)          icon = "audio-volume-low-symbolic";
    else if (pct < 67)          icon = "audio-volume-medium-symbolic";
    else                        icon = "audio-volume-high-symbolic";
    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon);

    char buf[16];
    if (d->muted) snprintf(buf, sizeof(buf), "Muted");
    else          snprintf(buf, sizeof(buf), "%d%%", pct);
    gtk_label_set_text(GTK_LABEL(d->label), buf);
    gtk_widget_set_visible(d->btn, true);
}

static void on_vol_read_done(GObject *src, GAsyncResult *res, gpointer data) {
    VolumeData *d = data;
    char *out = NULL;
    GError *err = NULL;
    if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, &err)) {
        if (err) g_error_free(err);
        g_free(out);
        return;
    }
    if (!out) return;
    if (!d->cancel) { g_free(out); return; }
    double vol = 0.0;
    sscanf(out, "Volume: %lf", &vol);
    d->muted       = strstr(out, "[MUTED]") != NULL;
    d->current_vol = vol;
    g_free(out);
    apply_ui(d);
}

static void read_volume_async(VolumeData *d) {
    if (!d->cancel || g_cancellable_is_cancelled(d->cancel)) return;
    const char *argv[] = {"wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL};
    GError *err = NULL;
    GSubprocess *p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &err);
    if (err || !p) { if (err) g_error_free(err); return; }
    g_subprocess_communicate_utf8_async(p, NULL, d->cancel, on_vol_read_done, d);
    g_object_unref(p);
}

static void sub_read_next(VolumeData *d);

static void on_sub_data(GObject *src, GAsyncResult *res, gpointer data) {
    VolumeData *d = data;
    GError *err = NULL;
    gssize n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, &err);
    if (n <= 0 || err || !d->cancel) { if (err) g_error_free(err); return; }
    d->sub_buf[n] = '\0';
    // wpctl itself shows up as a client change so only sink and server count
    if (strstr(d->sub_buf, "on sink #") || strstr(d->sub_buf, "on server"))
        read_volume_async(d);
    sub_read_next(d);
}

static void sub_read_next(VolumeData *d) {
    if (!d->cancel || !d->sub_out) return;
    g_input_stream_read_async(d->sub_out,
        d->sub_buf, sizeof(d->sub_buf) - 1,
        G_PRIORITY_DEFAULT_IDLE, d->cancel,
        on_sub_data, d);
}

static void start_subscription(VolumeData *d) {
    const char *argv[] = {"pactl", "subscribe", NULL};
    GError *err = NULL;
    d->cancel   = g_cancellable_new();
    d->sub_proc = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE, &err);
    if (err || !d->sub_proc) { if (err) g_error_free(err); return; }
    d->sub_out = g_subprocess_get_stdout_pipe(d->sub_proc);
    sub_read_next(d);
}

// the control center already has device selector and per-app volume
static void on_btn_clicked(GtkButton *btn, gpointer data) {
    panel_popup_toggle(GTK_WIDGET(btn), "Control", false);
}

static gboolean on_scroll(GtkEventControllerScroll *ctrl,
    double dx, double dy, gpointer data)
{
    (void)dx; (void)ctrl;
    VolumeData *d = data;
    char cmd[128];
    if (dy < 0.0)
        snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%+", d->scroll_step);
    else
        snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%-", d->scroll_step);
    g_spawn_command_line_async(cmd, NULL);
    return GDK_EVENT_STOP;
}

static gboolean volume_do_free(gpointer p) {
    VolumeData *d = p;
    if (d->sub_proc) g_object_unref(d->sub_proc);
    g_free(d);
    return G_SOURCE_REMOVE;
}

static void volume_destroy(GtkWidget *w, gpointer data) {
    (void)w;
    VolumeData *d = data;
    if (!d) return;
    if (d->cancel) {
        g_cancellable_cancel(d->cancel);
        g_object_unref(d->cancel);
        d->cancel = NULL;
    }
    if (d->sub_proc)
        g_subprocess_force_exit(d->sub_proc);
    g_idle_add_full(G_PRIORITY_LOW, volume_do_free, d, NULL);
}

static GtkWidget *volume_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient;

    VolumeData *d = g_new0(VolumeData, 1);
    d->scroll_step = (int)config_int(opts, "scroll_step", 5);

    d->btn = gtk_button_new();
    gtk_widget_add_css_class(d->btn, "panel-volume");
    gtk_widget_add_css_class(d->btn, "flat");
    gtk_widget_set_tooltip_text(d->btn, "Volume (click for audio settings)");

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    d->icon  = gtk_image_new_from_icon_name("audio-volume-medium-symbolic");
    d->label = gtk_label_new("--");
    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_box_append(GTK_BOX(row), d->icon);
    gtk_box_append(GTK_BOX(row), d->label);
    gtk_widget_set_visible(d->label, config_bool(opts, "show_percentage", true));
    gtk_button_set_child(GTK_BUTTON(d->btn), row);

    g_signal_connect(d->btn, "clicked", G_CALLBACK(on_btn_clicked), d);

    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), d);
    gtk_widget_add_controller(d->btn, scroll);

    g_signal_connect(d->btn, "destroy", G_CALLBACK(volume_destroy), d);

    // the read needs the cancellable the subscription makes
    start_subscription(d);
    read_volume_async(d);

    return d->btn;
}

const ObwlModule module_volume = {
    .name  = "volume",
    .build = volume_build,
};
