#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <stdbool.h>
#include "../common/ws-keybinds.h"
#include "../common/panel-migrate.h"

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

static char *str_replace_block(const char *src, const char *keybind, const char *action) {
    const char *k = strstr(src, keybind);
    if (!k) return NULL;
    const char *end = strstr(k, "</keybind>");
    const char *act = strstr(k, action);
    if (!end || !act || act > end) return NULL;
    const char *rep = "<action name=\"Execute\"><command>obwl-switcher-toggle</command></action>";
    size_t pre = act - src, alen = strlen(action), rlen = strlen(rep), tail = strlen(act + alen);
    char *out = malloc(pre + rlen + tail + 1);
    if (!out) return NULL;
    memcpy(out, src, pre);
    memcpy(out + pre, rep, rlen);
    memcpy(out + pre + rlen, act + alen, tail + 1);
    return out;
}

static char *read_small_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz <= 0 || sz > 262144) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    buf[sz] = '\0';
    return buf;
}

static void ensure_switcher_keybind(const char *home) {
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    char *buf = read_small_file(path);
    if (!buf) return;
    if (strstr(buf, "obwl-switcher-toggle")) { free(buf); return; }

    char *out = NULL;
    if (strstr(buf, "<keybind key=\"A-Tab\">")) {
        char *a = str_replace_block(buf, "<keybind key=\"A-Tab\">", "<action name=\"NextWindow\" />");
        if (!a) a = str_replace_block(buf, "<keybind key=\"A-Tab\">", "<action name=\"NextWindow\"/>");
        if (a) {
            char *b = str_replace_block(a, "<keybind key=\"A-S-Tab\">", "<action name=\"PreviousWindow\" />");
            if (!b) b = str_replace_block(a, "<keybind key=\"A-S-Tab\">", "<action name=\"PreviousWindow\"/>");
            out = b ? b : a;
            if (b) free(a);
        }
    } else {
        char *kb = strstr(buf, "</keyboard>");
        if (kb) {
            const char *ins =
                "    <keybind key=\"A-Tab\">\n"
                "      <action name=\"Execute\"><command>obwl-switcher-toggle</command></action>\n"
                "    </keybind>\n"
                "    <keybind key=\"A-S-Tab\">\n"
                "      <action name=\"Execute\"><command>obwl-switcher-toggle</command></action>\n"
                "    </keybind>\n  ";
            size_t pre = kb - buf, ilen = strlen(ins), tail = strlen(kb);
            out = malloc(pre + ilen + tail + 1);
            if (out) {
                memcpy(out, buf, pre);
                memcpy(out + pre, ins, ilen);
                memcpy(out + pre + ilen, kb, tail + 1);
            }
        }
    }
    free(buf);
    if (!out) return;
    FILE *wf = fopen(path, "wb");
    if (wf) { fwrite(out, 1, strlen(out), wf); fclose(wf); }
    free(out);
}

static void ensure_panel_css(const char *home) {
    char dst[512];
    snprintf(dst, sizeof(dst), "%s/.config/obwl/panel.css", home);
    char *buf = read_small_file(dst);
    if (!buf) return;

    bool stale = strstr(buf, ".taskbar-dot") || !strstr(buf, "panel-taskbar-btn.running")
        || !strstr(buf, "window.panel popover.background") || strstr(buf, "box-shadow: 0 8px 28px");
    free(buf);
    if (!stale) return;

    const char *env_dir = getenv("OBWL_DATA_DIR");
    char env_src[512] = "";
    if (env_dir && *env_dir) snprintf(env_src, sizeof(env_src), "%s/obwl/panel.css", env_dir);
    const char *srcs[] = {
        env_src[0] ? env_src : NULL,
        "/usr/local/share/obwl/default-config/obwl/panel.css",
        "/usr/share/obwl/default-config/obwl/panel.css",
    };
    FILE *in = NULL;
    for (int i = 0; i < 3 && !in; i++)
        if (srcs[i]) in = fopen(srcs[i], "rb");
    if (!in) return;

    FILE *out = fopen(dst, "wb");
    if (out) {
        char cp[4096];
        size_t n;
        while ((n = fread(cp, 1, sizeof(cp), in)) > 0) fwrite(cp, 1, n, out);
        fclose(out);
    }
    fclose(in);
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
        ensure_switcher_keybind(home);
        ensure_ws_keybinds_file(home);
        ensure_panel_toml_file(home);
        ensure_panel_css(home);
    }

    // exec labwc - -S means labwc will SIGTERM our session-children when it exits
    execlp("labwc", "labwc", "-S", "obwl-session-children", NULL);

    // labwc isn't in PATH
    perror("labwc");
    fprintf(stderr, "obwl-session: labwc not found - is it installed?\n");
    return 127;
}
