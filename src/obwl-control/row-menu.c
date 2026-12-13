#include "row-menu.h"

static void build(GtkMenuButton *mb, gpointer data) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_size_request(box, 220, -1);
    ((RowMenuFill)g_object_get_data(G_OBJECT(mb), "fill"))(box, data);
    GtkWidget *pop = gtk_popover_new();
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), false);
    gtk_popover_set_child(GTK_POPOVER(pop), box);
    gtk_menu_button_set_popover(mb, pop);
}

GtkWidget *row_menu_button(RowMenuFill fill, gpointer data, GDestroyNotify free_data) {
    GtkWidget *mb = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), "view-more-symbolic");
    gtk_widget_add_css_class(mb, "flat");
    gtk_widget_set_valign(mb, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(mb), "fill", fill);
    g_object_set_data_full(G_OBJECT(mb), "fill-data", data, free_data);
    gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(mb), build, data, NULL);
    return mb;
}

void row_menu_info(GtkWidget *box, const char *key, const char *value) {
    if (!value) return;
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_start(row, 8);
    gtk_widget_set_margin_end(row, 8);
    gtk_widget_set_margin_top(row, 4);
    gtk_widget_set_margin_bottom(row, 4);
    GtkWidget *k = gtk_label_new(key);
    gtk_widget_add_css_class(k, "dim-label");
    gtk_widget_set_hexpand(k, true);
    gtk_label_set_xalign(GTK_LABEL(k), 0);
    GtkWidget *v = gtk_label_new(value);
    gtk_box_append(GTK_BOX(row), k);
    gtk_box_append(GTK_BOX(row), v);
    gtk_box_append(GTK_BOX(box), row);
}

static void on_action(GtkButton *b, gpointer data) {
    gtk_popover_popdown(GTK_POPOVER(gtk_widget_get_ancestor(GTK_WIDGET(b), GTK_TYPE_POPOVER)));
}

GtkWidget *row_menu_action(GtkWidget *box, const char *label, bool destructive) {
    // separator before the first action so details and actions read as two groups
    if (!g_object_get_data(G_OBJECT(box), "has-actions")) {
        gtk_box_append(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
        g_object_set_data(G_OBJECT(box), "has-actions", GINT_TO_POINTER(1));
    }
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(b, "row-menu-item");
    if (destructive) gtk_widget_add_css_class(b, "danger");
    gtk_label_set_xalign(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(b))), 0);
    g_signal_connect(b, "clicked", G_CALLBACK(on_action), NULL);
    gtk_box_append(GTK_BOX(box), b);
    return b;
}
