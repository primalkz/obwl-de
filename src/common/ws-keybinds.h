#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// insert missing W-1..0 and W-S-1..0 workspace binds into rc.xml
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

    char *kb = strstr(buf, "</keyboard>");
    if (!kb) { free(buf); return false; }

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
    bool changed = false;
    if (len > 0 && len < sizeof(ins)) {
        size_t pos = (size_t)(kb - buf);
        while (pos > 0 && buf[pos - 1] == ' ') pos--;
        FILE *wf = fopen(path, "wb");
        if (wf) {
            fwrite(buf, 1, pos, wf);
            fwrite(ins, 1, len, wf);
            fwrite(buf + pos, 1, nr - pos, wf);
            fclose(wf);
            changed = true;
        }
    }
    free(buf);
    return changed;
}
