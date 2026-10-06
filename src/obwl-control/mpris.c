#include "mpris.h"
#include <gio/gio.h>
#include <string.h>

/* MPRIS2 media controls: watches player names on the session bus and shows
 * the first Playing one */

#define MPRIS_PREFIX    "org.mpris.MediaPlayer2."
#define MPRIS_PATH      "/org/mpris/MediaPlayer2"
#define MPRIS_PLAYER    "org.mpris.MediaPlayer2.Player"
#define DBUS_PROP_IFACE "org.freedesktop.DBus.Properties"

struct MprisPanel {
    GtkWidget       *root;
    GtkWidget       *reveal;  // gtkRevealer - hidden when no player
    GtkWidget       *title_lbl;
    GtkWidget       *artist_lbl;
    GtkWidget       *art;
    char            *art_url;  // skips reloading the same cover on every tick
    GtkWidget       *play_btn;
    GtkWidget       *play_icon;

    GDBusConnection *bus;
    char            *active_name;  // bus name of current player, or NULL
    guint            props_sub;  // broad PropertiesChanged subscription
    guint            names_sub;  // nameOwnerChanged subscription
};

static void update_playback_state(MprisPanel *p, const char *status) {
    bool playing = status && strcmp(status, "Playing") == 0;
    gtk_image_set_from_icon_name(GTK_IMAGE(p->play_icon),
        playing ? "media-playback-pause-symbolic"
                : "media-playback-start-symbolic");
}

static void read_metadata(MprisPanel *p) {
    if (!p->active_name || !p->bus) return;

    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_sync(p->bus,
        p->active_name, MPRIS_PATH, DBUS_PROP_IFACE, "GetAll",
        g_variant_new("(s)", MPRIS_PLAYER),
        G_VARIANT_TYPE("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &err);

    if (err || !r) { if (err) g_error_free(err); return; }

    GVariant *props;
    g_variant_get(r, "(@a{sv})", &props);

    GVariant *meta = g_variant_lookup_value(props, "Metadata", NULL);
    if (meta) {
        GVariant *title_v  = g_variant_lookup_value(meta, "xesam:title",  NULL);
        GVariant *artist_v = g_variant_lookup_value(meta, "xesam:artist", NULL);

        const char *title = title_v ? g_variant_get_string(title_v, NULL) : "";
        gtk_label_set_text(GTK_LABEL(p->title_lbl), title && *title ? title : "Unknown");

        if (artist_v && g_variant_is_of_type(artist_v, G_VARIANT_TYPE_STRING_ARRAY)) {
            gsize n;
            const char **arr = g_variant_get_strv(artist_v, &n);
            char *joined = n > 0 ? g_strjoinv(", ", (char **)arr) : g_strdup("");
            gtk_label_set_text(GTK_LABEL(p->artist_lbl), joined);
            g_free(joined);
            g_free(arr);
        } else if (artist_v && g_variant_is_of_type(artist_v, G_VARIANT_TYPE_STRING)) {
            gtk_label_set_text(GTK_LABEL(p->artist_lbl),
                g_variant_get_string(artist_v, NULL));
        }

        // local covers only since a remote url means a network fetch
        const char *url = NULL;
        g_variant_lookup(meta, "mpris:artUrl", "&s", &url);
        if (g_strcmp0(url, p->art_url) != 0) {
            g_free(p->art_url);
            p->art_url = g_strdup(url);
            char *path = url ? g_filename_from_uri(url, NULL, NULL) : NULL;
            GdkTexture *tex = path ? gdk_texture_new_from_filename(path, NULL) : NULL;
            if (tex) {
                gtk_image_set_from_paintable(GTK_IMAGE(p->art), GDK_PAINTABLE(tex));
                g_object_unref(tex);
            } else {
                gtk_image_set_from_icon_name(GTK_IMAGE(p->art), "audio-x-generic-symbolic");
            }
            g_free(path);
        }

        if (title_v)  g_variant_unref(title_v);
        if (artist_v) g_variant_unref(artist_v);
        g_variant_unref(meta);
    }

    GVariant *status_v = g_variant_lookup_value(props, "PlaybackStatus", NULL);
    if (status_v) {
        update_playback_state(p, g_variant_get_string(status_v, NULL));
        g_variant_unref(status_v);
    }

    g_variant_unref(props);
    g_variant_unref(r);
}

static void activate_player(MprisPanel *p, const char *name) {
    g_free(p->active_name);
    p->active_name = g_strdup(name);

    if (!name) {
        gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);
        return;
    }

    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), true);
    read_metadata(p);
}

