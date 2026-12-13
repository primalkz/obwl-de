#pragma once

#include <gtk/gtk.h>
#include <NetworkManager.h>

typedef struct WifiPanel WifiPanel;

WifiPanel  *wifi_panel_new(void);
WifiPanel  *wifi_panel_new_flat(void);
GtkWidget  *wifi_panel_get_widget(WifiPanel *p);
void        wifi_panel_collapse(WifiPanel *p);
void        wifi_panel_expand(WifiPanel *p);
void        wifi_panel_free(WifiPanel *p);
