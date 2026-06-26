#include "wifi.h"

#include <NetworkManager.h>
#include <string.h>
#include <math.h>

/* wifi section of the control center.
 * uses libnm (the official NM GObject library) instead of shelling out
 * to nmcli — async, no subprocess overhead, proper signal-based updates.
 *
 * architecture: NMClient is shared (one per process). we get the wifi
 * device, enumerate access points, and watch for changes via GObject signals. */

typedef struct {
    char    *ssid;
    char    *bssid;
    guint8   strength;  // 0-100
    bool     secured;
    bool     active;
    NMAccessPoint *ap;  // unowned reference
} ApEntry;

struct WifiPanel {
    GtkWidget  *root;  // outer column box returned to caller
    GtkWidget  *toggle_row;  // row: icon + label + switch
    GtkWidget  *sw;  // gtkSwitch for enable/disable
    GtkWidget  *status_lbl;  // "Connected" / "Not connected" etc
    GtkWidget  *ap_list;  // gtkListBox of access points
    GtkWidget  *reveal;  // gtkRevealer wrapping ap_list
    GtkWidget  *scan_btn;  // "Scan" button

    NMClient       *client;
    NMDeviceWifi   *device;
    gulong          ap_added_id;
    gulong          ap_removed_id;
    gulong          active_ap_id;
    gulong          state_id;
};

// signal strength -> icon name
static const char *strength_icon(guint8 s) {
    if (s > 80) return "network-wireless-signal-excellent-symbolic";
    if (s > 55) return "network-wireless-signal-good-symbolic";
    if (s > 30) return "network-wireless-signal-ok-symbolic";
    return "network-wireless-signal-weak-symbolic";
}

static void ap_entry_free(gpointer p) { g_free(((ApEntry *)p)->ssid); g_free(p); }

static GBytes *ap_get_ssid_bytes(NMAccessPoint *ap) {
    return nm_access_point_get_ssid(ap);
}

static char *ap_ssid_string(NMAccessPoint *ap) {
    GBytes *b = ap_get_ssid_bytes(ap);
    if (!b) return g_strdup("(hidden)");
    return nm_utils_ssid_to_utf8(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
}

static bool ap_is_secured(NMAccessPoint *ap) {
    NM80211ApSecurityFlags wpa = nm_access_point_get_wpa_flags(ap);
    NM80211ApSecurityFlags rsn = nm_access_point_get_rsn_flags(ap);
    NM80211ApFlags flags = nm_access_point_get_flags(ap);
    return (wpa != NM_802_11_AP_SEC_NONE) ||
           (rsn != NM_802_11_AP_SEC_NONE) ||
           (flags & NM_802_11_AP_FLAGS_PRIVACY);
}

static void on_ap_clicked(GtkListBox *lb, GtkListBoxRow *row, gpointer data) {
    (void)lb;
    WifiPanel *p = data;
    if (!p->device || !p->client) return;

    NMAccessPoint *ap = g_object_get_data(G_OBJECT(row), "ap");
    if (!ap) return;

    // if this is already the active AP, disconnect
    NMAccessPoint *active = nm_device_wifi_get_active_access_point(p->device);
    if (active == ap) {
        nm_device_disconnect_async(NM_DEVICE(p->device), NULL, NULL, NULL);
        return;
    }

    // connect — pass NULL for connection so NM creates or reuses one
    const char *ap_path = nm_object_get_path(NM_OBJECT(ap));
    nm_client_add_and_activate_connection_async(
        p->client, NULL, NM_DEVICE(p->device), ap_path,
        NULL, NULL, NULL);
}

static GtkWidget *build_ap_row(NMAccessPoint *ap, bool is_active) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);

    // signal strength icon
    guint8 strength = nm_access_point_get_strength(ap);
    GtkWidget *sig = gtk_image_new_from_icon_name(strength_icon(strength));
    gtk_image_set_pixel_size(GTK_IMAGE(sig), 16);
    gtk_box_append(GTK_BOX(box), sig);

    // ssid label
    char *ssid = ap_ssid_string(ap);
    GtkWidget *lbl = gtk_label_new(ssid);
    g_free(ssid);
    gtk_widget_set_hexpand(lbl, true);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), lbl);

    // lock icon if secured
    if (ap_is_secured(ap)) {
        GtkWidget *lock = gtk_image_new_from_icon_name("network-wireless-encrypted-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(lock), 14);
        gtk_widget_add_css_class(lock, "dim-label");
        gtk_box_append(GTK_BOX(box), lock);
    }

    // checkmark if connected
    if (is_active) {
        GtkWidget *check = gtk_image_new_from_icon_name("emblem-ok-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(check), 14);
        gtk_box_append(GTK_BOX(box), check);
    }

    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
    g_object_set_data(G_OBJECT(row), "ap", ap);
    return row;
}

static int ap_entry_compare(gconstpointer a, gconstpointer b) {
    const ApEntry *ea = *(const ApEntry **)a;
    const ApEntry *eb = *(const ApEntry **)b;
    if (ea->active != eb->active) return ea->active ? -1 : 1;
    return (int)eb->strength - (int)ea->strength;
}

static void refresh_ap_list(WifiPanel *p) {
    if (!p->device || !p->ap_list) return;

    // clear
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(p->ap_list)) != NULL)
        gtk_list_box_remove(GTK_LIST_BOX(p->ap_list), child);

    const GPtrArray *aps = nm_device_wifi_get_access_points(p->device);
    NMAccessPoint *active_ap = nm_device_wifi_get_active_access_point(p->device);

    // collect, deduplicate by SSID, sort by strength
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GPtrArray *entries = g_ptr_array_new_with_free_func(ap_entry_free);

    for (guint i = 0; i < aps->len; i++) {
        NMAccessPoint *ap = g_ptr_array_index(aps, i);
        char *ssid = ap_ssid_string(ap);

        // skip hidden or already shown
        if (strcmp(ssid, "(hidden)") == 0 || g_hash_table_contains(seen, ssid)) {
            g_free(ssid);
            continue;
        }
        g_hash_table_add(seen, g_strdup(ssid));

        ApEntry *e = g_new0(ApEntry, 1);
        e->ssid     = ssid;
        e->strength = nm_access_point_get_strength(ap);
        e->secured  = ap_is_secured(ap);
        e->active   = (ap == active_ap);
        e->ap       = ap;
        g_ptr_array_add(entries, e);
    }
    g_hash_table_destroy(seen);

    // sort: active first, then by strength desc
    g_ptr_array_sort(entries, (GCompareFunc)ap_entry_compare);

    for (guint i = 0; i < entries->len; i++) {
        ApEntry *e = g_ptr_array_index(entries, i);
        GtkWidget *row = build_ap_row(e->ap, e->active);
        gtk_list_box_append(GTK_LIST_BOX(p->ap_list), row);
    }

    g_ptr_array_free(entries, true);
}

