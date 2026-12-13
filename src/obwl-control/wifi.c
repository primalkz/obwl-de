#include "wifi.h"
#include "row-menu.h"

#include <NetworkManager.h>
#include <string.h>
#include <math.h>

/* wifi via libnm rather than nmcli so no subprocess overhead. one NMClient
 * per process, APs enumerated and watched through GObject signals */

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
    GtkWidget  *expand_btn;
    GtkWidget  *scan_btn;  // "Scan" button
    GtkWidget  *pw_reveal;  // inline password prompt
    GtkWidget  *pw_title;
    GtkWidget  *pw_entry;
    NMAccessPoint *pw_ap;
    NMRemoteConnection *pw_old;  // saved connection the new password replaces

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

static void ask_password(WifiPanel *p, NMAccessPoint *ap, NMRemoteConnection *old, const char *why) {
    g_set_object(&p->pw_ap, ap);
    g_set_object(&p->pw_old, old);
    char *ssid = ap_ssid_string(ap);
    char *title = g_strdup_printf("%s %s", why, ssid);
    gtk_label_set_text(GTK_LABEL(p->pw_title), title);
    g_free(title);
    g_free(ssid);
    gtk_editable_set_text(GTK_EDITABLE(p->pw_entry), "");
    gtk_widget_remove_css_class(p->pw_entry, "error");
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->pw_reveal), true);
    gtk_widget_grab_focus(p->pw_entry);
}

// nm has no secret agent in obwl so a missing or wrong key ends the attempt here
static void on_active_state(NMActiveConnection *ac, guint state, guint reason, gpointer data) {
    WifiPanel *p = data;
    if (state != NM_ACTIVE_CONNECTION_STATE_DEACTIVATED) return;
    g_signal_handlers_disconnect_by_data(ac, p);
    if (reason != NM_ACTIVE_CONNECTION_STATE_REASON_NO_SECRETS
        && reason != NM_ACTIVE_CONNECTION_STATE_REASON_LOGIN_FAILED) return;
    NMRemoteConnection *c = nm_active_connection_get_connection(ac);
    NMAccessPoint *ap = p->device ? nm_device_wifi_get_access_point_by_path(p->device,
        nm_active_connection_get_specific_object_path(ac)) : NULL;
    if (ap) ask_password(p, ap, c, "Wrong password for");
}

static void watch(NMActiveConnection *ac, GError *err, gpointer data) {
    if (err) { g_error_free(err); return; }
    g_signal_connect(ac, "state-changed", G_CALLBACK(on_active_state), data);
    g_object_unref(ac);
}

static void on_activated(GObject *src, GAsyncResult *res, gpointer data) {
    GError *err = NULL;
    watch(nm_client_activate_connection_finish(NM_CLIENT(src), res, &err), err, data);
}

static void on_added(GObject *src, GAsyncResult *res, gpointer data) {
    GError *err = NULL;
    watch(nm_client_add_and_activate_connection_finish(NM_CLIENT(src), res, &err), err, data);
}

static void on_pw_connect(GtkWidget *w, gpointer data) {
    WifiPanel *p = data;
    const char *pw = gtk_editable_get_text(GTK_EDITABLE(p->pw_entry));
    if (!p->pw_ap || !p->device) return;
    size_t len = strlen(pw);
    if (len < 8 || len > 63) {
        gtk_label_set_text(GTK_LABEL(p->pw_title), "Wi-Fi passwords are 8 to 63 characters");
        gtk_widget_add_css_class(p->pw_entry, "error");
        return;
    }
    gtk_widget_remove_css_class(p->pw_entry, "error");

    // sae only aps reject wpa-psk so fall back everywhere else
    NM80211ApSecurityFlags rsn = nm_access_point_get_rsn_flags(p->pw_ap);
    bool sae = (rsn & NM_802_11_AP_SEC_KEY_MGMT_SAE) && !(rsn & NM_802_11_AP_SEC_KEY_MGMT_PSK);
    NMConnection *c = nm_simple_connection_new();
    NMSetting *sec = nm_setting_wireless_security_new();
    g_object_set(sec, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, sae ? "sae" : "wpa-psk",
        NM_SETTING_WIRELESS_SECURITY_PSK, pw, NULL);
    nm_connection_add_setting(c, sec);

    if (p->pw_old) nm_remote_connection_delete_async(p->pw_old, NULL, NULL, NULL);
    nm_client_add_and_activate_connection_async(p->client, c, NM_DEVICE(p->device),
        nm_object_get_path(NM_OBJECT(p->pw_ap)), NULL, on_added, p);
    g_object_unref(c);
    g_clear_object(&p->pw_ap);
    g_clear_object(&p->pw_old);
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->pw_reveal), false);
}

