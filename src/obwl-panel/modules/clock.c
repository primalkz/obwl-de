#include "../module.h"
#include "../panel-window.h"
#include "../../common/config.h"
#include "../../common/ipc.h"
#include "../../common/log.h"

#include <time.h>
#include <string.h>

// clock, clicking it toggles the obwl-cal overlay

typedef struct {
    GtkWidget *button;   // outer clickable button
    GtkWidget *label;    // the clock label inside
    GtkWidget *date;     // second line hidden by an empty format
    GtkWidget *box;
    char       fmt[128];
    char       dfmt[64];
    guint      timer_id;
} ClockData;

// W-c clicks this so the calendar opens under it
GtkWidget *clock_button;

static gboolean tick(gpointer user_data) {
    ClockData *d = user_data;
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char buf[128];
    strftime(buf, sizeof(buf), d->fmt, tm);
    gtk_label_set_text(GTK_LABEL(d->label), buf);
    strftime(buf, sizeof(buf), d->dfmt, tm);
    gtk_label_set_text(GTK_LABEL(d->date), buf);
    return G_SOURCE_CONTINUE;
}

static void clock_destroy(GtkWidget *widget, gpointer data) {
    ClockData *d = data;
    if (clock_button == widget) clock_button = NULL;
    if (d && d->timer_id)
        g_source_remove(d->timer_id);
    g_free(d);
}


static void on_clock_clicked(GtkButton *btn, gpointer data) {
    panel_popup_toggle(GTK_WIDGET(btn), "Cal", true);
}

