#include "bluetooth.h"
#include <gio/gio.h>
#include <string.h>

/* bluetooth straight on the org.bluez DBus API so no bluez-libs dep.
 * GetManagedObjects on ObjectManager at / gives every object in one call
 * and we filter by interface after */

#define BLUEZ_BUS       "org.bluez"
#define BLUEZ_ADAPTER1  "org.bluez.Adapter1"
#define BLUEZ_DEVICE1   "org.bluez.Device1"
#define BLUEZ_OBJ_MGMT  "org.freedesktop.DBus.ObjectManager"
#define BLUEZ_PROP_IFACE "org.freedesktop.DBus.Properties"

typedef struct {
    char *path;  // DBus object path, e.g. /org/bluez/hci0/dev_..
    char *name;
    char *address;
    char *icon;
    bool  connected;
    bool  paired;
} BtDevice;

struct BluetoothPanel {
    GtkWidget  *root;
    GtkWidget  *sw;
    GtkWidget  *status_lbl;
    GtkWidget  *dev_list;
    GtkWidget  *reveal;
    GtkWidget  *expand_btn;

    GDBusConnection *bus;
    char        *adapter_path;  // /org/bluez/hci0
    guint        prop_sub;  // subscription id for PropertiesChanged
    bool         powered;
};

static void bt_device_free(gpointer p) {
    BtDevice *d = p;
    g_free(d->path);
    g_free(d->name);
    g_free(d->address);
    g_free(d->icon);
    g_free(d);
}

// extract a string property from a{sv} dict
static char *dict_str(GVariant *dict, const char *key) {
    GVariant *v = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_STRING);
    if (!v) return NULL;
    char *s = g_strdup(g_variant_get_string(v, NULL));
    g_variant_unref(v);
    return s;
}

static bool dict_bool(GVariant *dict, const char *key) {
    GVariant *v = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_BOOLEAN);
    if (!v) return false;
    bool b = g_variant_get_boolean(v);
    g_variant_unref(v);
    return b;
}

static void device_action(BluetoothPanel *p, const char *path, const char *method) {
    if (!p->bus) return;
    g_dbus_connection_call(p->bus,
        BLUEZ_BUS, path, BLUEZ_DEVICE1, method,
        NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 8000, NULL, NULL, NULL);
}

static void on_dev_row_activated(GtkListBox *lb, GtkListBoxRow *row, gpointer data) {
    (void)lb;
    BluetoothPanel *p = data;
    const char *path = g_object_get_data(G_OBJECT(row), "bt-path");
    bool connected    = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "bt-connected"));
    if (!path) return;
    device_action(p, path, connected ? "Disconnect" : "Connect");
}

static GtkWidget *build_device_row(BtDevice *d) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);

    const char *icon = d->icon ? d->icon : "bluetooth-symbolic";
    GtkWidget *ic = gtk_image_new_from_icon_name(icon);
    gtk_image_set_pixel_size(GTK_IMAGE(ic), 16);
    gtk_box_append(GTK_BOX(box), ic);

    GtkWidget *lbl = gtk_label_new(d->name ? d->name : d->address);
    gtk_widget_set_hexpand(lbl, true);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), lbl);

    if (d->connected) {
        GtkWidget *check = gtk_image_new_from_icon_name("emblem-ok-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(check), 14);
        gtk_box_append(GTK_BOX(box), check);
    }

    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_object_set_data_full(G_OBJECT(row), "bt-path", g_strdup(d->path), g_free);
    g_object_set_data(G_OBJECT(row), "bt-connected", GINT_TO_POINTER(d->connected));
    return row;
}

