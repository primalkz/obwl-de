#include "../module.h"
#include "../../common/log.h"

/* mac-style "active app name" - shows the focused window title.
 * we listen on the org.obwl.Panel.FocusChanged signal which the
 * window-list module emits, so we share the wlr-foreign-toplevel work. */

static GtkWidget *g_label = NULL;

void obwl_panel_set_focused_title(const char *title);  // called from window-list.c

void obwl_panel_set_focused_title(const char *title) {
    if (g_label)
        gtk_label_set_text(GTK_LABEL(g_label), title ?: "");
}

static GtkWidget *active_app_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient; (void)opts;

    GtkWidget *label = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 40);
    gtk_widget_add_css_class(label, "panel-active-app");

    // keep track of it globally so window-list can update it
    g_label = label;

    return label;
}

static void active_app_destroy(GtkWidget *widget) {
    if (g_label == widget)
        g_label = NULL;
}

const ObwlModule module_active_app = {
    .name    = "active-app",
    .build   = active_app_build,
    .destroy = active_app_destroy,
};