static void on_props_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    MprisPanel *p = data;
    if (!p->active_name) return;

    // arg0 already filters to MPRIS players so no sender compare needed

    const char *changed_iface;
    GVariant *changed_props;
    g_variant_get(params, "(&s@a{sv}as)", &changed_iface, &changed_props, NULL);

    if (strcmp(changed_iface, MPRIS_PLAYER) == 0) {
        GVariant *status_v = g_variant_lookup_value(changed_props,
            "PlaybackStatus", NULL);
        if (status_v) {
            update_playback_state(p, g_variant_get_string(status_v, NULL));
            g_variant_unref(status_v);
        }
        GVariant *meta = g_variant_lookup_value(changed_props, "Metadata", NULL);
        if (meta) {
            g_variant_unref(meta);
            read_metadata(p);
        }
    }
    g_variant_unref(changed_props);
}

static void find_active_player(MprisPanel *p) {
    GError *err = NULL;
    GVariant *r = g_dbus_connection_call_sync(p->bus,
        "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "ListNames",
        NULL, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL, &err);

    if (err || !r) { if (err) g_error_free(err); return; }

    GVariant *names_v;
    g_variant_get(r, "(@as)", &names_v);
    gsize n;
    const char **names = g_variant_get_strv(names_v, &n);
    const char *found = NULL;

    for (gsize i = 0; i < n && !found; i++) {
        if (g_str_has_prefix(names[i], MPRIS_PREFIX))
            found = names[i];
    }

    if (found) activate_player(p, found);
    g_free(names);
    g_variant_unref(names_v);
    g_variant_unref(r);
}

static void on_name_owner_changed(GDBusConnection *conn, const char *sender,
    const char *path, const char *iface, const char *signal,
    GVariant *params, gpointer data)
{
    (void)conn; (void)sender; (void)path; (void)iface; (void)signal;
    MprisPanel *p = data;
    const char *name, *old_owner, *new_owner;
    g_variant_get(params, "(&s&s&s)", &name, &old_owner, &new_owner);

    if (!g_str_has_prefix(name, MPRIS_PREFIX)) return;

    if (new_owner && *new_owner) {
        if (!p->active_name)
            activate_player(p, name);
    } else {
        if (p->active_name && strcmp(p->active_name, name) == 0) {
            activate_player(p, NULL);
            find_active_player(p);
        }
    }
}

