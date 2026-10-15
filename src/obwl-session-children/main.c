#include <stdbool.h>
#include <glib.h>
#include <glib-unix.h>
#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>

#include "../common/log.h"
#include "supervise.h"

/* spawns and supervises the daemons then runs XDG autostart. exits on the
 * SIGTERM labwc -S sends when the compositor goes down */

static GMainLoop *g_loop = NULL;

static gboolean run_autostart(gpointer data) {
    (void)data;
    const char *dirs[3];
    char user_dir[512];
    const char *home = getenv("HOME") ?: "/tmp";
    snprintf(user_dir, sizeof(user_dir), "%s/.config/autostart", home);
    dirs[0] = user_dir;
    dirs[1] = "/etc/xdg/autostart";
    dirs[2] = NULL;

    for (int d = 0; dirs[d]; d++) {
        DIR *dp = opendir(dirs[d]);
        if (!dp) continue;

        struct dirent *ent;
        while ((ent = readdir(dp)) != NULL) {
            if (!g_str_has_suffix(ent->d_name, ".desktop")) continue;

            char path[1024];
            snprintf(path, sizeof(path), "%s/%s", dirs[d], ent->d_name);

            GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(path);
            if (!info) continue;

            if (g_desktop_app_info_get_is_hidden(info)
                || g_desktop_app_info_get_nodisplay(info))
            {
                g_object_unref(info);
                continue;
            }

            const char *only = g_desktop_app_info_get_string(info, "OnlyShowIn");
            if (only && strstr(only, "obwl") == NULL
                && strstr(only, "wlroots") == NULL)
            {
                g_object_unref(info);
                continue;
            }

            const char *not_in = g_desktop_app_info_get_string(info, "NotShowIn");
            if (not_in && strstr(not_in, "obwl")) {
                g_object_unref(info);
                continue;
            }

            GError *err = NULL;
            if (!g_app_info_launch(G_APP_INFO(info), NULL, NULL, &err)) {
                log_warn("autostart %s failed: %s",
                    ent->d_name, err ? err->message : "unknown");
                if (err) g_error_free(err);
            } else {
                log_info("autostart: %s", ent->d_name);
            }

            g_object_unref(info);
        }

        closedir(dp);
    }
    return G_SOURCE_REMOVE;
}

// portals need graphical-session.target so the unit lives in the runtime dir
static void session_target(bool up) {
    if (up) {
        char *dir = g_build_filename(g_get_user_runtime_dir(), "systemd", "user", NULL);
        char *unit = g_build_filename(dir, "obwl-session.target", NULL);
        g_mkdir_with_parents(dir, 0755);
        g_file_set_contents(unit,
            "[Unit]\nDescription=obwl session\n"
            "BindsTo=graphical-session.target\n"
            "Wants=graphical-session-pre.target\n"
            "After=graphical-session-pre.target\n", -1, NULL);
        g_free(unit);
        g_free(dir);
        g_spawn_command_line_sync("systemctl --user daemon-reload", NULL, NULL, NULL, NULL);
    }
    g_spawn_command_line_sync(up ? "systemctl --user start obwl-session.target"
                                 : "systemctl --user stop obwl-session.target", NULL, NULL, NULL, NULL);
}

static gboolean on_sigterm(gpointer data) {
    (void)data;
    log_info("SIGTERM received - shutting down");
    g_main_loop_quit(g_loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    obwl_log_init("session-children", LOG_INFO);

    static const ChildSpec children[] = {
        {
            .name    = "wallpaper",
            .argv    = {"obwl-wallpaper", NULL},
            .respawn = true,
        },
        {
            .name    = "panel",
            .argv    = {"obwl-panel", NULL},
            .respawn = true,
        },
        {
            // singleton, panel buttons talk to it over DBus
            .name    = "launcher",
            .argv    = {"obwl-launcher", NULL},
            .respawn = true,
        },
        {
            .name    = "control",
            .argv    = {"obwl-control", NULL},
            .respawn = true,
        },
        {
            .name    = "switcher",
            .argv    = {"obwl-switcher", NULL},
            .respawn = true,
        },
        {
            .name    = "cal",
            .argv    = {"obwl-cal", NULL},
            .respawn = true,
        },
        {
            .name    = "desktop",
            .argv    = {"obwl-desktop", NULL},
            .respawn = true,
        },
        {
            .name    = "notify",
            .argv    = {"obwl-notify", NULL},
            .respawn = true,
        },
        {
            .name    = "osd",
            .argv    = {"obwl-osd", NULL},
            .respawn = true,
        },
        {
            .name    = "idle",
            .argv    = {"obwl-idle", NULL},
            .respawn = true,
        },
        {
            .name    = "polkit",
            .argv    = {"obwl-polkit", NULL},
            .respawn = true,
        },
    };

    g_loop = g_main_loop_new(NULL, false);

    g_unix_signal_add(SIGTERM, on_sigterm, NULL);
    g_unix_signal_add(SIGINT,  on_sigterm, NULL);

    session_target(true);
    log_info("starting DE components");
    supervise_start(children, G_N_ELEMENTS(children));

    g_timeout_add(500, run_autostart, NULL);

    g_main_loop_run(g_loop);

    log_info("shutting down children");
    supervise_stop(3000);
    session_target(false);

    g_main_loop_unref(g_loop);
    return 0;
}
