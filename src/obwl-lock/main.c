#include <gtk/gtk.h>
#include <gtk4-layer-shell/gtk4-session-lock.h>
#include <glib-unix.h>
#include <pwd.h>
#include <unistd.h>
#include <string.h>

#include "pam.h"
#include "../common/log.h"

// lock surfaces live on gtk's own connection so the compositor shows them

typedef struct {
    GtkApplication *app;
    GtkSessionLockInstance *lock;
    bool auth_pending;
} LockState;

static LockState *g_state = NULL;

/* stays dark whatever the theme but the accent ring and error color come
 * from it so the lock screen still feels like the rest of the session */
static const char LOCK_CSS[] =
    "window.lock {"
    "  background-color: rgb(10, 10, 12);"
    "  border: none;"
    "}"
    ".lock-time {"
    "  font-size: 6rem;"
    "  font-weight: 200;"
    "  color: rgba(255, 255, 255, 0.95);"
    "  letter-spacing: -2px;"
    "}"
    ".lock-date {"
    "  font-size: 1.07rem;"
    "  font-weight: 500;"
    "  color: rgba(255, 255, 255, 0.45);"
    "  letter-spacing: 0.5px;"
    "}"
    ".lock-user {"
    "  font-size: 1.07rem;"
    "  font-weight: 600;"
    "  color: rgba(255, 255, 255, 0.70);"
    "}"
    ".lock-entry {"
    "  background-color: rgba(255, 255, 255, 0.08);"
    "  color: rgba(255, 255, 255, 0.92);"
    "  caret-color: @theme_selected_bg_color;"
    "  border: 1px solid rgba(255, 255, 255, 0.10);"
    "  border-radius: 22px;"
    "  padding: 11px 18px;"
    "  font-size: 1rem;"
    "}"
    ".lock-entry:focus-within {"
    "  border-color: @theme_selected_bg_color;"
    "  background-color: rgba(255, 255, 255, 0.11);"
    "}"
    ".lock-error {"
    "  color: @error_color;"
    "  font-size: 0.86rem;"
    "  font-weight: 500;"
    "}"
    ".lock-btn {"
    "  background-color: rgba(255, 255, 255, 0.10);"
    "  color: rgba(255, 255, 255, 0.90);"
    "  border: none;"
    "  border-radius: 22px;"
    "  padding: 11px 18px;"
    "  font-size: 1rem;"
    "  font-weight: 600;"
    "}"
    ".lock-btn:hover {"
    "  background-color: @theme_selected_bg_color;"
    "  color: @theme_selected_fg_color;"
    "}";

typedef struct {
    GtkWidget *entry;
    GtkWidget *error_label;
    GtkWidget *unlock_btn;
    GtkWindow *win;
} LockUI;

static void on_auth_done(bool success, gpointer data) {
    LockUI *ui = data;
    g_state->auth_pending = false;
    if (success) {
        log_info("unlock successful");
        gtk_session_lock_instance_unlock(g_state->lock);
        return;
    }
    gtk_label_set_text(GTK_LABEL(ui->error_label), "Incorrect password");
    gtk_editable_set_text(GTK_EDITABLE(ui->entry), "");
    gtk_widget_grab_focus(ui->entry);
    gtk_widget_set_sensitive(ui->unlock_btn, true);
}

static void attempt_unlock(LockUI *ui) {
    if (g_state->auth_pending) return;

    const char *password = gtk_editable_get_text(GTK_EDITABLE(ui->entry));
    if (!password || !*password) return;

    g_state->auth_pending = true;
    gtk_widget_set_sensitive(ui->unlock_btn, false);
    gtk_label_set_text(GTK_LABEL(ui->error_label), "");

    struct passwd *pw = getpwuid(getuid());
    const char *user = pw ? pw->pw_name : "user";

    pam_auth_async(user, password, on_auth_done, ui);
}

static void on_unlock_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    attempt_unlock(data);
}

// the inner text eats enter before a key controller on the wrapper sees it
static void on_entry_activate(GtkPasswordEntry *e, gpointer data) {
    attempt_unlock(data);
}

static gboolean update_clock(gpointer label) {
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char buf[32];
    strftime(buf, sizeof(buf), "%H:%M", tm);
    gtk_label_set_text(GTK_LABEL(label), buf);
    return G_SOURCE_CONTINUE;
}