// the last profile that connected since older copies may hold no key
static NMConnection *best_saved(WifiPanel *p, NMAccessPoint *ap, GPtrArray **all) {
    GPtrArray *saved = nm_access_point_filter_connections(ap, nm_client_get_connections(p->client));
    NMConnection *best = NULL;
    for (guint i = 0; i < saved->len; i++) {
        NMConnection *c = g_ptr_array_index(saved, i);
        if (!best || nm_setting_connection_get_timestamp(nm_connection_get_setting_connection(c))
                > nm_setting_connection_get_timestamp(nm_connection_get_setting_connection(best)))
            best = c;
    }
    if (all) *all = saved;
    else g_ptr_array_unref(saved);
    return best;
}

static void on_ap_clicked(GtkListBox *lb, GtkListBoxRow *row, gpointer data) {
    (void)lb;
    WifiPanel *p = data;
    if (!p->device || !p->client) return;

    NMAccessPoint *ap = g_object_get_data(G_OBJECT(row), "ap");
    if (!ap) return;

    NMAccessPoint *active = nm_device_wifi_get_active_access_point(p->device);
    if (active == ap) {
        nm_device_disconnect_async(NM_DEVICE(p->device), NULL, NULL, NULL);
        return;
    }

    const char *ap_path = nm_object_get_path(NM_OBJECT(ap));
    NMConnection *best = best_saved(p, ap, NULL);
    if (best)
        nm_client_activate_connection_async(p->client, best,
            NM_DEVICE(p->device), ap_path, NULL, on_activated, p);
    // shortcut: only psk and sae get a prompt until we grow an agent
    else if (ap_is_secured(ap))
        ask_password(p, ap, NULL, "Password for");
    else
        nm_client_add_and_activate_connection_async(p->client, NULL, NM_DEVICE(p->device),
            ap_path, NULL, on_added, p);
}

typedef struct { WifiPanel *p; NMAccessPoint *ap; } ApMenu;

static void ap_menu_free(gpointer data) {
    ApMenu *m = data;
    g_object_unref(m->ap);
    g_free(m);
}

static const char *ap_security(NMAccessPoint *ap) {
    NM80211ApSecurityFlags rsn = nm_access_point_get_rsn_flags(ap);
    if (rsn & NM_802_11_AP_SEC_KEY_MGMT_802_1X) return "WPA Enterprise";
    if (rsn & NM_802_11_AP_SEC_KEY_MGMT_SAE) return "WPA3";
    if (rsn) return "WPA2";
    if (nm_access_point_get_wpa_flags(ap)) return "WPA";
    return nm_access_point_get_flags(ap) & NM_802_11_AP_FLAGS_PRIVACY ? "WEP" : "Open";
}

static void on_ap_forget(GtkButton *b, gpointer data) {
    ApMenu *m = data;
    GPtrArray *all = NULL;
    best_saved(m->p, m->ap, &all);
    for (guint i = 0; i < all->len; i++)
        nm_remote_connection_delete_async(g_ptr_array_index(all, i), NULL, NULL, NULL);
    g_ptr_array_unref(all);
}