static void update_status(WifiPanel *p) {
    if (!p->device) {
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "No adapter");
        return;
    }
    NMDeviceState state = nm_device_get_state(NM_DEVICE(p->device));
    NMAccessPoint *active = nm_device_wifi_get_active_access_point(p->device);

    if (state == NM_DEVICE_STATE_ACTIVATED && active) {
        char *ssid = ap_ssid_string(active);
        gtk_label_set_text(GTK_LABEL(p->status_lbl), ssid);
        g_free(ssid);
    } else if (state == NM_DEVICE_STATE_DISCONNECTED) {
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "Not connected");
    } else {
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "Connecting...");
    }
}

static void on_device_state_changed(NMDevice *dev, guint new_state,
    guint old_state, guint reason, gpointer data)
{
    (void)old_state; (void)reason; (void)new_state; (void)dev;
    WifiPanel *p = data;
    update_status(p);
    refresh_ap_list(p);
}

static void on_ap_added(NMDeviceWifi *dev, NMAccessPoint *ap, gpointer data) {
    (void)dev; (void)ap;
    refresh_ap_list(data);
}

static void on_ap_removed(NMDeviceWifi *dev, NMAccessPoint *ap, gpointer data) {
    (void)dev; (void)ap;
    refresh_ap_list(data);
}

static void on_active_ap_changed(GObject *obj, GParamSpec *p, gpointer data) {
    (void)obj; (void)p;
    WifiPanel *wp = data;
    update_status(wp);
    refresh_ap_list(wp);
}

static void on_wifi_toggle(GtkSwitch *sw, gboolean state, gpointer data) {
    WifiPanel *p = data;
    (void)sw;
    if (state) {
        // enable wifi radio
        if (p->device) {
            nm_device_wifi_request_scan_async(p->device, NULL, NULL, NULL);
        }
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), true);
    } else {
        // turn off wifi
        if (p->client)
            nm_client_wireless_set_enabled(p->client, false);
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
    }
}

static void on_toggle_expanded(GtkButton *btn, gpointer data) {
    (void)btn;
    WifiPanel *p = data;
    bool shown = gtk_revealer_get_reveal_child(GTK_REVEALER(p->reveal));
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), !shown);
    if (!shown && p->device) {
        // trigger a scan when opening
        nm_device_wifi_request_scan_async(p->device, NULL, NULL, NULL);
    }
}

