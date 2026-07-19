#pragma once
#include <gtk/gtk.h>

typedef struct MprisPanel MprisPanel;

MprisPanel *mpris_panel_new(void);
GtkWidget  *mpris_panel_get_widget(MprisPanel *p);
void        mpris_panel_free(MprisPanel *p);
