#ifndef DESKTOP_MENU_H
#define DESKTOP_MENU_H

#include <gtk/gtk.h>
#include <gio/gio.h>

typedef struct {
    GtkApplication *app;
    GtkWindow      *win;
    GtkWidget      *root;
    GtkWidget      *flow;
    GtkWidget      *scroll;
    GList          *items;
    GFileMonitor   *monitor;
    char           *dir;
    GtkCssProvider *css;
} DesktopState;

void desktop_menu_init(DesktopState *desk);
void desktop_menu_show(DesktopState *desk, double x, double y);
void desktop_menu_reveal_icons(GtkWidget *widget);
void desktop_menu_unparent_later(GtkWidget *pop);
void desktop_menu_cleanup(DesktopState *desk);

#endif