static void on_client_ready(GObject *src, GAsyncResult *res, gpointer data) {
    WifiPanel *p = data;
    GError *err = NULL;
    p->client = nm_client_new_finish(res, &err);
    if (err) { g_error_free(err); return; }

    // find first wifi device
    const GPtrArray *devs = nm_client_get_devices(p->client);
    for (guint i = 0; i < devs->len && !p->device; i++) {
        NMDevice *d = g_ptr_array_index(devs, i);
        if (NM_IS_DEVICE_WIFI(d))
            p->device = NM_DEVICE_WIFI(d);
    }

    if (!p->device) return;

    // initial state
    bool wifi_enabled = nm_client_wireless_get_enabled(p->client);
    gtk_switch_set_active(GTK_SWITCH(p->sw), wifi_enabled);
    update_status(p);

    // signals for live updates
    p->ap_added_id   = g_signal_connect(p->device, "access-point-added",
        G_CALLBACK(on_ap_added), p);
    p->ap_removed_id = g_signal_connect(p->device, "access-point-removed",
        G_CALLBACK(on_ap_removed), p);
    p->active_ap_id  = g_signal_connect(p->device,
        "notify::" NM_DEVICE_WIFI_ACTIVE_ACCESS_POINT,
        G_CALLBACK(on_active_ap_changed), p);
    p->state_id      = g_signal_connect(p->device, "state-changed",
        G_CALLBACK(on_device_state_changed), p);
}

WifiPanel *wifi_panel_new(void) {
    WifiPanel *p = g_new0(WifiPanel, 1);

    // outer column
    p->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    // toggle row: wifi icon | "Wi-Fi" | status | expand button | switch
    p->toggle_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(p->toggle_row, 14);
    gtk_widget_set_margin_end(p->toggle_row, 14);
    gtk_widget_set_margin_top(p->toggle_row, 10);
    gtk_widget_set_margin_bottom(p->toggle_row, 10);

    GtkWidget *wifi_icon = gtk_image_new_from_icon_name("network-wireless-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(wifi_icon), 18);
    gtk_box_append(GTK_BOX(p->toggle_row), wifi_icon);

    GtkWidget *label_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(label_col, true);
    GtkWidget *title = gtk_label_new("Wi-Fi");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(label_col), title);
    p->status_lbl = gtk_label_new("Loading...");
    gtk_widget_set_halign(p->status_lbl, GTK_ALIGN_START);
    gtk_widget_add_css_class(p->status_lbl, "caption");
    gtk_widget_add_css_class(p->status_lbl, "dim-label");
    gtk_box_append(GTK_BOX(label_col), p->status_lbl);
    gtk_box_append(GTK_BOX(p->toggle_row), label_col);

    // expand button
    GtkWidget *expand_btn = gtk_button_new_from_icon_name("pan-end-symbolic");
    gtk_widget_add_css_class(expand_btn, "flat");
    gtk_widget_add_css_class(expand_btn, "circular");
    g_signal_connect(expand_btn, "clicked", G_CALLBACK(on_toggle_expanded), p);
    gtk_box_append(GTK_BOX(p->toggle_row), expand_btn);

    // on/off switch
    p->sw = gtk_switch_new();
    gtk_widget_set_valign(p->sw, GTK_ALIGN_CENTER);
    g_signal_connect(p->sw, "state-set", G_CALLBACK(on_wifi_toggle), p);
    gtk_box_append(GTK_BOX(p->toggle_row), p->sw);

    gtk_box_append(GTK_BOX(p->root), p->toggle_row);

    // ap list inside a revealer for smooth expand animation
    p->reveal = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(p->reveal),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(p->reveal), 200);

    GtkWidget *list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    p->ap_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->ap_list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(p->ap_list, "boxed-list");
    gtk_widget_set_margin_start(p->ap_list, 10);
    gtk_widget_set_margin_end(p->ap_list, 10);
    gtk_widget_set_margin_bottom(p->ap_list, 6);
    g_signal_connect(p->ap_list, "row-activated", G_CALLBACK(on_ap_clicked), p);
    gtk_box_append(GTK_BOX(list_box), p->ap_list);
    gtk_revealer_set_child(GTK_REVEALER(p->reveal), list_box);
    gtk_box_append(GTK_BOX(p->root), p->reveal);

    // start NM client async - doesn't block the UI
    nm_client_new_async(NULL, on_client_ready, p);

    return p;
}

GtkWidget *wifi_panel_get_widget(WifiPanel *p) { return p->root; }

void wifi_panel_free(WifiPanel *p) {
    if (p->device) {
        if (p->ap_added_id)   g_signal_handler_disconnect(p->device, p->ap_added_id);
        if (p->ap_removed_id) g_signal_handler_disconnect(p->device, p->ap_removed_id);
        if (p->active_ap_id)  g_signal_handler_disconnect(p->device, p->active_ap_id);
        if (p->state_id)      g_signal_handler_disconnect(p->device, p->state_id);
    }
    if (p->client) g_object_unref(p->client);
    g_free(p);
}