static void send_player_cmd(MprisPanel *p, const char *method) {
    if (!p->active_name || !p->bus) return;
    g_dbus_connection_call(p->bus,
        p->active_name, MPRIS_PATH, MPRIS_PLAYER, method,
        NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void on_prev(GtkButton *btn, gpointer data) {
    (void)btn; send_player_cmd(data, "Previous");
}

static void on_play_pause(GtkButton *btn, gpointer data) {
    (void)btn; send_player_cmd(data, "PlayPause");
}

static void on_next(GtkButton *btn, gpointer data) {
    (void)btn; send_player_cmd(data, "Next");
}

MprisPanel *mpris_panel_new(void) {
    MprisPanel *p = g_new0(MprisPanel, 1);

    p->root   = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    p->reveal = gtk_revealer_new();
    gtk_revealer_set_transition_type(GTK_REVEALER(p->reveal),
        GTK_REVEALER_TRANSITION_TYPE_SLIDE_DOWN);
    gtk_revealer_set_transition_duration(GTK_REVEALER(p->reveal), 200);
    gtk_revealer_set_reveal_child(GTK_REVEALER(p->reveal), false);

    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_add_css_class(inner, "media-card");
    gtk_widget_set_margin_start(inner, 10);
    gtk_widget_set_margin_end(inner, 10);
    gtk_widget_set_margin_top(inner, 8);
    gtk_widget_set_margin_bottom(inner, 8);

    p->art = gtk_image_new_from_icon_name("audio-x-generic-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(p->art), 48);
    gtk_widget_add_css_class(p->art, "media-art");
    gtk_widget_set_overflow(p->art, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_valign(p->art, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(inner), p->art);

    GtkWidget *text = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand(text, true);
    gtk_widget_set_valign(text, GTK_ALIGN_CENTER);

    p->title_lbl = gtk_label_new("Unknown");
    gtk_label_set_xalign(GTK_LABEL(p->title_lbl), 0);
    gtk_widget_add_css_class(p->title_lbl, "heading");
    gtk_label_set_ellipsize(GTK_LABEL(p->title_lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(p->title_lbl), 1);
    gtk_box_append(GTK_BOX(text), p->title_lbl);

    p->artist_lbl = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(p->artist_lbl), 0);
    gtk_widget_add_css_class(p->artist_lbl, "dim-label");
    gtk_widget_add_css_class(p->artist_lbl, "caption");
    gtk_label_set_ellipsize(GTK_LABEL(p->artist_lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(p->artist_lbl), 1);
    gtk_box_append(GTK_BOX(text), p->artist_lbl);
    gtk_box_append(GTK_BOX(inner), text);

    GtkWidget *controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(controls, GTK_ALIGN_CENTER);

    GtkWidget *prev_btn = gtk_button_new_from_icon_name("media-skip-backward-symbolic");
    gtk_widget_add_css_class(prev_btn, "flat");
    gtk_widget_add_css_class(prev_btn, "circular");
    g_signal_connect(prev_btn, "clicked", G_CALLBACK(on_prev), p);

    p->play_btn  = gtk_button_new();
    p->play_icon = gtk_image_new_from_icon_name("media-playback-start-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(p->play_icon), 22);
    gtk_button_set_child(GTK_BUTTON(p->play_btn), p->play_icon);
    gtk_widget_add_css_class(p->play_btn, "flat");
    gtk_widget_add_css_class(p->play_btn, "circular");
    g_signal_connect(p->play_btn, "clicked", G_CALLBACK(on_play_pause), p);

    GtkWidget *next_btn = gtk_button_new_from_icon_name("media-skip-forward-symbolic");
    gtk_widget_add_css_class(next_btn, "flat");
    gtk_widget_add_css_class(next_btn, "circular");
    g_signal_connect(next_btn, "clicked", G_CALLBACK(on_next), p);

    gtk_box_append(GTK_BOX(controls), prev_btn);
    gtk_box_append(GTK_BOX(controls), p->play_btn);
    gtk_box_append(GTK_BOX(controls), next_btn);
    gtk_box_append(GTK_BOX(inner), controls);

    gtk_revealer_set_child(GTK_REVEALER(p->reveal), inner);
    gtk_box_append(GTK_BOX(p->root), p->reveal);

    GError *err = NULL;
    p->bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &err);
    if (err || !p->bus) { if (err) g_error_free(err); return p; }

    p->names_sub = g_dbus_connection_signal_subscribe(p->bus,
        "org.freedesktop.DBus", "org.freedesktop.DBus",
        "NameOwnerChanged", "/org/freedesktop/DBus", NULL,
        G_DBUS_SIGNAL_FLAGS_NONE,
        on_name_owner_changed, p, NULL);

    p->props_sub = g_dbus_connection_signal_subscribe(p->bus,
        NULL, DBUS_PROP_IFACE, "PropertiesChanged",
        MPRIS_PATH, MPRIS_PLAYER, G_DBUS_SIGNAL_FLAGS_NONE,
        on_props_changed, p, NULL);

    find_active_player(p);

    return p;
}

GtkWidget *mpris_panel_get_widget(MprisPanel *p) { return p->root; }

void mpris_panel_free(MprisPanel *p) {
    if (p->bus) {
        if (p->props_sub)  g_dbus_connection_signal_unsubscribe(p->bus, p->props_sub);
        if (p->names_sub)  g_dbus_connection_signal_unsubscribe(p->bus, p->names_sub);
        g_object_unref(p->bus);
    }
    g_free(p->art_url);
    g_free(p->active_name);
    g_free(p);
}
