#include "../module.h"
#include "../../common/config.h"
#include "../../common/ipc.h"
#include "../../common/log.h"

#include <string.h>

static void on_menu_clicked(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    // toggle the launcher - same as Super-Space
    ipc_call("org.obwl.Launcher",
        "/org/obwl/Launcher",
        "org.obwl.Launcher",
        "Toggle", NULL);
}

static GtkWidget *menu_button_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient;

    // view-app-grid-symbolic is in Adwaita and most modern themes
    // user can override with icon = "something-else" in panel.toml
    const char *icon_name = config_str(opts, "icon", "view-app-grid-symbolic");

    GtkWidget *btn = gtk_button_new();
    gtk_widget_add_css_class(btn, "panel-menu-button");
    gtk_widget_add_css_class(btn, "flat");

    GtkWidget *icon = gtk_image_new_from_icon_name(icon_name);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 18);
    gtk_button_set_child(GTK_BUTTON(btn), icon);

    g_signal_connect(btn, "clicked", G_CALLBACK(on_menu_clicked), NULL);

    return btn;
}

const ObwlModule module_menu_button = {
    .name  = "menu-button",
    .build = menu_button_build,
};
