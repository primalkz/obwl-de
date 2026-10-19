#pragma once
#include <gtk/gtk.h>

typedef struct BluetoothPanel BluetoothPanel;

BluetoothPanel *bluetooth_panel_new(void);
GtkWidget      *bluetooth_panel_get_widget(BluetoothPanel *p);
void            bluetooth_panel_collapse(BluetoothPanel *p);
void            bluetooth_panel_expand(BluetoothPanel *p);
void            bluetooth_panel_free(BluetoothPanel *p);
