#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline bool rc_splice(char **buf, size_t *len,
    size_t off, size_t cut, const char *ins, size_t ilen)
{
    char *nb = malloc(*len - cut + ilen + 1);
    if (!nb) return false;
    memcpy(nb, *buf, off);
    memcpy(nb + off, ins, ilen);
    memcpy(nb + off + ilen, *buf + off + cut, *len - off - cut + 1);
    free(*buf);
    *buf = nb;
    *len = *len - cut + ilen;
    return true;
}

// insert missing W-1..0 and W-S-1..0 binds and silence labwc's workspace osd
static inline bool ensure_ws_keybinds_file(const char *home) {
    char path[512];
    snprintf(path, sizeof(path), "%s/.config/labwc/rc.xml", home);
    FILE *rf = fopen(path, "rb");
    if (!rf) return false;
    fseek(rf, 0, SEEK_END);
    long fsz = ftell(rf);
    if (fsz <= 0 || fsz > 1024 * 1024) { fclose(rf); return false; }
    rewind(rf);
    char *buf = malloc((size_t)fsz + 1);
    if (!buf) { fclose(rf); return false; }
    size_t nr = fread(buf, 1, (size_t)fsz, rf);
    fclose(rf);
    buf[nr] = 0;

    bool changed = false;
    char *pt = strstr(buf, "<popupTime>");
    char *pte = pt ? strstr(pt, "</popupTime>") : NULL;
    if (pt && pte) {
        size_t off = (size_t)(pt + 11 - buf);
        size_t cut = (size_t)(pte - (pt + 11));
        if (cut != 1 || buf[off] != '0')
            changed |= rc_splice(&buf, &nr, off, cut, "0", 1);
    } else {
        char *dt = strstr(buf, "</desktops>");
        if (dt) {
            size_t pos = (size_t)(dt - buf);
            while (pos > 0 && buf[pos - 1] == ' ') pos--;
            const char *s = "    <popupTime>0</popupTime>\n";
            changed |= rc_splice(&buf, &nr, pos, 0, s, strlen(s));
        } else if ((dt = strstr(buf, "</labwc_config>"))) {
            const char *s = "  <desktops>\n    <popupTime>0</popupTime>\n  </desktops>\n";
            changed |= rc_splice(&buf, &nr, (size_t)(dt - buf), 0, s, strlen(s));
        }
    }

    char *kb = strstr(buf, "</keyboard>");
    if (kb) {
        char ins[4096] = "";
        size_t len = 0;
        static const char * const act[] = {"GoToDesktop", "SendToDesktop"};
        static const char * const pre[] = {"W-", "W-S-"};
        for (int a = 0; a < 2; a++) {
            for (int i = 1; i <= 10; i++) {
                char k[16], dq[48], sq[48];
                snprintf(k, sizeof(k), "%s%d", pre[a], i % 10);
                snprintf(dq, sizeof(dq), "key=\"%s\"", k);
                snprintf(sq, sizeof(sq), "key='%s'", k);
                if (!strstr(buf, dq) && !strstr(buf, sq) && len < sizeof(ins))
                    len += (size_t)snprintf(ins + len, sizeof(ins) - len,
                        "    <keybind key=\"%s\">\n"
                        "      <action name=\"%s\" to=\"%d\" />\n"
                        "    </keybind>\n", k, act[a], i);
            }
        }
        if (len > 0 && len < sizeof(ins)) {
            size_t pos = (size_t)(kb - buf);
            while (pos > 0 && buf[pos - 1] == ' ') pos--;
            changed |= rc_splice(&buf, &nr, pos, 0, ins, len);
        }
    }

    if (changed) {
        FILE *wf = fopen(path, "wb");
        if (wf) { fwrite(buf, 1, nr, wf); fclose(wf); }
    }
    free(buf);
    return changed;
}
