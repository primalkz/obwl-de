#pragma once
#include <gtk/gtk.h>

typedef struct AudioPanel AudioPanel;
typedef struct { GtkWidget *mute, *slider, *percent, *device; } AudioControls;

AudioPanel *audio_panel_new(void);
GtkWidget  *audio_panel_get_widget(AudioPanel *p);
void        audio_panel_controls(AudioPanel *p, bool input, AudioControls *c);
void        audio_panel_free(AudioPanel *p);
