#include "../module.h"
#include "../../common/ipc.h"

/* just a button. it calls org.obwl.Control.Toggle over DBus so a crash in
 * obwl-control can't take the panel down with it */

static void on_qs_clicked(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    ipc_call("org.obwl.Control", "/org/obwl/Control",
        "org.obwl.Control", "Toggle", NULL);
}

static GtkWidget *quick_settings_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient; (void)opts;

    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-qs-btn");
    gtk_widget_add_css_class(btn, "flat");
    gtk_widget_set_tooltip_text(btn, "Control Center");

    GtkWidget *ic = gtk_image_new_from_icon_name("emblem-system-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
    gtk_button_set_child(GTK_BUTTON(btn), ic);

    g_signal_connect(btn, "clicked", G_CALLBACK(on_qs_clicked), NULL);
    return btn;
}

const ObwlModule module_quick_settings = {
    .name  = "quick-settings",
    .build = quick_settings_build,
};