// date sits under the time on tall bars and beside it on thin ones
static void on_clock_map(GtkWidget *w, gpointer data) {
    ClockData *d = data;
    bool tall = panel_window_thickness(w) >= 44;
    gtk_orientable_set_orientation(GTK_ORIENTABLE(d->box),
        tall ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
}

static GtkWidget *clock_build(GtkOrientation orient, toml_table_t *opts) {
    (void)orient;

    ClockData *d = g_new0(ClockData, 1);
    // a legacy format key keeps the old single label
    const char *legacy = config_str(opts, "format", NULL);
    snprintf(d->fmt, sizeof(d->fmt), "%s", legacy ? legacy : config_str(opts, "time_format", "%H:%M"));
    snprintf(d->dfmt, sizeof(d->dfmt), "%s", legacy ? "" : config_str(opts, "date_format", "%a %-d %b"));

    d->button = gtk_button_new();
    gtk_widget_add_css_class(d->button, "panel-clock");
    gtk_widget_add_css_class(d->button, "flat");
    gtk_widget_set_tooltip_text(d->button, "Calendar");

    d->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_valign(d->box, GTK_ALIGN_CENTER);
    d->label = gtk_label_new("");
    gtk_widget_add_css_class(d->label, "panel-clock-time");
    d->date = gtk_label_new("");
    gtk_widget_add_css_class(d->date, "panel-clock-date");
    // different sizes side by side should share a baseline not a center
    gtk_widget_set_valign(d->label, GTK_ALIGN_BASELINE_CENTER);
    gtk_widget_set_valign(d->date, GTK_ALIGN_BASELINE_CENTER);
    gtk_widget_set_visible(d->date, *d->dfmt != 0);
    gtk_box_append(GTK_BOX(d->box), d->label);
    gtk_box_append(GTK_BOX(d->box), d->date);
    gtk_button_set_child(GTK_BUTTON(d->button), d->box);
    g_signal_connect(d->button, "map", G_CALLBACK(on_clock_map), d);

    g_signal_connect(d->button, "clicked", G_CALLBACK(on_clock_clicked), d);

    tick(d);
    d->timer_id = g_timeout_add_seconds(30, tick, d);

    g_signal_connect(d->button, "destroy", G_CALLBACK(clock_destroy), d);
    clock_button = d->button;

    return d->button;
}

// write a key to [modules.clock] in panel.toml and reload the panel
static void write_clock_str(const char *key, const char *value) {
    const char *path = config_path("panel.toml");
    char *contents = NULL;
    g_file_get_contents(path, &contents, NULL, NULL);
    if (!contents) return;

    char *nl = g_strdup_printf("%s = \"%s\"", key, value);
    char *sk = g_strdup_printf("%s ", key);
    GString *out = g_string_new("");
    char **lines = g_strsplit(contents, "\n", -1);
    bool in_sec = false, found = false, wrote = false;

    for (int i = 0; lines[i]; i++) {
        char *t = g_strstrip(g_strdup(lines[i]));
        if (strcmp(t, "[modules.clock]") == 0) { in_sec = true; found = true; }
        else if (t[0] == '[' && in_sec) {
            if (!wrote) { g_string_append_printf(out, "%s\n", nl); wrote = true; }
            in_sec = false;
        }
        if (in_sec && !wrote && g_str_has_prefix(t, sk)) {
            g_string_append_printf(out, "%s\n", nl);
            wrote = true; g_free(t); continue;
        }
        g_string_append_printf(out, "%s\n", lines[i]);
        g_free(t);
    }
    if (!wrote) {
        if (!found) g_string_append(out, "\n[modules.clock]\n");
        g_string_append_printf(out, "%s\n", nl);
    }
    g_file_set_contents(path, out->str, -1, NULL);
    g_strfreev(lines); g_free(contents); g_free(sk); g_free(nl);
    g_string_free(out, true);
}

typedef struct {
    GtkWindow *parent;
    GtkWidget *entry;
    GtkWidget *preview;
} ClockPropCtx;

static void on_fmt_entry_changed(GtkEditable *e, gpointer data) {
    GtkWidget *preview = data;
    const char *fmt = gtk_editable_get_text(e);
    time_t now = time(NULL);
    char buf[128];
    strftime(buf, sizeof(buf), fmt, localtime(&now));
    gtk_label_set_text(GTK_LABEL(preview), buf);
}

static void on_clock_apply(GtkButton *btn, gpointer data) {
    (void)btn;
    ClockPropCtx *ctx = data;
    const char *fmt = gtk_editable_get_text(GTK_EDITABLE(ctx->entry));
    write_clock_str("format", fmt);
    ipc_call("org.obwl.Panel", "/org/obwl/Panel", "org.obwl.Panel", "Reload", NULL);
    gtk_window_destroy(ctx->parent);
}

static void clock_prop_ctx_free(gpointer p, GClosure *c) { (void)c; g_free(p); }

static void clock_properties(GtkWindow *parent, const char *module_name) {
    (void)module_name;

    toml_table_t *cfg     = config_load(config_path("panel.toml"));
    toml_table_t *modules = cfg ? config_table(cfg, "modules") : NULL;
    toml_table_t *clkcfg  = modules ? toml_table_in(modules, "clock") : NULL;
    const char   *cur_fmt = config_str(clkcfg, "format", "%a %b %-d \xc2\xb7 %H:%M");

    GtkWidget *dlg = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(dlg), "Clock Properties");
    gtk_window_set_transient_for(GTK_WINDOW(dlg), parent);
    gtk_window_set_modal(GTK_WINDOW(dlg), true);
    gtk_window_set_default_size(GTK_WINDOW(dlg), 360, -1);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dlg), true);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_widget_set_margin_start(vbox, 20);
    gtk_widget_set_margin_end(vbox, 20);
    gtk_widget_set_margin_top(vbox, 20);
    gtk_widget_set_margin_bottom(vbox, 20);

    GtkWidget *lbl = gtk_label_new("Time format string (strftime)");
    gtk_widget_set_halign(lbl, GTK_ALIGN_START);
    gtk_widget_add_css_class(lbl, "heading");
    gtk_box_append(GTK_BOX(vbox), lbl);

    GtkWidget *entry = gtk_entry_new();
    gtk_editable_set_text(GTK_EDITABLE(entry), cur_fmt);
    gtk_box_append(GTK_BOX(vbox), entry);

    GtkWidget *preview = gtk_label_new("");
    gtk_widget_add_css_class(preview, "dim-label");
    gtk_widget_set_halign(preview, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(vbox), preview);

    {
        time_t now = time(NULL);
        char buf[128];
        strftime(buf, sizeof(buf), cur_fmt, localtime(&now));
        gtk_label_set_text(GTK_LABEL(preview), buf);
    }
    g_signal_connect(entry, "changed", G_CALLBACK(on_fmt_entry_changed), preview);

    GtkWidget *hint = gtk_label_new(
        "Common tokens: %H:%M  %I:%M %p  %a %b %-d  %Y");
    gtk_widget_add_css_class(hint, "caption");
    gtk_widget_add_css_class(hint, "dim-label");
    gtk_widget_set_halign(hint, GTK_ALIGN_START);
    gtk_label_set_wrap(GTK_LABEL(hint), true);
    gtk_box_append(GTK_BOX(vbox), hint);

    GtkWidget *btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btn_row, GTK_ALIGN_END);
    GtkWidget *cancel = gtk_button_new_with_label("Cancel");
    GtkWidget *apply  = gtk_button_new_with_label("Apply");
    gtk_widget_add_css_class(apply, "suggested-action");
    g_signal_connect_swapped(cancel, "clicked",
        G_CALLBACK(gtk_window_destroy), dlg);
    gtk_box_append(GTK_BOX(btn_row), cancel);
    gtk_box_append(GTK_BOX(btn_row), apply);
    gtk_box_append(GTK_BOX(vbox), btn_row);

    ClockPropCtx *ctx = g_new0(ClockPropCtx, 1);
    ctx->parent  = GTK_WINDOW(dlg);
    ctx->entry   = entry;
    ctx->preview = preview;
    g_signal_connect_data(apply, "clicked",
        G_CALLBACK(on_clock_apply), ctx,
        clock_prop_ctx_free, 0);

    gtk_window_set_child(GTK_WINDOW(dlg), vbox);
    gtk_window_present(GTK_WINDOW(dlg));
    config_free(cfg);
}

const ObwlModule module_clock = {
    .name       = "clock",
    .build      = clock_build,
    .properties = clock_properties,
};