static void populate_device_list(BluetoothPanel *p, GVariant *managed_objects) {
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(p->dev_list)) != NULL)
        gtk_list_box_remove(GTK_LIST_BOX(p->dev_list), child);

    GVariantIter obj_iter;
    g_variant_iter_init(&obj_iter, managed_objects);
    const char *obj_path;
    GVariant *ifaces;
    GPtrArray *devices = g_ptr_array_new_with_free_func(bt_device_free);

    while (g_variant_iter_next(&obj_iter, "{&o@a{sa{sv}}}", &obj_path, &ifaces)) {
        GVariant *dev_iface = g_variant_lookup_value(ifaces, BLUEZ_DEVICE1, NULL);
        if (dev_iface) {
            BtDevice *d = g_new0(BtDevice, 1);
            d->path      = g_strdup(obj_path);
            d->name      = dict_str(dev_iface, "Name");
            d->address   = dict_str(dev_iface, "Address");
            d->icon      = dict_str(dev_iface, "Icon");
            d->connected = dict_bool(dev_iface, "Connected");
            d->paired    = dict_bool(dev_iface, "Paired");
            if (d->paired)
                g_ptr_array_add(devices, d);
            else
                bt_device_free(d);
            g_variant_unref(dev_iface);
        }
        g_variant_unref(ifaces);
    }

    for (guint i = 0; i < devices->len; i++) {
        BtDevice *d = g_ptr_array_index(devices, i);
        if (d->connected)
            gtk_list_box_append(GTK_LIST_BOX(p->dev_list), build_device_row(d));
    }
    for (guint i = 0; i < devices->len; i++) {
        BtDevice *d = g_ptr_array_index(devices, i);
        if (!d->connected)
            gtk_list_box_append(GTK_LIST_BOX(p->dev_list), build_device_row(d));
    }
    g_ptr_array_free(devices, true);
}

static void on_managed_objects_for_devices(GObject *src, GAsyncResult *res, gpointer data) {
    BluetoothPanel *p = data;
    GError *err = NULL;
    GVariant *result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !result) { if (err) g_error_free(err); return; }
    GVariant *objects;
    g_variant_get(result, "(@a{oa{sa{sv}}})", &objects);
    populate_device_list(p, objects);
    g_variant_unref(objects);
    g_variant_unref(result);
}

static void refresh_device_list(BluetoothPanel *p) {
    if (!p->bus || !p->dev_list) return;
    g_dbus_connection_call(p->bus,
        BLUEZ_BUS, "/", BLUEZ_OBJ_MGMT, "GetManagedObjects",
        NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE,
        2000, NULL, on_managed_objects_for_devices, p);
}

static void on_properties_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)signal;
    BluetoothPanel *p = data;

    const char *changed_iface;
    g_variant_get(params, "(&sa{sv}as)", &changed_iface, NULL, NULL);

    if (strcmp(changed_iface, BLUEZ_DEVICE1) == 0)
        refresh_device_list(p);
}

static void on_bt_toggle(GtkSwitch *sw, gboolean state, gpointer data) {
    (void)sw;
    BluetoothPanel *p = data;
    if (!p->bus || !p->adapter_path) return;

    g_dbus_connection_call(p->bus,
        BLUEZ_BUS, p->adapter_path, BLUEZ_PROP_IFACE, "Set",
        g_variant_new("(ssv)", BLUEZ_ADAPTER1, "Powered",
            g_variant_new_boolean(state)),
        NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);

    p->powered = state;
    if (!state) {
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
        if (p->expand_btn) {
            gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn), "pan-end-symbolic");
        }
    }
    // keep list collapsed by default; user expands explicitly with the arrow

    if (state) {
        // start scan when enabling
        g_dbus_connection_call(p->bus,
            BLUEZ_BUS, p->adapter_path, BLUEZ_ADAPTER1, "StartDiscovery",
            NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
        refresh_device_list(p);
    }
}

static void on_expand_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    BluetoothPanel *p = data;
    bool shown = gtk_revealer_get_reveal_child(GTK_REVEALER(p->reveal));
    bool will_show = !shown;
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), will_show);
    if (p->expand_btn) {
        gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn),
            will_show ? "pan-down-symbolic" : "pan-end-symbolic");
    }
    if (will_show) refresh_device_list(p);
}

static void on_managed_objects_for_init(GObject *src, GAsyncResult *res, gpointer data) {
    BluetoothPanel *p = data;
    GError *err = NULL;
    GVariant *result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !result) { if (err) g_error_free(err); return; }

    GVariant *objects;
    g_variant_get(result, "(@a{oa{sa{sv}}})", &objects);

    GVariantIter iter;
    g_variant_iter_init(&iter, objects);
    const char *path;
    GVariant *ifaces;

    while (g_variant_iter_next(&iter, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        GVariant *adapter = g_variant_lookup_value(ifaces, BLUEZ_ADAPTER1, NULL);
        if (adapter && !p->adapter_path) {
            p->adapter_path = g_strdup(path);
            p->powered = dict_bool(adapter, "Powered");
            gtk_switch_set_active(GTK_SWITCH(p->sw), p->powered);
            g_variant_unref(adapter);
        }
        g_variant_unref(ifaces);
        if (p->adapter_path) break;
    }
    g_variant_unref(objects);
    g_variant_unref(result);

    p->prop_sub = g_dbus_connection_signal_subscribe(p->bus,
        BLUEZ_BUS, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_properties_changed, p, NULL);
}

