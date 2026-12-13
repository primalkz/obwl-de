#include "bluetooth.h"
#include "row-menu.h"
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
    guint        obj_sub;  // devices found or lost while scanning
    guint        refresh_id;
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

typedef struct { BluetoothPanel *p; char *path; } PairCtx;

// trusted so it reconnects on its own next time like every other desktop does
static void on_paired(GObject *src, GAsyncResult *res, gpointer data) {
    PairCtx *c = data;
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (r) {
        g_variant_unref(r);
        g_dbus_connection_call(c->p->bus, BLUEZ_BUS, c->path, BLUEZ_PROP_IFACE, "Set",
            g_variant_new("(ssv)", BLUEZ_DEVICE1, "Trusted", g_variant_new_boolean(true)),
            NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
        device_action(c->p, c->path, "Connect");
    } else {
        gtk_label_set_text(GTK_LABEL(c->p->status_lbl), "Pairing failed");
        g_error_free(err);
    }
    g_free(c->path);
    g_free(c);
}

static void on_dev_row_activated(GtkListBox *lb, GtkListBoxRow *row, gpointer data) {
    (void)lb;
    BluetoothPanel *p = data;
    const char *path = g_object_get_data(G_OBJECT(row), "bt-path");
    bool connected    = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "bt-connected"));
    if (!path || !p->bus) return;
    if (!g_object_get_data(G_OBJECT(row), "bt-paired")) {
        // shortcut: no pin agent so only just-works devices pair
        PairCtx *c = g_new0(PairCtx, 1);
        c->p = p;
        c->path = g_strdup(path);
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "Pairing…");
        g_dbus_connection_call(p->bus, BLUEZ_BUS, path, BLUEZ_DEVICE1, "Pair",
            NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 30000, NULL, on_paired, c);
        return;
    }
    device_action(p, path, connected ? "Disconnect" : "Connect");
}

typedef struct { BluetoothPanel *p; char *path; char *address; bool connected; bool paired; } BtMenu;

static void bt_menu_free(gpointer data) {
    BtMenu *m = data;
    g_free(m->path);
    g_free(m->address);
    g_free(m);
}

static void on_bt_toggle_conn(GtkButton *b, gpointer data) {
    BtMenu *m = data;
    device_action(m->p, m->path, m->connected ? "Disconnect" : "Connect");
}

static void on_bt_forget(GtkButton *b, gpointer data) {
    BtMenu *m = data;
    if (!m->p->bus || !m->p->adapter_path) return;
    g_dbus_connection_call(m->p->bus, BLUEZ_BUS, m->p->adapter_path, "org.bluez.Adapter1",
        "RemoveDevice", g_variant_new("(o)", m->path), NULL, G_DBUS_CALL_FLAGS_NONE, 8000,
        NULL, NULL, NULL);
}

static void fill_bt_menu(GtkWidget *box, gpointer data) {
    BtMenu *m = data;
    row_menu_info(box, "Address", m->address);
    row_menu_info(box, "Status", m->connected ? "Connected" : m->paired ? "Paired" : "Not paired");
    g_signal_connect(row_menu_action(box, m->connected ? "Disconnect" : "Connect", false),
        "clicked", G_CALLBACK(on_bt_toggle_conn), m);
    if (m->paired)
        g_signal_connect(row_menu_action(box, "Forget", true), "clicked", G_CALLBACK(on_bt_forget), m);
}

static GtkWidget *build_device_row(BluetoothPanel *p, BtDevice *d) {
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

    BtMenu *m = g_new0(BtMenu, 1);
    *m = (BtMenu){p, g_strdup(d->path), g_strdup(d->address), d->connected, d->paired};
    gtk_box_append(GTK_BOX(box), row_menu_button(fill_bt_menu, m, bt_menu_free));

    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_object_set_data_full(G_OBJECT(row), "bt-path", g_strdup(d->path), g_free);
    g_object_set_data(G_OBJECT(row), "bt-connected", GINT_TO_POINTER(d->connected));
    g_object_set_data(G_OBJECT(row), "bt-paired", GINT_TO_POINTER(d->paired));
    return row;
}

// mirrors the wifi row with the connected device name or on or off
static void set_status(BluetoothPanel *p, const char *connected) {
    gtk_label_set_text(GTK_LABEL(p->status_lbl), !p->powered ? "Off" : connected ? connected : "On");
}

