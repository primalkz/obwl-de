#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>

/* obwl-session: what a greeter or startx invokes. sets up the env then execs
 * labwc -S obwl-session-children. when labwc exits the child gets SIGTERM
 * and the session unwinds */

static void setenv_safe(const char *k, const char *v) {
    if (setenv(k, v, 1) < 0) {
        perror(k);
    }
}

static void setup_env(void) {
    setenv_safe("XDG_CURRENT_DESKTOP", "obwl:wlroots");
    setenv_safe("XDG_SESSION_TYPE",    "wayland");
    setenv_safe("XDG_SESSION_DESKTOP", "obwl");
    setenv_safe("GDK_BACKEND",         "wayland");
    setenv_safe("QT_QPA_PLATFORM",     "wayland;xcb");
    setenv_safe("QT_WAYLAND_DECORATION", "adwaita");
    setenv_safe("MOZ_ENABLE_WAYLAND",  "1");
    setenv_safe("CLUTTER_BACKEND",     "wayland");
    setenv_safe("SDL_VIDEODRIVER",     "wayland");
    setenv_safe("_JAVA_AWT_WM_NONREPARENTING", "1");

    // gl is the opengl renderer in gtk4 4.14+. override if they want vulkan
    setenv_safe("GSK_RENDERER", "gl");

    // file pickers and screen capture go through a portal
    setenv_safe("GTK_USE_PORTAL", "1");

    const char *cursor_theme = getenv("XCURSOR_THEME");
    if (!cursor_theme || !*cursor_theme)
        setenv_safe("XCURSOR_THEME", "Adwaita");

    const char *cursor_size = getenv("XCURSOR_SIZE");
    if (!cursor_size || !*cursor_size)
        setenv_safe("XCURSOR_SIZE", "24");

    const char *xdg = getenv("XDG_DATA_DIRS");
    if (!xdg || !*xdg) {
        setenv_safe("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    } else if (!strstr(xdg, "/usr/local/share")) {
        char buf[1024];
        snprintf(buf, sizeof(buf), "/usr/local/share:%s", xdg);
        setenv_safe("XDG_DATA_DIRS", buf);
    }
}

static void import_to_dbus_and_systemd(void) {
    // make all the envvars visible to dbus-activated services and systemd --user
    // this is what makes things like portals pick up our WAYLAND_DISPLAY etc
    const char *vars =
        "XDG_CURRENT_DESKTOP XDG_SESSION_TYPE XDG_SESSION_DESKTOP "
        "WAYLAND_DISPLAY GDK_BACKEND QT_QPA_PLATFORM "
        "GSK_RENDERER GTK_USE_PORTAL XCURSOR_THEME XCURSOR_SIZE "
        "MOZ_ENABLE_WAYLAND _JAVA_AWT_WM_NONREPARENTING";

    char cmd[1024];
    snprintf(cmd, sizeof(cmd),
        "dbus-update-activation-environment --systemd %s 2>/dev/null; "
        "systemctl --user import-environment %s 2>/dev/null",
        vars, vars);

    system(cmd);
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    setup_env();

    // wait for the session bus to be available - in some setups it's
    // not ready the instant the greeter hands off to us
    const char *bus = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (!bus || !*bus) {
        // start our own dbus session
        // dbus-run-session will set DBUS_SESSION_BUS_ADDRESS for children
        char *newargv[] = {
            "dbus-run-session",
            "--",
            argv[0],  // restart ourselves inside the bus session
            "inner",
            NULL,
        };
        execvp("dbus-run-session", newargv);
        perror("dbus-run-session");
        return 1;
    }

    import_to_dbus_and_systemd();

    // run first-time config setup if the user has no obwl config yet
    const char *home = getenv("HOME");
    if (home) {
        char marker[512];
        snprintf(marker, sizeof(marker), "%s/.config/obwl/panel.toml", home);
        struct stat st;
        if (stat(marker, &st) != 0) {
            system("obwl-init-config");
        }
    }

    // exec labwc - -S means labwc will SIGTERM our session-children when it exits
    execlp("labwc", "labwc", "-S", "obwl-session-children", NULL);

    // labwc isn't in PATH
    perror("labwc");
    fprintf(stderr, "obwl-session: labwc not found - is it installed?\n");
    return 127;
}
