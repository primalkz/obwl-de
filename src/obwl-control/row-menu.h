#pragma once
#include <gtk/gtk.h>

typedef void (*RowMenuFill)(GtkWidget *box, gpointer data);

// a ⋯ button whose popover is only built the first time it opens
GtkWidget *row_menu_button(RowMenuFill fill, gpointer data, GDestroyNotify free_data);
void       row_menu_info(GtkWidget *box, const char *key, const char *value);
GtkWidget *row_menu_action(GtkWidget *box, const char *label, bool destructive);