static void on_ap_edit(GtkButton *b, gpointer data) {
    ApMenu *m = data;
    NMConnection *c = best_saved(m->p, m->ap, NULL);
    if (!c) return;
    char *cmd = g_strdup_printf("nm-connection-editor --edit=%s", nm_connection_get_uuid(c));
    g_spawn_command_line_async(cmd, NULL);
    g_free(cmd);
}

static void on_ap_disconnect(GtkButton *b, gpointer data) {
    ApMenu *m = data;
    nm_device_disconnect_async(NM_DEVICE(m->p->device), NULL, NULL, NULL);
}

static void fill_ap_menu(GtkWidget *box, gpointer data) {
    ApMenu *m = data;
    bool active = nm_device_wifi_get_active_access_point(m->p->device) == m->ap
        && nm_device_get_state(NM_DEVICE(m->p->device)) == NM_DEVICE_STATE_ACTIVATED;
    char sig[8];
    snprintf(sig, sizeof(sig), "%u%%", nm_access_point_get_strength(m->ap));
    guint32 mhz = nm_access_point_get_frequency(m->ap);
    row_menu_info(box, "Signal", sig);
    row_menu_info(box, "Security", ap_security(m->ap));
    row_menu_info(box, "Band", mhz > 5925 ? "6 GHz" : mhz > 4900 ? "5 GHz" : "2.4 GHz");
    NMIPConfig *ip = active ? nm_device_get_ip4_config(NM_DEVICE(m->p->device)) : NULL;
    GPtrArray *addrs = ip ? nm_ip_config_get_addresses(ip) : NULL;
    if (addrs && addrs->len)
        row_menu_info(box, "IP address", nm_ip_address_get_address(g_ptr_array_index(addrs, 0)));

    if (active)
        g_signal_connect(row_menu_action(box, "Disconnect", false), "clicked", G_CALLBACK(on_ap_disconnect), m);
    if (best_saved(m->p, m->ap, NULL)) {
        g_signal_connect(row_menu_action(box, "Edit…", false), "clicked", G_CALLBACK(on_ap_edit), m);
        g_signal_connect(row_menu_action(box, "Forget", true), "clicked", G_CALLBACK(on_ap_forget), m);
    }
}

