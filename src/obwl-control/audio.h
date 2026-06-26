#pragma once
#include <gtk/gtk.h>

typedef struct AudioPanel AudioPanel;

AudioPanel *audio_panel_new(void);
GtkWidget  *audio_panel_get_widget(AudioPanel *p);
void        audio_panel_free(AudioPanel *p);
