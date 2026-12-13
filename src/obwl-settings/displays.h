#pragma once
#include <stdbool.h>
#include <gtk/gtk.h>

typedef struct {
    char  *name;
    char  *desc;
    bool   enabled;
    double scale;
    int    x, y;
    int    cur_w, cur_h, cur_refresh;
    guint  cur_mode;
    GtkStringList *modes;  // deduped WxH strings
} DispOutput;

GPtrArray *disp_query(void);
void disp_outputs_free(GPtrArray *outputs);

bool disp_apply(const char *name, int w, int h, double scale, int enabled,
                bool set_pos, int x, int y);