static GtkWindow *build_lock_window(GtkApplication *app) {
    GtkWindow *win = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_decorated(win, false);
    gtk_widget_add_css_class(GTK_WIDGET(win), "lock");

    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_halign(outer, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(outer, GTK_ALIGN_CENTER);

    GtkWidget *time_label = gtk_label_new("00:00");
    gtk_widget_add_css_class(time_label, "lock-time");
    gtk_box_append(GTK_BOX(outer), time_label);

    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char datebuf[64];
    strftime(datebuf, sizeof(datebuf), "%A, %B %-d", tm);
    GtkWidget *date_label = gtk_label_new(datebuf);
    gtk_widget_add_css_class(date_label, "lock-date");
    gtk_widget_set_margin_bottom(date_label, 48);
    gtk_box_append(GTK_BOX(outer), date_label);

    struct passwd *pw = getpwuid(getuid());
    GtkWidget *user_label = gtk_label_new(pw ? pw->pw_name : "user");
    gtk_widget_add_css_class(user_label, "lock-user");
    gtk_widget_set_margin_bottom(user_label, 12);
    gtk_box_append(GTK_BOX(outer), user_label);

    LockUI *ui = g_new0(LockUI, 1);
    ui->win = win;

    ui->entry = gtk_password_entry_new();
    gtk_widget_add_css_class(ui->entry, "lock-entry");
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(ui->entry), true);
    gtk_widget_set_size_request(ui->entry, 280, -1);
    gtk_widget_set_margin_bottom(ui->entry, 8);

    g_signal_connect(ui->entry, "activate", G_CALLBACK(on_entry_activate), ui);
    gtk_box_append(GTK_BOX(outer), ui->entry);

    ui->error_label = gtk_label_new("");
    gtk_widget_add_css_class(ui->error_label, "lock-error");
    gtk_widget_set_margin_bottom(ui->error_label, 8);
    gtk_box_append(GTK_BOX(outer), ui->error_label);

    ui->unlock_btn = gtk_button_new_with_label("Unlock");
    gtk_widget_add_css_class(ui->unlock_btn, "lock-btn");
    gtk_widget_set_size_request(ui->unlock_btn, 280, -1);
    g_signal_connect(ui->unlock_btn, "clicked", G_CALLBACK(on_unlock_clicked), ui);
    gtk_box_append(GTK_BOX(outer), ui->unlock_btn);

    gtk_window_set_child(win, outer);

    update_clock(time_label);
    g_timeout_add_seconds(30, update_clock, time_label);

    gtk_widget_grab_focus(ui->entry);

    return win;
}

static void on_monitor(GtkSessionLockInstance *lock, GdkMonitor *monitor, gpointer data) {
    gtk_session_lock_instance_assign_window_to_monitor(lock, build_lock_window(data), monitor);
}

static void on_locked(GtkSessionLockInstance *lock, gpointer data) {
    log_info("session locked");
}

// another locker or no ext-session-lock so nothing to show
static void on_failed(GtkSessionLockInstance *lock, gpointer app) {
    log_error("could not acquire the session lock");
    g_application_quit(G_APPLICATION(app));
}

static void on_unlocked(GtkSessionLockInstance *lock, gpointer app) {
    g_application_quit(G_APPLICATION(app));
}

static void app_activate(GtkApplication *app, gpointer data) {
    // a second lock request while locked just lands here again
    if (g_state) return;
    g_state = g_new0(LockState, 1);
    g_state->app = app;

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, LOCK_CSS);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    g_state->lock = gtk_session_lock_instance_new();
    g_signal_connect(g_state->lock, "monitor", G_CALLBACK(on_monitor), app);
    g_signal_connect(g_state->lock, "locked", G_CALLBACK(on_locked), app);
    g_signal_connect(g_state->lock, "failed", G_CALLBACK(on_failed), app);
    g_signal_connect(g_state->lock, "unlocked", G_CALLBACK(on_unlocked), app);
    g_application_hold(G_APPLICATION(app));
    gtk_session_lock_instance_lock(g_state->lock);
}

// killing the locker must not unlock since the compositor holds the lock
static gboolean on_sigterm(gpointer app) {
    if (g_state && gtk_session_lock_instance_is_locked(g_state->lock)) {
        log_warn("SIGTERM while locked, ignoring");
        return G_SOURCE_CONTINUE;
    }
    g_application_quit(G_APPLICATION(app));
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    obwl_log_init("lock", LOG_INFO);
    GtkApplication *app = gtk_application_new("org.obwl.Lock", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
    g_unix_signal_add(SIGTERM, on_sigterm, app);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