static void list_header(BluetoothPanel *p, const char *text) {
    GtkWidget *row = gtk_list_box_row_new();
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), false);
    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), false);
    GtkWidget *lbl = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0);
    gtk_widget_add_css_class(lbl, "caption");
    gtk_widget_add_css_class(lbl, "dim-label");
    gtk_widget_set_margin_start(lbl, 12);
    gtk_widget_set_margin_top(lbl, 8);
    gtk_widget_set_margin_bottom(lbl, 4);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), lbl);
    gtk_list_box_append(GTK_LIST_BOX(p->dev_list), row);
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
            // unnamed nearby devices are beacons and phones that wont pair anyway
            if (d->paired || d->name)
                g_ptr_array_add(devices, d);
            else
                bt_device_free(d);
            g_variant_unref(dev_iface);
        }
        g_variant_unref(ifaces);
    }

    // connected first then paired then nearby
    const char *connected = NULL;
    for (int pass = 0; pass < 3; pass++) {
        bool header = false;
        for (guint i = 0; i < devices->len; i++) {
            BtDevice *d = g_ptr_array_index(devices, i);
            if (pass == 0 ? !d->connected : pass == 1 ? d->connected || !d->paired : d->paired) continue;
            if (pass == 2 && !header) {
                list_header(p, "Nearby");
                header = true;
            }
            gtk_list_box_append(GTK_LIST_BOX(p->dev_list), build_device_row(p, d));
            if (pass == 0 && !connected) connected = d->name;
        }
    }
    gtk_widget_set_visible(p->dev_list, devices->len > 0);
    set_status(p, connected);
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

static gboolean refresh_now(gpointer data) {
    BluetoothPanel *p = data;
    p->refresh_id = 0;
    refresh_device_list(p);
    return G_SOURCE_REMOVE;
}

// a scan finds devices in bursts so batch them into one rebuild
static void refresh_soon(BluetoothPanel *p) {
    if (!p->refresh_id) p->refresh_id = g_timeout_add(300, refresh_now, p);
}

static void set_scanning(BluetoothPanel *p, bool on) {
    if (!p->bus || !p->adapter_path || !p->powered) return;
    g_dbus_connection_call(p->bus, BLUEZ_BUS, p->adapter_path, BLUEZ_ADAPTER1,
        on ? "StartDiscovery" : "StopDiscovery", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
}

static void on_properties_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)signal;
    BluetoothPanel *p = data;

    const char *changed_iface;
    GVariant *changed;
    g_variant_get(params, "(&s@a{sv}as)", &changed_iface, &changed, NULL);
    // rssi ticks fast while scanning so only redraw what the list shows
    static const char *keys[] = {"Connected", "Paired", "Name", "Alias", "Icon"};
    bool shown = false;
    for (guint i = 0; i < G_N_ELEMENTS(keys) && !shown; i++) {
        GVariant *v = g_variant_lookup_value(changed, keys[i], NULL);
        shown = v != NULL;
        if (v) g_variant_unref(v);
    }
    g_variant_unref(changed);
    if (strcmp(changed_iface, BLUEZ_DEVICE1) == 0 && shown)
        refresh_soon(p);
}

static void on_objects_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    refresh_soon(data);
}

static gboolean on_bt_toggle(GtkSwitch *sw, gboolean state, gpointer data) {
    (void)sw;
    BluetoothPanel *p = data;
    if (!p->bus || !p->adapter_path) return false;

    g_dbus_connection_call(p->bus,
        BLUEZ_BUS, p->adapter_path, BLUEZ_PROP_IFACE, "Set",
        g_variant_new("(ssv)", BLUEZ_ADAPTER1, "Powered",
            g_variant_new_boolean(state)),
        NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);

    p->powered = state;
    set_status(p, NULL);
    if (p->reveal) {
        if (!state) {
            gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
            if (p->expand_btn)
                gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn), "pan-end-symbolic");
        }
    } else {
        set_scanning(p, state);
        if (!state) gtk_widget_set_visible(p->dev_list, false);
    }

    if (state) refresh_device_list(p);
    return false;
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
    // scanning drains battery so it only runs while the list is open
    set_scanning(p, will_show);
}

static void bt_set_unavailable(BluetoothPanel *p) {
    gtk_label_set_text(GTK_LABEL(p->status_lbl), "Unavailable");
    gtk_widget_set_sensitive(p->sw, false);
    if (p->expand_btn) gtk_widget_set_sensitive(p->expand_btn, false);
}

static void on_managed_objects_for_init(GObject *src, GAsyncResult *res, gpointer data) {
    BluetoothPanel *p = data;
    GError *err = NULL;
    GVariant *result = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &err);
    if (err || !result) {
        if (err) g_error_free(err);
        bt_set_unavailable(p);
        return;
    }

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
            refresh_device_list(p);
            if (!p->reveal && p->powered) set_scanning(p, true);
            g_variant_unref(adapter);
        }
        g_variant_unref(ifaces);
        if (p->adapter_path) break;
    }
    g_variant_unref(objects);
    g_variant_unref(result);
    if (!p->adapter_path)
        bt_set_unavailable(p);

    p->prop_sub = g_dbus_connection_signal_subscribe(p->bus,
        BLUEZ_BUS, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_properties_changed, p, NULL);
    p->obj_sub = g_dbus_connection_signal_subscribe(p->bus,
        BLUEZ_BUS, BLUEZ_OBJ_MGMT, NULL, "/", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
        on_objects_changed, p, NULL);
}

