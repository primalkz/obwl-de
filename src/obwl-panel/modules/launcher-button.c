#include "../module.h"
#include "../panel-window.h"
#include "../../common/ipc.h"

static void on_clicked(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    ipc_call("org.obwl.Launcher",
        "/org/obwl/Launcher",
        "org.obwl.Launcher",
        "Show", NULL);
}

static GtkWidget *launcher_button_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient; (void)opts;

    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-launcher-button");
    gtk_widget_add_css_class(btn, "flat");

    // app grid drawer
    const char *icon_name = "view-app-grid-symbolic";
    GtkWidget *icon = gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 16);
    panel_icon_fit(icon);
    gtk_button_set_child(GTK_BUTTON(btn), icon);

    g_signal_connect(btn, "clicked", G_CALLBACK(on_clicked), NULL);

    return btn;
}

const ObwlModule module_launcher_button = {
    .name  = "launcher-button",
    .build = launcher_button_build,
};
