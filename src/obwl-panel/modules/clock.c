#include "../module.h"
#include "../../common/config.h"

#include <time.h>
#include <string.h>

typedef struct {
    GtkWidget *label;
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

static void clock_destroy(GtkWidget *widget) {
    ClockData *d = g_object_get_data(G_OBJECT(widget), "clock-data");
    if (d) {
        if (d->timer_id)
            g_source_remove(d->timer_id);
        g_free(d);
    }
}

static GtkWidget *clock_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient;

    ClockData *d = g_new0(ClockData, 1);
    snprintf(d->fmt, sizeof(d->fmt), "%s",
        config_str(opts, "format", "%a %b %-d  %H:%M"));

    d->label = gtk_label_new("");
    gtk_widget_add_css_class(d->label, "panel-clock");
    gtk_label_set_selectable(GTK_LABEL(d->label), false);

    // fire right away then every 30 seconds
    // 30s is enough since we only show HH:MM normally
    tick(d);
    d->timer_id = g_timeout_add_seconds(30, tick, d);

    g_object_set_data(G_OBJECT(d->label), "clock-data", d);

    return d->label;
}

const ObwlModule module_clock = {
    .name          = "clock",
    .build         = clock_build,
    .destroy       = clock_destroy,
    .orient_changed = NULL,
};
