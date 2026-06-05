#include "../module.h"
#include "../../common/config.h"

#include <time.h>
#include <string.h>

// clock module - clicking opens a calendar popover

typedef struct {
    GtkWidget *button;   // outer clickable button
    GtkWidget *label;    // the clock label inside
    char       fmt[128];
    guint      timer_id;
} ClockData;

static gboolean tick(gpointer user_data) {
    ClockData *d = user_data;
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char buf[128];
    strftime(buf, sizeof(buf), d->fmt, tm);
    gtk_label_set_text(GTK_LABEL(d->label), buf);
    return G_SOURCE_CONTINUE;
}

static void clock_destroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    ClockData *d = data;
    if (d && d->timer_id)
        g_source_remove(d->timer_id);
    g_free(d);
}

// build the calendar popover content
static GtkWidget *build_calendar_popover(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(box, 10);
    gtk_widget_set_margin_end(box, 10);
    gtk_widget_set_margin_top(box, 10);
    gtk_widget_set_margin_bottom(box, 10);

    // full date header
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char date_str[64];
    strftime(date_str, sizeof(date_str), "%A, %B %-d  %Y", tm);
    GtkWidget *date_label = gtk_label_new(date_str);
    gtk_widget_add_css_class(date_label, "heading");
    gtk_widget_set_halign(date_label, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(box), date_label);

    // calendar widget
    GtkWidget *cal = gtk_calendar_new();
    gtk_box_append(GTK_BOX(box), cal);

    return box;
}

static GtkWidget *clock_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient;

    ClockData *d = g_new0(ClockData, 1);
    snprintf(d->fmt, sizeof(d->fmt), "%s",
        config_str(opts, "format", "%a %b %-d · %H:%M"));

    // wrap in a MenuButton so clicking opens the calendar popover
    d->button = gtk_menu_button_new();
    gtk_widget_add_css_class(d->button, "panel-clock");
    gtk_widget_add_css_class(d->button, "flat");

    d->label = gtk_label_new("");
    gtk_label_set_selectable(GTK_LABEL(d->label), false);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(d->button), d->label);

    // calendar popover
    GtkPopover *popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_has_arrow(popover, false);
    gtk_popover_set_child(popover, build_calendar_popover());
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(d->button), GTK_WIDGET(popover));

    tick(d);
    d->timer_id = g_timeout_add_seconds(30, tick, d);

    g_signal_connect(d->button, "destroy", G_CALLBACK(clock_destroy), d);

    return d->button;
}

const ObwlModule module_clock = {
    .name  = "clock",
    .build = clock_build,
};
