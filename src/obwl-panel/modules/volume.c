#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <math.h>
#include <string.h>

/* volume module - scroll to change, click to open audio popup with
 * a slider and mute button. Uses wpctl (WirePlumber). */

static gboolean poll_volume(gpointer data);  // forward

typedef struct {
    GtkWidget *btn;
    GtkWidget *icon;
    GtkWidget *label;
    GtkWidget *pop_slider;
    GtkWidget *pop_label;
    GtkWidget *mute_btn;
    int        scroll_step;
    guint      timer_id;
    double     current_vol;
    bool       muted;
    bool       updating;  // suppress feedback loop when we set slider from poll
} VolumeData;

static void read_volume(VolumeData *d) {
    char *out = NULL;
    g_spawn_command_line_sync("wpctl get-volume @DEFAULT_AUDIO_SINK@",
        &out, NULL, NULL, NULL);
    if (!out) return;

    double vol = 0.0;
    bool muted = strstr(out, "[MUTED]") != NULL;
    sscanf(out, "Volume: %lf", &vol);
    g_free(out);

    d->current_vol = vol;
    d->muted = muted;
}

static void apply_ui(VolumeData *d) {
    int pct = (int)round(d->current_vol * 100.0);

    const char *icon_name;
    if (d->muted || pct == 0)     icon_name = "audio-volume-muted-symbolic";
    else if (pct < 34)             icon_name = "audio-volume-low-symbolic";
    else if (pct < 67)             icon_name = "audio-volume-medium-symbolic";
    else                           icon_name = "audio-volume-high-symbolic";

    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon_name);

    char buf[16];
    if (d->muted) snprintf(buf, sizeof(buf), "Muted");
    else          snprintf(buf, sizeof(buf), "%d%%", pct);
    gtk_label_set_text(GTK_LABEL(d->label), buf);

    gtk_widget_set_visible(GTK_WIDGET(d->btn), true);

    // sync popover controls if they exist - use flag to avoid feedback loop
    if (d->pop_slider) {
        d->updating = true;
        gtk_range_set_value(GTK_RANGE(d->pop_slider), d->current_vol * 100.0);
        d->updating = false;
    }
    if (d->pop_label)
        gtk_label_set_text(GTK_LABEL(d->pop_label), buf);
    if (d->mute_btn) {
        if (d->muted) gtk_widget_add_css_class(d->mute_btn, "destructive-action");
        else          gtk_widget_remove_css_class(d->mute_btn, "destructive-action");
    }
}

static gboolean poll_volume(gpointer data) {
    VolumeData *d = data;
    read_volume(d);
    apply_ui(d);
    return G_SOURCE_CONTINUE;
}

static void on_pop_slider_changed(GtkRange *r, gpointer data) {
    VolumeData *d = data;
    if (d->updating) return;  // we set this from poll, ignore
    double val = gtk_range_get_value(r);
    char cmd[128];
    snprintf(cmd, sizeof(cmd),
        "wpctl set-volume @DEFAULT_AUDIO_SINK@ %.2f", val / 100.0);
    g_spawn_command_line_async(cmd, NULL);
    d->current_vol = val / 100.0;
    d->muted = false;
    apply_ui(d);
}

static void on_mute_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    VolumeData *d = data;
    g_spawn_command_line_async("wpctl set-mute @DEFAULT_AUDIO_SINK@ toggle", NULL);
    g_timeout_add(120, poll_volume, d);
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
    g_timeout_add(80, poll_volume, d);
    return GDK_EVENT_STOP;
}

static void volume_destroy(GtkWidget *w, gpointer data) {
    (void)w;
    VolumeData *d = data;
    if (d && d->timer_id) g_source_remove(d->timer_id);
    g_free(d);
}

static GtkWidget *volume_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient;

    VolumeData *d = g_new0(VolumeData, 1);
    d->scroll_step = (int)config_int(opts, "scroll_step", 5);

    // outer: MenuButton so clicking opens the audio popover
    d->btn = gtk_menu_button_new();
    gtk_widget_add_css_class(d->btn, "panel-volume");
    gtk_widget_add_css_class(d->btn, "flat");

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    d->icon  = gtk_image_new_from_icon_name("audio-volume-medium-symbolic");
    d->label = gtk_label_new("--");
    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_widget_add_css_class(d->label, "panel-volume-label");
    gtk_box_append(GTK_BOX(row), d->icon);
    gtk_box_append(GTK_BOX(row), d->label);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(d->btn), row);

    // audio popover content
    GtkWidget *pop_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(pop_box, 14);
    gtk_widget_set_margin_end(pop_box, 14);
    gtk_widget_set_margin_top(pop_box, 12);
    gtk_widget_set_margin_bottom(pop_box, 12);
    gtk_widget_set_size_request(pop_box, 240, -1);

    // header row: icon + "Output Volume" + percentage
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *hdr_icon = gtk_image_new_from_icon_name("audio-speakers-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(hdr_icon), 18);
    GtkWidget *hdr_lbl = gtk_label_new("Output Volume");
    gtk_widget_set_hexpand(hdr_lbl, true);
    gtk_widget_set_halign(hdr_lbl, GTK_ALIGN_START);
    gtk_widget_add_css_class(hdr_lbl, "heading");
    d->pop_label = gtk_label_new("--");
    gtk_widget_add_css_class(d->pop_label, "dim-label");
    gtk_box_append(GTK_BOX(hdr), hdr_icon);
    gtk_box_append(GTK_BOX(hdr), hdr_lbl);
    gtk_box_append(GTK_BOX(hdr), d->pop_label);
    gtk_box_append(GTK_BOX(pop_box), hdr);

    // volume slider
    d->pop_slider = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 150, 1);
    gtk_scale_set_draw_value(GTK_SCALE(d->pop_slider), false);
    gtk_widget_set_hexpand(d->pop_slider, true);
    // add a marker at 100% (normal max)
    gtk_scale_add_mark(GTK_SCALE(d->pop_slider), 100, GTK_POS_BOTTOM, NULL);
    g_signal_connect(d->pop_slider, "value-changed",
        G_CALLBACK(on_pop_slider_changed), d);
    gtk_box_append(GTK_BOX(pop_box), d->pop_slider);

    // mute button
    d->mute_btn = gtk_button_new_with_label("Mute");
    gtk_widget_add_css_class(d->mute_btn, "flat");
    gtk_widget_set_halign(d->mute_btn, GTK_ALIGN_CENTER);
    g_signal_connect(d->mute_btn, "clicked", G_CALLBACK(on_mute_clicked), d);
    gtk_box_append(GTK_BOX(pop_box), d->mute_btn);

    GtkPopover *popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_has_arrow(popover, false);
    gtk_popover_set_child(popover, pop_box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(d->btn), GTK_WIDGET(popover));

    // scroll-to-change on the outer button
    GtkEventController *scroll = gtk_event_controller_scroll_new(
        GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), d);
    gtk_widget_add_controller(d->btn, scroll);

    g_signal_connect(d->btn, "destroy", G_CALLBACK(volume_destroy), d);

    read_volume(d);
    apply_ui(d);
    d->timer_id = g_timeout_add_seconds(5, poll_volume, d);

    return d->btn;
}

const ObwlModule module_volume = {
    .name  = "volume",
    .build = volume_build,
};
