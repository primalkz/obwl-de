#include <gtk/gtk.h>
#include <glib-unix.h>

#include "../common/style.h"
#include "../common/log.h"

// one process for the popups since each gtk process costs about 19 MB

void obwl_cal_start(GtkApplication *app);
void obwl_control_start(GtkApplication *app);
void obwl_osd_start(GtkApplication *app);
void obwl_switcher_start(GtkApplication *app);
void obwl_notify_start(GtkApplication *app);
void obwl_launcher_start(GtkApplication *app);
void obwl_panel_start(GtkApplication *app);
void obwl_idle_start(GtkApplication *app);

static void activate(GtkApplication *app, gpointer data) {
    static bool started = false;
    if (started) return;
    started = true;

    // these took their bus name from their own app id before
    static const char *names[] = {"org.obwl.Control", "org.obwl.Osd", "org.obwl.Launcher", "org.obwl.Notify", "org.obwl.Panel", "org.obwl.Idle"};
    for (guint i = 0; i < G_N_ELEMENTS(names); i++)
        g_bus_own_name(G_BUS_TYPE_SESSION, names[i], G_BUS_NAME_OWNER_FLAGS_NONE,
            NULL, NULL, NULL, NULL, NULL);

    obwl_follow_color_scheme();
    obwl_panel_start(app);
    obwl_idle_start(app);
    obwl_cal_start(app);
    obwl_control_start(app);
    obwl_osd_start(app);
    obwl_switcher_start(app);
    obwl_notify_start(app);
    obwl_launcher_start(app);
}

static gboolean on_sigterm(gpointer app) {
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("shell", LOG_INFO);
    GtkApplication *app = gtk_application_new("org.obwl.Shell", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    g_unix_signal_add(SIGINT, on_sigterm, app);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