static GtkWidget *build_ap_row(WifiPanel *p, NMAccessPoint *ap, bool is_active) {
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);

    guint8 strength = nm_access_point_get_strength(ap);
    GtkWidget *sig = gtk_image_new_from_icon_name(strength_icon(strength));
    gtk_image_set_pixel_size(GTK_IMAGE(sig), 16);
    gtk_box_append(GTK_BOX(box), sig);

    char *ssid = ap_ssid_string(ap);
    GtkWidget *lbl = gtk_label_new(ssid);
    g_free(ssid);
    gtk_widget_set_hexpand(lbl, true);
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), lbl);

    if (ap_is_secured(ap)) {
        GtkWidget *lock = gtk_image_new_from_icon_name("network-wireless-encrypted-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(lock), 14);
        gtk_widget_add_css_class(lock, "dim-label");
        gtk_box_append(GTK_BOX(box), lock);
    }

    if (is_active) {
        GtkWidget *check = gtk_image_new_from_icon_name("emblem-ok-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(check), 14);
        gtk_box_append(GTK_BOX(box), check);
    }

    // unsaved networks have nothing to edit or forget
    if (is_active || best_saved(p, ap, NULL)) {
        ApMenu *m = g_new0(ApMenu, 1);
        m->p = p;
        m->ap = g_object_ref(ap);
        GtkWidget *mb = row_menu_button(fill_ap_menu, m, ap_menu_free);
        if (!is_active) gtk_widget_add_css_class(mb, "row-menu-reveal");
        gtk_box_append(GTK_BOX(box), mb);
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

    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(p->ap_list)) != NULL)
        gtk_list_box_remove(GTK_LIST_BOX(p->ap_list), child);

    const GPtrArray *aps = nm_device_wifi_get_access_points(p->device);
    // nm marks the ap active while connecting so tick only once it is up
    NMAccessPoint *active_ap = nm_device_get_state(NM_DEVICE(p->device)) == NM_DEVICE_STATE_ACTIVATED
        ? nm_device_wifi_get_active_access_point(p->device) : NULL;

    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GPtrArray *entries = g_ptr_array_new_with_free_func(ap_entry_free);

    for (guint i = 0; i < aps->len; i++) {
        NMAccessPoint *ap = g_ptr_array_index(aps, i);
        char *ssid = ap_ssid_string(ap);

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

    g_ptr_array_sort(entries, (GCompareFunc)ap_entry_compare);

    for (guint i = 0; i < entries->len; i++) {
        ApEntry *e = g_ptr_array_index(entries, i);
        GtkWidget *row = build_ap_row(p, e->ap, e->active);
        gtk_list_box_append(GTK_LIST_BOX(p->ap_list), row);
    }
    gtk_widget_set_visible(p->ap_list, entries->len > 0);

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
    } else if (state == NM_DEVICE_STATE_DEACTIVATING) {
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "Disconnecting…");
    } else if (state > NM_DEVICE_STATE_DISCONNECTED && state < NM_DEVICE_STATE_ACTIVATED && active) {
        char *ssid = ap_ssid_string(active);
        char *txt = g_strdup_printf("Connecting to %s…", ssid);
        gtk_label_set_text(GTK_LABEL(p->status_lbl), txt);
        g_free(txt);
        g_free(ssid);
    } else if (state > NM_DEVICE_STATE_DISCONNECTED && state < NM_DEVICE_STATE_ACTIVATED) {
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "Connecting…");
    } else {
        gtk_label_set_text(GTK_LABEL(p->status_lbl), "Not connected");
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

// returning false lets gtk apply the state since a void handler returned junk
static gboolean on_wifi_toggle(GtkSwitch *sw, gboolean state, gpointer data) {
    WifiPanel *p = data;
    (void)sw;
    if (state) {
        if (p->device) {
            nm_device_wifi_request_scan_async(p->device, NULL, NULL, NULL);
        }
    } else {
        if (p->client) {
            G_GNUC_BEGIN_IGNORE_DEPRECATIONS
            nm_client_wireless_set_enabled(p->client, false);
            G_GNUC_END_IGNORE_DEPRECATIONS
        }
        if (p->reveal) {
            gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
            if (p->expand_btn)
                gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn), "pan-end-symbolic");
        } else {
            gtk_revealer_set_reveal_child(GTK_REVEALER(p->pw_reveal), false);
            gtk_widget_set_visible(p->ap_list, false);
        }
    }
    return false;
}

static void on_toggle_expanded(GtkButton *btn, gpointer data) {
    (void)btn;
    WifiPanel *p = data;
    bool shown = gtk_revealer_get_reveal_child(GTK_REVEALER(p->reveal));
    bool will_show = !shown;
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), will_show);
    if (p->expand_btn) {
        gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn),
            will_show ? "pan-down-symbolic" : "pan-end-symbolic");
    }
    if (will_show && p->device) {
        nm_device_wifi_request_scan_async(p->device, NULL, NULL, NULL);
    }
}

static void wifi_set_unavailable(WifiPanel *p) {
    gtk_label_set_text(GTK_LABEL(p->status_lbl), "Unavailable");
    gtk_widget_set_sensitive(p->sw, false);
    if (p->expand_btn) gtk_widget_set_sensitive(p->expand_btn, false);
}