static void init_adapter(BluetoothPanel *p) {
    if (!p->bus) return;
    g_dbus_connection_call(p->bus,
        BLUEZ_BUS, "/", BLUEZ_OBJ_MGMT, "GetManagedObjects",
        NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE,
        2000, NULL, on_managed_objects_for_init, p);
}

BluetoothPanel *bluetooth_panel_new(void) {
    BluetoothPanel *p = g_new0(BluetoothPanel, 1);
    p->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(hdr, 14);
    gtk_widget_set_margin_end(hdr, 14);
    gtk_widget_set_margin_top(hdr, 10);
    gtk_widget_set_margin_bottom(hdr, 10);

    GtkWidget *bt_icon = gtk_image_new_from_icon_name("bluetooth-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(bt_icon), 16);
    gtk_box_append(GTK_BOX(hdr), bt_icon);

    GtkWidget *label_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(label_col, true);
    GtkWidget *title = gtk_label_new("Bluetooth");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(label_col), title);
    p->status_lbl = gtk_label_new("Off");
    gtk_widget_set_halign(p->status_lbl, GTK_ALIGN_START);
    gtk_widget_add_css_class(p->status_lbl, "caption");
    gtk_widget_add_css_class(p->status_lbl, "dim-label");
    gtk_box_append(GTK_BOX(label_col), p->status_lbl);
    gtk_box_append(GTK_BOX(hdr), label_col);

    GtkWidget *expand_btn = gtk_button_new_from_icon_name("pan-end-symbolic");
    gtk_widget_add_css_class(expand_btn, "flat");
    gtk_widget_add_css_class(expand_btn, "circular");
    gtk_widget_set_valign(expand_btn, GTK_ALIGN_CENTER);
    p->expand_btn = expand_btn;
    g_signal_connect(expand_btn, "clicked", G_CALLBACK(on_expand_clicked), p);
    gtk_box_append(GTK_BOX(hdr), expand_btn);

    p->sw = gtk_switch_new();
    gtk_widget_set_valign(p->sw, GTK_ALIGN_CENTER);
    g_signal_connect(p->sw, "state-set", G_CALLBACK(on_bt_toggle), p);
    gtk_box_append(GTK_BOX(hdr), p->sw);
    gtk_box_append(GTK_BOX(p->root), hdr);

    p->reveal = gtk_revealer_new();
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
    gtk_revealer_set_transition_type(GTK_REVEALER(p->reveal),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(p->reveal), 200);

    p->dev_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->dev_list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(p->dev_list, "boxed-list");
    gtk_widget_set_margin_start(p->dev_list, 10);
    gtk_widget_set_margin_end(p->dev_list, 10);
    gtk_widget_set_margin_bottom(p->dev_list, 6);
    g_signal_connect(p->dev_list, "row-activated", G_CALLBACK(on_dev_row_activated), p);
    gtk_revealer_set_child(GTK_REVEALER(p->reveal), p->dev_list);
    gtk_box_append(GTK_BOX(p->root), p->reveal);

    GError *err = NULL;
    p->bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!err) init_adapter(p);
    else g_error_free(err);

    return p;
}

GtkWidget *bluetooth_panel_get_widget(BluetoothPanel *p) { return p->root; }

void bluetooth_panel_collapse(BluetoothPanel *p) {
    if (!p || !p->reveal) return;
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
    if (p->expand_btn) {
        gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn), "pan-end-symbolic");
    }
}

void bluetooth_panel_free(BluetoothPanel *p) {
    if (p->bus) {
        if (p->prop_sub)
            g_dbus_connection_signal_unsubscribe(p->bus, p->prop_sub);
        g_object_unref(p->bus);
    }
    g_free(p->adapter_path);
    g_free(p);
}
