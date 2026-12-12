#include <gtk/gtk.h>
#include <gio/gio.h>
#include <string.h>

#include "style.h"

// the portal can be missing at startup but gsettings is always there
static void sync_gsettings(GSettings *gs, const char *key, gpointer data) {
    (void)key; (void)data;
    char *scheme = g_settings_get_string(gs, "color-scheme");
    bool dark = scheme && strcmp(scheme, "prefer-dark") == 0;
#if GTK_CHECK_VERSION(4, 20, 0)
    GtkInterfaceColorScheme cs = GTK_INTERFACE_COLOR_SCHEME_DEFAULT;
    if (dark)
        cs = GTK_INTERFACE_COLOR_SCHEME_DARK;
    else if (scheme && strcmp(scheme, "prefer-light") == 0)
        cs = GTK_INTERFACE_COLOR_SCHEME_LIGHT;
    g_object_set(gtk_settings_get_default(),
        "gtk-interface-color-scheme", cs, NULL);
#endif
    // themes with gtk-dark.css ignore gtk-interface-color-scheme in gtk 4.20+
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    g_object_set(gtk_settings_get_default(),
        "gtk-application-prefer-dark-theme", dark, NULL);
    G_GNUC_END_IGNORE_DEPRECATIONS
    g_free(scheme);
}

void obwl_follow_color_scheme(void) {
    GSettingsSchema *schema = g_settings_schema_source_lookup(
        g_settings_schema_source_get_default(), "org.gnome.desktop.interface", true);
    if (!schema) return;
    g_settings_schema_unref(schema);

    GSettings *gs = g_settings_new("org.gnome.desktop.interface");
    g_signal_connect(gs, "changed::color-scheme", G_CALLBACK(sync_gsettings), NULL);
    sync_gsettings(gs, NULL, NULL);
    // never unref or the changed signal dies with it
}