static void on_client_ready(GObject *src, GAsyncResult *res, gpointer data) {
    WifiPanel *p = data;
    GError *err = NULL;
    p->client = nm_client_new_finish(res, &err);
    if (err) {
        g_error_free(err);
        wifi_set_unavailable(p);
        return;
    }

    const GPtrArray *devs = nm_client_get_devices(p->client);
    for (guint i = 0; i < devs->len && !p->device; i++) {
        NMDevice *d = g_ptr_array_index(devs, i);
        if (NM_IS_DEVICE_WIFI(d))
            p->device = NM_DEVICE_WIFI(d);
    }

    if (!p->device) {
        wifi_set_unavailable(p);
        return;
    }

    bool wifi_enabled = nm_client_wireless_get_enabled(p->client);
    gtk_switch_set_active(GTK_SWITCH(p->sw), wifi_enabled);
    update_status(p);
    refresh_ap_list(p);
    if (!p->reveal && wifi_enabled)
        nm_device_wifi_request_scan_async(p->device, NULL, NULL, NULL);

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

static WifiPanel *wifi_panel_create(bool flat) {
    WifiPanel *p = g_new0(WifiPanel, 1);

    p->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    p->toggle_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(p->toggle_row, flat ? 16 : 14);
    gtk_widget_set_margin_end(p->toggle_row, flat ? 16 : 14);
    gtk_widget_set_margin_top(p->toggle_row, 10);
    gtk_widget_set_margin_bottom(p->toggle_row, 10);

    GtkWidget *wifi_icon = gtk_image_new_from_icon_name("network-wireless-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(wifi_icon), 16);
    gtk_box_append(GTK_BOX(p->toggle_row), wifi_icon);

    GtkWidget *label_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(label_col, true);
    GtkWidget *title = gtk_label_new("Wi-Fi");
    gtk_widget_set_halign(title, GTK_ALIGN_START);
    gtk_widget_add_css_class(title, "heading");
    gtk_box_append(GTK_BOX(label_col), title);
    p->status_lbl = gtk_label_new("Loading...");
    gtk_label_set_ellipsize(GTK_LABEL(p->status_lbl), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(p->status_lbl, GTK_ALIGN_START);
    gtk_widget_add_css_class(p->status_lbl, "caption");
    gtk_widget_add_css_class(p->status_lbl, "dim-label");
    gtk_box_append(GTK_BOX(label_col), p->status_lbl);
    gtk_box_append(GTK_BOX(p->toggle_row), label_col);

    if (!flat) {
        GtkWidget *expand_btn = gtk_button_new_from_icon_name("pan-end-symbolic");
        gtk_widget_add_css_class(expand_btn, "flat");
        gtk_widget_add_css_class(expand_btn, "circular");
        gtk_widget_set_valign(expand_btn, GTK_ALIGN_CENTER);
        p->expand_btn = expand_btn;
        g_signal_connect(expand_btn, "clicked", G_CALLBACK(on_toggle_expanded), p);
        gtk_box_append(GTK_BOX(p->toggle_row), expand_btn);
    }

    p->sw = gtk_switch_new();
    gtk_widget_set_valign(p->sw, GTK_ALIGN_CENTER);
    g_signal_connect(p->sw, "state-set", G_CALLBACK(on_wifi_toggle), p);
    gtk_box_append(GTK_BOX(p->toggle_row), p->sw);

    if (flat) {
        GtkWidget *hdr_card = gtk_list_box_new();
        gtk_list_box_set_selection_mode(GTK_LIST_BOX(hdr_card), GTK_SELECTION_NONE);
        gtk_widget_add_css_class(hdr_card, "boxed-list");
        gtk_list_box_append(GTK_LIST_BOX(hdr_card), p->toggle_row);
        gtk_box_append(GTK_BOX(p->root), hdr_card);

        GtkWidget *sec = gtk_label_new("Networks");
        gtk_widget_add_css_class(sec, "heading");
        gtk_widget_set_halign(sec, GTK_ALIGN_START);
        gtk_widget_set_margin_top(sec, 16);
        gtk_widget_set_margin_bottom(sec, 4);
        gtk_box_append(GTK_BOX(p->root), sec);
    } else {
        gtk_box_append(GTK_BOX(p->root), p->toggle_row);
    }

    GtkWidget *list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *pw_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    if (!flat) {
        gtk_widget_set_margin_start(pw_box, 10);
        gtk_widget_set_margin_end(pw_box, 10);
    }
    gtk_widget_set_margin_bottom(pw_box, 8);
    p->pw_title = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(p->pw_title), 0);
    gtk_label_set_ellipsize(GTK_LABEL(p->pw_title), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(pw_box), p->pw_title);
    GtkWidget *pw_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    p->pw_entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(p->pw_entry), true);
    gtk_widget_set_hexpand(p->pw_entry, true);
    g_signal_connect(p->pw_entry, "activate", G_CALLBACK(on_pw_connect), p);
    gtk_box_append(GTK_BOX(pw_row), p->pw_entry);
    GtkWidget *pw_btn = gtk_button_new_with_label("Connect");
    gtk_widget_add_css_class(pw_btn, "suggested-action");
    g_signal_connect(pw_btn, "clicked", G_CALLBACK(on_pw_connect), p);
    gtk_box_append(GTK_BOX(pw_row), pw_btn);
    gtk_box_append(GTK_BOX(pw_box), pw_row);
    p->pw_reveal = gtk_revealer_new();
    gtk_revealer_set_child(GTK_REVEALER(p->pw_reveal), pw_box);
    gtk_box_append(GTK_BOX(list_box), p->pw_reveal);
    p->ap_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(p->ap_list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(p->ap_list, "boxed-list");
    gtk_widget_set_visible(p->ap_list, false);
    g_signal_connect(p->ap_list, "row-activated", G_CALLBACK(on_ap_clicked), p);

    if (flat) {
        gtk_box_append(GTK_BOX(list_box), p->ap_list);
        gtk_box_append(GTK_BOX(p->root), list_box);
    } else {
        gtk_widget_set_margin_start(p->ap_list, 10);
        gtk_widget_set_margin_end(p->ap_list, 10);
        gtk_widget_set_margin_bottom(p->ap_list, 6);
        // starts collapsed so the panel doesn't overflow the screen
        p->reveal = gtk_revealer_new();
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
        gtk_revealer_set_transition_type(GTK_REVEALER(p->reveal),
            GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
        gtk_revealer_set_transition_duration(GTK_REVEALER(p->reveal), 200);
        // past ~7 networks scroll instead of pushing the panel off screen
        GtkWidget *ap_scroll = gtk_scrolled_window_new();
        gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(ap_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
        gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(ap_scroll), 280);
        gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(ap_scroll), true);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(ap_scroll), p->ap_list);
        gtk_box_append(GTK_BOX(list_box), ap_scroll);
        gtk_revealer_set_child(GTK_REVEALER(p->reveal), list_box);
        gtk_box_append(GTK_BOX(p->root), p->reveal);
    }

    // async so the ui isn't blocked
    nm_client_new_async(NULL, on_client_ready, p);

    return p;
}

WifiPanel *wifi_panel_new(void) { return wifi_panel_create(false); }
WifiPanel *wifi_panel_new_flat(void) { return wifi_panel_create(true); }

GtkWidget *wifi_panel_get_widget(WifiPanel *p) { return p->root; }

void wifi_panel_collapse(WifiPanel *p) {
    if (!p || !p->reveal) return;
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->pw_reveal), false);
    g_clear_object(&p->pw_ap);
    g_clear_object(&p->pw_old);
    if (p->expand_btn) {
        gtk_button_set_icon_name(GTK_BUTTON(p->expand_btn), "pan-end-symbolic");
    }
}

void wifi_panel_expand(WifiPanel *p) {
    if (p && p->reveal && !gtk_revealer_get_reveal_child(GTK_REVEALER(p->reveal)))
        on_toggle_expanded(NULL, p);
}

void wifi_panel_free(WifiPanel *p) {
    g_clear_object(&p->pw_ap);
    g_clear_object(&p->pw_old);
    if (p->device) {
        if (p->ap_added_id)   g_signal_handler_disconnect(p->device, p->ap_added_id);
        if (p->ap_removed_id) g_signal_handler_disconnect(p->device, p->ap_removed_id);
        if (p->active_ap_id)  g_signal_handler_disconnect(p->device, p->active_ap_id);
        if (p->state_id)      g_signal_handler_disconnect(p->device, p->state_id);
    }
    if (p->client) g_object_unref(p->client);
    g_free(p);
}
