#include "../module.h"
#include "../../common/config.h"
#include "../../common/log.h"

#include <gio/gio.h>
#include <string.h>

/* network module integrated with NetworkManager.
 * clicking opens nm-connection-editor (GTK4, wayland-native).
 * icon + optional SSID updated every 15s via nmcli one-liner. */

#define NM_STATE_CONNECTED 70

typedef struct {
    GtkWidget *btn;
    GtkWidget *icon;
    GtkWidget *label;  // ssid label, may be hidden
    GtkWidget *pop_status;
    GtkWidget *pop_type;
    guint      timer_id;
} NetworkData;

static void read_network(NetworkData *d) {
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!bus) {
        gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), "network-offline-symbolic");
        return;
    }

    GError *err = NULL;
    GVariant *all = g_dbus_connection_call_sync(bus,
        "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
        "org.freedesktop.DBus.Properties", "GetAll",
        g_variant_new("(s)", "org.freedesktop.NetworkManager"),
        G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 800, NULL, &err);
    g_object_unref(bus);

    if (err || !all) {
        if (err) g_error_free(err);
        gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), "network-offline-symbolic");
        return;
    }

    GVariant *dict;
    g_variant_get(all, "(@a{sv})", &dict);

    guint32 state = 0;
    GVariant *sv = g_variant_lookup_value(dict, "State", NULL);
    if (sv) { state = g_variant_get_uint32(sv); g_variant_unref(sv); }

    const char *ctype = NULL;
    GVariant *ct = g_variant_lookup_value(dict, "PrimaryConnectionType", NULL);
    if (ct && g_variant_is_of_type(ct, G_VARIANT_TYPE_STRING))
        ctype = g_variant_get_string(ct, NULL);

    bool connected = (state >= NM_STATE_CONNECTED);
    bool is_wifi   = connected && ctype && strcmp(ctype, "802-11-wireless") == 0;

    const char *icon_name;
    if (!connected)
        icon_name = "network-offline-symbolic";
    else if (is_wifi)
        icon_name = "network-wireless-signal-excellent-symbolic";
    else
        icon_name = "network-wired-symbolic";

    gtk_image_set_from_icon_name(GTK_IMAGE(d->icon), icon_name);

    // update popover status labels if they exist
    if (d->pop_status) {
        gtk_label_set_text(GTK_LABEL(d->pop_status),
            connected ? (is_wifi ? "Wi-Fi" : "Ethernet") : "Not connected");
    }
    if (d->pop_type) {
        // get active connection id via nmcli for the SSID
        char *ssid = NULL;
        if (connected) {
            g_spawn_command_line_sync(
                "nmcli -t -f GENERAL.CONNECTION device show",
                &ssid, NULL, NULL, NULL);
        }
        if (ssid) {
            // nmcli output: "GENERAL.CONNECTION:MySSID\n..."
            char *colon = strchr(ssid, ':');
            char *newline = colon ? strchr(colon + 1, '\n') : NULL;
            if (colon && newline) {
                *newline = '\0';
                gtk_label_set_text(GTK_LABEL(d->pop_type), colon + 1);
            } else {
                gtk_label_set_text(GTK_LABEL(d->pop_type), "");
            }
            g_free(ssid);
        } else {
            gtk_label_set_text(GTK_LABEL(d->pop_type), "");
        }
    }

    if (ct) g_variant_unref(ct);
    g_variant_unref(dict);
    g_variant_unref(all);
}

static gboolean poll_network(gpointer data) {
    read_network(data);
    return G_SOURCE_CONTINUE;
}

static void on_open_settings(GtkButton *btn, gpointer data) {
    (void)btn; (void)data;
    g_spawn_command_line_async("nm-connection-editor", NULL);
}

static void network_destroy(GtkWidget *w, gpointer data) {
    (void)w;
    NetworkData *d = data;
    if (d && d->timer_id) g_source_remove(d->timer_id);
    g_free(d);
}

static GtkWidget *network_build(GtkOrientation orient, toml_table_t *opts) {
    (void)opts;

    NetworkData *d = g_new0(NetworkData, 1);

    // outer: GtkMenuButton so clicking opens the wifi status popover
    d->btn = gtk_menu_button_new();
    gtk_widget_add_css_class(d->btn, "panel-network");
    gtk_widget_add_css_class(d->btn, "flat");

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    d->icon = gtk_image_new_from_icon_name("network-offline-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(d->icon), 16);
    gtk_box_append(GTK_BOX(row), d->icon);
    gtk_menu_button_set_child(GTK_MENU_BUTTON(d->btn), row);

    // popover content
    GtkWidget *pop_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_start(pop_box, 14);
    gtk_widget_set_margin_end(pop_box, 14);
    gtk_widget_set_margin_top(pop_box, 12);
    gtk_widget_set_margin_bottom(pop_box, 12);
    gtk_widget_set_size_request(pop_box, 220, -1);

    // header
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *net_icon = gtk_image_new_from_icon_name("network-wireless-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(net_icon), 18);
    GtkWidget *hdr_lbl = gtk_label_new("Network");
    gtk_widget_set_hexpand(hdr_lbl, true);
    gtk_widget_set_halign(hdr_lbl, GTK_ALIGN_START);
    gtk_widget_add_css_class(hdr_lbl, "heading");
    gtk_box_append(GTK_BOX(hdr), net_icon);
    gtk_box_append(GTK_BOX(hdr), hdr_lbl);
    gtk_box_append(GTK_BOX(pop_box), hdr);

    // status row
    GtkWidget *status_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    d->pop_status = gtk_label_new("Checking...");
    gtk_widget_add_css_class(d->pop_status, "dim-label");
    gtk_widget_set_halign(d->pop_status, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(status_row), d->pop_status);
    gtk_box_append(GTK_BOX(pop_box), status_row);

    // ssid / connection name
    d->pop_type = gtk_label_new("");
    gtk_widget_add_css_class(d->pop_type, "dim-label");
    gtk_widget_set_halign(d->pop_type, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(pop_box), d->pop_type);

    gtk_box_append(GTK_BOX(pop_box), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));

    // open nm-connection-editor
    GtkWidget *settings_btn = gtk_button_new_with_label("Network Settings  →");
    gtk_widget_add_css_class(settings_btn, "flat");
    gtk_widget_set_halign(settings_btn, GTK_ALIGN_CENTER);
    g_signal_connect(settings_btn, "clicked", G_CALLBACK(on_open_settings), NULL);
    gtk_box_append(GTK_BOX(pop_box), settings_btn);

    GtkPopover *popover = GTK_POPOVER(gtk_popover_new());
    gtk_popover_set_has_arrow(popover, false);
    gtk_popover_set_child(popover, pop_box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(d->btn), GTK_WIDGET(popover));

    g_signal_connect(d->btn, "destroy", G_CALLBACK(network_destroy), d);

    read_network(d);
    d->timer_id = g_timeout_add_seconds(15, poll_network, d);

    return d->btn;
}

const ObwlModule module_network = {
    .name  = "network",
    .build = network_build,
};
