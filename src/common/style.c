#include <gtk/gtk.h>
#include <gio/gio.h>
#include <string.h>

#include "style.h"

// adwaita only switches on prefer-dark so mirror the portal scheme into it
static void sync_scheme(GtkSettings *s, GParamSpec *p, gpointer data) {
    (void)p; (void)data;
    GtkInterfaceColorScheme scheme;
    g_object_get(s, "gtk-interface-color-scheme", &scheme, NULL);
    g_object_set(s, "gtk-application-prefer-dark-theme",
        scheme == GTK_INTERFACE_COLOR_SCHEME_DARK, NULL);
}

// the portal can be missing at startup but gsettings is always there
static void sync_gsettings(GSettings *gs, const char *key, gpointer data) {
    (void)key; (void)data;
    char *scheme = g_settings_get_string(gs, "color-scheme");
    bool dark = scheme && strcmp(scheme, "prefer-dark") == 0;
    g_object_set(gtk_settings_get_default(),
        "gtk-application-prefer-dark-theme", dark, NULL);
    g_free(scheme);
}

void obwl_follow_color_scheme(void) {
    GtkSettings *s = gtk_settings_get_default();
    g_signal_connect(s, "notify::gtk-interface-color-scheme",
        G_CALLBACK(sync_scheme), NULL);
    sync_scheme(s, NULL, NULL);

    GSettingsSchema *schema = g_settings_schema_source_lookup(
        g_settings_schema_source_get_default(), "org.gnome.desktop.interface", true);
    if (!schema) return;
    g_settings_schema_unref(schema);

    GSettings *gs = g_settings_new("org.gnome.desktop.interface");
    g_signal_connect(gs, "changed::color-scheme", G_CALLBACK(sync_gsettings), NULL);
    sync_gsettings(gs, NULL, NULL);
    // never unref or the changed signal dies with it
}
