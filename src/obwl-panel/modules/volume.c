#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <math.h>

// forward declare so on_scroll can reference it before the definition
static gboolean poll_volume(gpointer data);

/* volume via PipeWire/WirePlumber DBus interface (org.freedesktop.ReserveAudioDevice
 * isn't it - we use wireplumber's MPRIS-adjacent control surface).
 *
 * for simplicity we shell out to wpctl to get/set volume.
 * this is the same thing most tiling WM bars do and it works great. */

typedef struct {
    GtkWidget *icon;
    GtkWidget *label;
    GtkWidget *box;
    int        scroll_step;
    guint      timer_id;
} VolumeData;

static void update_volume(VolumeData *d) {
    // wpctl get-volume - fast, no daemon overhead
    GError *err = NULL;
    char *out = NULL;
    int status = 0;
    g_spawn_command_line_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@",
        &out, NULL, &status, &err);

    if (err || status != 0) {
        // pipewire not running or wpctl not found
        gtk_widget_set_visible(d->box, false);
        if (err) g_error_free(err);
        g_free(out);
        return;
    }

    // wpctl outputs like "Volume: 0.75" or "Volume: 0.75 [MUTED]"
    gtk_widget_set_visible(d->box, true);
    double vol = 0.0;
    bool muted = false;
    sscanf(out, "Volume: %lf", &vol);
    muted = (strstr(out, "[MUTED]") != NULL);
    g_free(out);

    int pct = (int)round(vol * 100.0);

    const char *icon;
    if (muted || pct == 0) {
        icon = "audio-volume-muted-symbolic";
    } else if (pct < 33) {
        icon = "audio-volume-low-symbolic";
    } else if (pct < 66) {
        icon = "audio-volume-medium-symbolic";
    } else {
        icon = "audio-volume-high-symbolic";
    }

    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon);

    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", pct);
    gtk_label_set_text(GTK_LABEL(d->label), buf);

    if (muted)
        gtk_widget_add_css_class(d->box, "muted");
    else
        gtk_widget_remove_css_class(d->box, "muted");
}

static void volume_destroy(GtkWidget *widget) {
    VolumeData *d = g_object_get_data(G_OBJECT(widget), "vol-data");
    if (d && d->timer_id)
        g_source_remove(d->timer_id);
}

static gboolean on_scroll(GtkEventControllerScroll *ctrl,
    double dx, double dy, gpointer user_data)
{
    (void)dx;
    VolumeData *d = user_data;

    // scroll up = volume up, down = volume down
    char cmd[128];
    if (dy < 0.0) {
        snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%+", d->scroll_step);
    } else {
        snprintf(cmd, sizeof(cmd), "wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%-", d->scroll_step);
    }

    g_spawn_command_line_async(cmd, NULL);

    // update immediately instead of waiting for the poll timer
    g_timeout_add(100, poll_volume, d);

    return GDK_EVENT_STOP;
}

static gboolean poll_volume(gpointer data) {
    update_volume(data);
    return G_SOURCE_CONTINUE;
}

static GtkWidget *volume_build(GtkOrientation orient, toml_table_t *opts) {
    VolumeData *d = g_new0(VolumeData, 1);
    d->scroll_step = (int)config_int(opts, "scroll_step", 5);

    d->box   = gtk_box_new(orient, 2);
    d->icon  = gtk_image_new_from_icon_name("audio-volume-medium-symbolic");
    d->label = gtk_label_new("--");

    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_box_append(GTK_BOX(d->box), d->icon);
    gtk_box_append(GTK_BOX(d->box), d->label);
    gtk_widget_add_css_class(d->box, "panel-volume");

    // scroll to change volume
    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), d);
    gtk_widget_add_controller(d->box, scroll);

    g_object_set_data(G_OBJECT(d->box), "vol-data", d);

    update_volume(d);
    d->timer_id = g_timeout_add_seconds(5, poll_volume, d);

    return d->box;
}

const ObwlModule module_volume = {
    .name    = "volume",
    .build   = volume_build,
    .destroy = volume_destroy,
};
