#include "../module.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* workspace indicators via labwc's workspaces.
 * labwc exposes workspaces through the ext-workspace protocol.
 * we subscribe via DBus to org.obwl.WorkspaceWatcher (set up in main.c).
 * buttons let you click to switch workspace. */

typedef struct {
    GtkWidget  *box;
    int         n_workspaces;
    int         active;
    GtkWidget **buttons;
    GtkOrientation orient;
} WorkspacesData;

static void on_ws_clicked(GtkButton *btn, gpointer user_data) {
    (void)user_data;
    const char *ws = g_object_get_data(G_OBJECT(btn), "ws-index");
    int idx = GPOINTER_TO_INT(ws);

    // ask labwc to switch workspace
    char cmd[64];
    snprintf(cmd, sizeof(cmd), "labwc --exit");  // placeholder - real impl uses socket
    // TODO: hook into ext-workspace-v1 client to actually switch
    (void)idx;
}

static void update_active(WorkspacesData *d, int new_active) {
    if (d->active >= 0 && d->active < d->n_workspaces && d->buttons[d->active])
        gtk_widget_remove_css_class(d->buttons[d->active], "active");

    d->active = new_active;

    if (d->active >= 0 && d->active < d->n_workspaces && d->buttons[d->active])
        gtk_widget_add_css_class(d->buttons[d->active], "active");
}

static void on_workspace_signal(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer user_data)
{
    (void)conn; (void)sender; (void)path; (void)iface;
    WorkspacesData *d = user_data;

    if (strcmp(signal, "ActiveChanged") == 0) {
        guint32 idx;
        g_variant_get(params, "(u)", &idx);
        update_active(d, (int)idx);
    }
}

static GtkWidget *workspaces_build(GtkOrientation orient, toml_table_t *opts) {
    (void)opts;

    WorkspacesData *d = g_new0(WorkspacesData, 1);
    d->orient      = orient;
    d->n_workspaces = 4;  // matches rc.xml default
    d->active       = 0;
    d->buttons      = g_new0(GtkWidget *, d->n_workspaces);

    d->box = gtk_box_new(orient, 2);
    gtk_widget_add_css_class(d->box, "panel-workspaces");

    for (int i = 0; i < d->n_workspaces; i++) {
        char label[16];
        snprintf(label, sizeof(label), "%d", i + 1);
        GtkWidget *btn = gtk_button_new_with_label(label);
        gtk_widget_add_css_class(btn, "panel-workspace-button");
        gtk_widget_add_css_class(btn, "flat");
        g_object_set_data(G_OBJECT(btn), "ws-index", GINT_TO_POINTER(i));
        g_signal_connect(btn, "clicked", G_CALLBACK(on_ws_clicked), d);
        gtk_box_append(GTK_BOX(d->box), btn);
        d->buttons[i] = btn;
    }

    update_active(d, 0);

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        g_dbus_connection_signal_subscribe(bus,
            "org.obwl.WorkspaceWatcher",
            "org.obwl.WorkspaceWatcher",
            "ActiveChanged",
            "/org/obwl/WorkspaceWatcher",
            NULL,
            G_DBUS_SIGNAL_FLAGS_NONE,
            on_workspace_signal,
            d, NULL);
    }

    g_object_set_data_full(G_OBJECT(d->box), "ws-data", d, g_free);

    return d->box;
}

const ObwlModule module_workspaces = {
    .name  = "workspaces",
    .build = workspaces_build,
};
