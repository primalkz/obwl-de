#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE

#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <polkitagent/polkitagent.h>
#include <polkit/polkit.h>
#include <string.h>
#include <unistd.h>

#include "../common/log.h"

/* polkit agent showing a GTK4 password dialog. GTask rather than the
 * deprecated GSimpleAsyncResult */

static const char POLKIT_CSS[] =
    ".polkit-message {"
    "  font-size: 0.93rem;"
    "  font-weight: 600;"
    "}"
    ".polkit-action {"
    "  font-size: 0.79rem;"
    "  opacity: 0.50;"
    "}"
    ".polkit-entry {"
    "  border-radius: 20px;"
    "  padding: 9px 16px;"
    "}"
    ".polkit-entry:focus-within {"
    "  border-color: @theme_selected_bg_color;"
    "}"
    ".polkit-error {"
    "  color: @error_color;"
    "  font-size: 0.86rem;"
    "  font-weight: 500;"
    "}";

G_DECLARE_FINAL_TYPE(ObwlPolkitAgent, obwl_polkit_agent, OBWL, POLKIT_AGENT, PolkitAgentListener)

struct _ObwlPolkitAgent {
    PolkitAgentListener parent;
};

G_DEFINE_TYPE(ObwlPolkitAgent, obwl_polkit_agent, POLKIT_AGENT_TYPE_LISTENER)

typedef struct {
    GtkWindow          *dialog;
    GtkWidget          *password_entry;
    GtkWidget          *error_label;
    GtkWidget          *auth_btn;
    PolkitAgentSession *session;
    GTask              *task;
} AuthDialog;

static void auth_dialog_free(AuthDialog *dlg) {
    if (dlg->session)
        g_object_unref(dlg->session);
    g_free(dlg);
}

static void on_session_request(PolkitAgentSession *session,
    const char *request, gboolean echo_on, gpointer data)
{
    (void)session; (void)request;
    AuthDialog *dlg = data;
    gtk_password_entry_set_show_peek_icon(
        GTK_PASSWORD_ENTRY(dlg->password_entry), !echo_on);
    gtk_widget_grab_focus(dlg->password_entry);
}

static void on_session_show_error(PolkitAgentSession *session,
    const char *text, gpointer data)
{
    (void)session;
    AuthDialog *dlg = data;
    gtk_label_set_text(GTK_LABEL(dlg->error_label), text);
    gtk_widget_set_sensitive(dlg->auth_btn, true);
}

static void on_session_completed(PolkitAgentSession *session,
    gboolean authorized, gpointer data)
{
    (void)session;
    AuthDialog *dlg = data;

    if (authorized) {
        gtk_window_destroy(dlg->dialog);
        g_task_return_boolean(dlg->task, true);
        g_object_unref(dlg->task);
        auth_dialog_free(dlg);
    } else {
        gtk_label_set_text(GTK_LABEL(dlg->error_label), "Authentication failed");
        gtk_editable_set_text(GTK_EDITABLE(dlg->password_entry), "");
        gtk_widget_grab_focus(dlg->password_entry);
        gtk_widget_set_sensitive(dlg->auth_btn, true);
    }
}

static void attempt_auth(AuthDialog *dlg) {
    const char *pw = gtk_editable_get_text(GTK_EDITABLE(dlg->password_entry));
    if (!pw || !*pw) return;
    gtk_widget_set_sensitive(dlg->auth_btn, false);
    gtk_label_set_text(GTK_LABEL(dlg->error_label), "");
    polkit_agent_session_response(dlg->session, pw);
}

static void on_auth_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    attempt_auth(data);
}

static gboolean on_entry_key(GtkEventControllerKey *ctrl,
    guint keyval, guint keycode, GdkModifierType mods, gpointer data)
{
    (void)ctrl; (void)keycode; (void)mods;
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        attempt_auth(data);
        return GDK_EVENT_STOP;
    }
    return GDK_EVENT_PROPAGATE;
}

static void on_cancel_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AuthDialog *dlg = data;
    polkit_agent_session_cancel(dlg->session);
    gtk_window_destroy(dlg->dialog);
    g_task_return_new_error(dlg->task,
        G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled by user");
    g_object_unref(dlg->task);
    auth_dialog_free(dlg);
}

