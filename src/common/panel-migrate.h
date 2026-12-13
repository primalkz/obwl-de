#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline bool panel_str_replace(char **buf, size_t *len,
    size_t off, size_t old_len, const char *rep)
{
    size_t rlen = strlen(rep);
    char *nb = malloc(*len - old_len + rlen + 1);
    if (!nb) return false;
    memcpy(nb, *buf, off);
    memcpy(nb + off, rep, rlen);
    memcpy(nb + off + rlen, *buf + off + old_len, *len - off - old_len + 1);
    free(*buf);
    *buf = nb;
    *len = *len - old_len + rlen;
    return true;
}

// upgrade old panel.toml mac layout and hamburger launcher icon
static inline bool ensure_panel_toml_file(const char *home) {
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/obwl/panel.toml", home);
    FILE *rf = fopen(path, "rb");
    if (!rf) return false;
    fseek(rf, 0, SEEK_END);
    long fsz = ftell(rf);
    if (fsz <= 0 || fsz > 256 * 1024) { fclose(rf); return false; }
    rewind(rf);
    char *buf = malloc((size_t)fsz + 1);
    if (!buf) { fclose(rf); return false; }
    size_t len = fread(buf, 1, (size_t)fsz, rf);
    fclose(rf);
    buf[len] = 0;

    bool changed = false;
    char *mb = strstr(buf, "[modules.menu-button]");
    if (mb) {
        char *nxt = strstr(mb + 1, "\n[");
        char *ic = strstr(mb, "open-menu-symbolic");
        if (ic && (!nxt || ic < nxt))
            changed |= panel_str_replace(&buf, &len, (size_t)(ic - buf),
                strlen("open-menu-symbolic"), "view-app-grid-symbolic");
    }

    char *mac = strstr(buf, "[layout.mac]");
    if (mac) {
        char *nxt = strstr(mac + 1, "\n[");
        size_t slen = nxt ? (size_t)(nxt - mac) : (len - (size_t)(mac - buf));
        char *sec = malloc(slen + 1);
        if (sec) {
            memcpy(sec, mac, slen);
            sec[slen] = 0;
            if (strstr(sec, "quick-settings") && !strstr(sec, "tray")
                    && !strstr(sec, "workspaces")) {
                const char *rep =
                    "[layout.mac]\n"
                    "# top panel: menu + active app name, centered clock, status widgets\n"
                    "start  = [\"menu-button\", \"workspaces\", \"active-app\"]\n"
                    "center = [\"clock\"]\n"
                    "end    = [\"tray\", [\"network\", \"volume\", \"battery\"]]\n";
                changed |= panel_str_replace(&buf, &len, (size_t)(mac - buf), slen, rep);
            }
            free(sec);
        }
    }

    if (changed) {
        FILE *wf = fopen(path, "wb");
        if (wf) { fwrite(buf, 1, len, wf); fclose(wf); }
    }
    free(buf);
    return changed;
}