static void init_adapter(BluetoothPanel *p) {
    if (!p->bus) return;
    g_dbus_connection_call(p->bus,
        BLUEZ_BUS, "/", BLUEZ_OBJ_MGMT, "GetManagedObjects",
        NULL, G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE,
        2000, NULL, on_managed_objects_for_init, p);
}

static BluetoothPanel *bluetooth_panel_create(bool flat) {
    BluetoothPanel *p = g_new0(BluetoothPanel, 1);
    p->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(hdr, flat ? 16 : 14);
    gtk_widget_set_margin_end(hdr, flat ? 16 : 14);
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

    if (!flat) {
        GtkWidget *expand_btn = gtk_button_new_from_icon_name("pan-end-symbolic");
        gtk_widget_add_css_class(expand_btn, "flat");
        gtk_widget_add_css_class(expand_btn, "circular");
        gtk_widget_set_valign(expand_btn, GTK_ALIGN_CENTER);
        p->expand_btn = expand_btn;
        g_signal_connect(expand_btn, "clicked", G_CALLBACK(on_expand_clicked), p);
        gtk_box_append(GTK_BOX(hdr), expand_btn);
    }

    p->sw = gtk_switch_new();
    gtk_widget_set_valign(p->sw, GTK_ALIGN_CENTER);
    g_signal_connect(p->sw, "state-set", G_CALLBACK(on_bt_toggle), p);
    gtk_box_append(GTK_BOX(hdr), p->sw);

    p->dev_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->dev_list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(p->dev_list, "boxed-list");
    gtk_widget_set_visible(p->dev_list, false);
    g_signal_connect(p->dev_list, "row-activated", G_CALLBACK(on_dev_row_activated), p);

    if (flat) {
        GtkWidget *hdr_card = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(hdr_card), GTK_SELECTION_NONE);
        gtk_widget_add_css_class(hdr_card, "boxed-list");
        gtk_list_box_append(GTK_LIST_BOX(hdr_card), hdr);
        gtk_box_append(GTK_BOX(p->root), hdr_card);

        GtkWidget *sec = gtk_label_new("Devices");
        gtk_widget_add_css_class(sec, "heading");
        gtk_widget_set_halign(sec, GTK_ALIGN_START);
        gtk_widget_set_margin_top(sec, 16);
        gtk_widget_set_margin_bottom(sec, 4);
        gtk_box_append(GTK_BOX(p->root), sec);
        gtk_box_append(GTK_BOX(p->root), p->dev_list);
    } else {
        gtk_box_append(GTK_BOX(p->root), hdr);
        p->reveal = gtk_revealer_new();
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
        gtk_revealer_set_transition_type(GTK_REVEALER(p->reveal),
            GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
        gtk_revealer_set_transition_duration(GTK_REVEALER(p->reveal), 200);

        gtk_widget_set_margin_start(p->dev_list, 10);
        gtk_widget_set_margin_end(p->dev_list, 10);
        gtk_widget_set_margin_bottom(p->dev_list, 6);
        // nearby devices can run long so scroll like the wifi list
        GtkWidget *dev_scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(dev_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(dev_scroll), 280);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(dev_scroll), true);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(dev_scroll), p->dev_list);
        gtk_revealer_set_child(GTK_REVEALER(p->reveal), dev_scroll);
        gtk_box_append(GTK_BOX(p->root), p->reveal);
    }

    GError *err = NULL;
    p->bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &err);
    if (!err) init_adapter(p);
    else {
        g_error_free(err);
        bt_set_unavailable(p);
    }

    return p;
}

BluetoothPanel *bluetooth_panel_new(void) { return bluetooth_panel_create(false); }
BluetoothPanel *bluetooth_panel_new_flat(void) { return bluetooth_panel_create(true); }

GtkWidget *bluetooth_panel_get_widget(BluetoothPanel *p) { return p->root; }

void bluetooth_panel_collapse(BluetoothPanel *p) {
    if (!p || !p->reveal) return;
    if (gtk_revealer_get_reveal_child(GTK_REVEALER(p->reveal))) set_scanning(p, false);
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
    if (p->expand_btn) {
        gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn), "pan-end-symbolic");
    }
}

void bluetooth_panel_expand(BluetoothPanel *p) {
    if (p && p->reveal && !gtk_revealer_get_reveal_child(GTK_REVEALER(p->reveal)))
        on_expand_clicked(NULL, p);
}

void bluetooth_panel_free(BluetoothPanel *p) {
    if (p->bus) {
        if (p->prop_sub)
            g_dbus_connection_signal_unsubscribe(p->bus, p->prop_sub);
        if (p->obj_sub)
            g_dbus_connection_signal_unsubscribe(p->bus, p->obj_sub);
        set_scanning(p, false);
        g_object_unref(p->bus);
    }
    if (p->refresh_id) g_source_remove(p->refresh_id);
    g_free(p->adapter_path);
    g_free(p);
}