static void obwl_polkit_agent_initiate_authentication(
    PolkitAgentListener *listener,
    const char *action_id,
    const char *message,
    const char *icon_name,
    PolkitDetails *details,
    const char *cookie,
    GList *identities,
    GCancellable *cancellable,
    GAsyncReadyCallback callback,
    gpointer user_data)
{
    (void)icon_name; (void)details;

    AuthDialog *dlg = g_new0(AuthDialog, 1);
    dlg->task = g_task_new(listener, cancellable, callback, user_data);

    PolkitIdentity *identity = identities ? identities->data : NULL;
    dlg->session = polkit_agent_session_new(identity, cookie);
    g_signal_connect(dlg->session, "request",    G_CALLBACK(on_session_request),    dlg);
    g_signal_connect(dlg->session, "show-error", G_CALLBACK(on_session_show_error), dlg);
    g_signal_connect(dlg->session, "completed",  G_CALLBACK(on_session_completed),  dlg);
    polkit_agent_session_initiate(dlg->session);

    dlg->dialog = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(dlg->dialog, "Authentication Required");
    gtk_window_set_modal(dlg->dialog, true);
    gtk_window_set_resizable(dlg->dialog, false);

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, POLKIT_CSS);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_start(box,   24);
    gtk_widget_set_margin_end(box,     24);
    gtk_widget_set_margin_top(box,     22);
    gtk_widget_set_margin_bottom(box,  22);

    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    GtkWidget *lock_icon = gtk_image_new_from_icon_name("dialog-password-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(lock_icon), 48);
    gtk_widget_set_valign(lock_icon, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(header), lock_icon);

    GtkWidget *text_col = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *msg = gtk_label_new(message);
    gtk_widget_add_css_class(msg, "polkit-message");
    gtk_label_set_wrap(GTK_LABEL(msg), true);
    gtk_label_set_max_width_chars(GTK_LABEL(msg), 40);
    gtk_widget_set_halign(msg, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(text_col), msg);

    if (action_id && *action_id) {
        GtkWidget *action_lbl = gtk_label_new(action_id);
        gtk_widget_add_css_class(action_lbl, "polkit-action");
        gtk_label_set_ellipsize(GTK_LABEL(action_lbl), PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_max_width_chars(GTK_LABEL(action_lbl), 44);
        gtk_widget_set_halign(action_lbl, GTK_ALIGN_START);
        gtk_box_append(GTK_BOX(text_col), action_lbl);
    }
    gtk_box_append(GTK_BOX(header), text_col);
    gtk_box_append(GTK_BOX(box), header);

    dlg->password_entry = gtk_password_entry_new();
    gtk_widget_add_css_class(dlg->password_entry, "polkit-entry");
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(dlg->password_entry), true);
    gtk_widget_set_size_request(dlg->password_entry, 300, -1);

    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_entry_key), dlg);
    gtk_widget_add_controller(dlg->password_entry, key);
    gtk_box_append(GTK_BOX(box), dlg->password_entry);

    dlg->error_label = gtk_label_new("");
    gtk_widget_add_css_class(dlg->error_label, "polkit-error");
    gtk_widget_set_halign(dlg->error_label, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), dlg->error_label);

    GtkWidget *btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btn_row, GTK_ALIGN_END);

    GtkWidget *cancel_btn = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_cancel_clicked), dlg);
    gtk_box_append(GTK_BOX(btn_row), cancel_btn);

    dlg->auth_btn = gtk_button_new_with_label("Authenticate");
    gtk_widget_add_css_class(dlg->auth_btn, "suggested-action");
    g_signal_connect(dlg->auth_btn, "clicked", G_CALLBACK(on_auth_clicked), dlg);
    gtk_box_append(GTK_BOX(btn_row), dlg->auth_btn);

    gtk_box_append(GTK_BOX(box), btn_row);
    gtk_window_set_child(dlg->dialog, box);
    gtk_window_present(dlg->dialog);
}

static gboolean obwl_polkit_agent_initiate_authentication_finish(
    PolkitAgentListener *listener,
    GAsyncResult *result,
    GError **error)
{
    (void)listener;
    return g_task_propagate_boolean(G_TASK(result), error);
}

static void obwl_polkit_agent_class_init(ObwlPolkitAgentClass *klass) {
    PolkitAgentListenerClass *lc = POLKIT_AGENT_LISTENER_CLASS(klass);
    lc->initiate_authentication        = obwl_polkit_agent_initiate_authentication;
    lc->initiate_authentication_finish = obwl_polkit_agent_initiate_authentication_finish;
}

static void obwl_polkit_agent_init(ObwlPolkitAgent *self) { (void)self; }

static ObwlPolkitAgent *obwl_polkit_agent_new(void) {
    return g_object_new(obwl_polkit_agent_get_type(), NULL);
}

static gboolean on_sigterm(gpointer loop) {
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;
    obwl_log_init("polkit", LOG_INFO);

    gtk_init();

    ObwlPolkitAgent *agent = obwl_polkit_agent_new();

    GError *err = NULL;
    PolkitSubject *subject = polkit_unix_session_new_for_process_sync(
        getpid(), NULL, &err);

    if (!subject) {
        log_error("get session subject: %s", err ? err->message : "unknown");
        if (err) g_error_free(err);
        return 1;
    }

    gpointer handle = polkit_agent_listener_register(
        POLKIT_AGENT_LISTENER(agent),
        POLKIT_AGENT_REGISTER_FLAGS_NONE,
        subject, NULL, NULL, &err);

    g_object_unref(subject);

    if (!handle) {
        log_error("register polkit agent: %s", err ? err->message : "unknown");
        if (err) g_error_free(err);
        return 1;
    }

    log_info("polkit agent registered");

    GMainLoop *loop = g_main_loop_new(NULL, false);
    g_unix_signal_add(SIGTERM, on_sigterm, loop);
    g_unix_signal_add(SIGINT,  on_sigterm, loop);
    g_main_loop_run(loop);

    polkit_agent_listener_unregister(handle);
    g_main_loop_unref(loop);
    g_object_unref(agent);
    return 0;
}
