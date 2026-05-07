#include <gtk/gtk.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <polkitagent/polkitagent.h>
#include <polkit/polkit.h>
#include <string.h>

#include "../common/log.h"

/* polkit authentication agent.
 * subclasses PolkitAgentListener and shows a GTK4 dialog when
 * an app needs elevated privileges.
 * this is what makes "pkexec <command>" show a password prompt. */

// forward declarations
G_DECLARE_FINAL_TYPE(ObwlPolkitAgent, obwl_polkit_agent, OBWL, POLKIT_AGENT, PolkitAgentListener)

struct _ObwlPolkitAgent {
    PolkitAgentListener parent;
};

G_DEFINE_TYPE(ObwlPolkitAgent, obwl_polkit_agent, POLKIT_AGENT_TYPE_LISTENER)

typedef struct {
    GtkWindow        *dialog;
    GtkWidget        *password_entry;
    GtkWidget        *error_label;
    PolkitAgentSession *session;
    GSimpleAsyncResult *result;
} AuthDialog;

static void on_session_request(PolkitAgentSession *session,
    const char *request, gboolean echo_on, gpointer data)
{
    (void)session; (void)request;
    AuthDialog *dlg = data;

    // just put focus on the password entry - the request text is the prompt
    gtk_widget_grab_focus(dlg->password_entry);
    gtk_password_entry_set_show_peek_icon(
        GTK_PASSWORD_ENTRY(dlg->password_entry), !echo_on);
}

static void on_session_show_error(PolkitAgentSession *session,
    const char *text, gpointer data)
{
    (void)session;
    AuthDialog *dlg = data;
    gtk_label_set_text(GTK_LABEL(dlg->error_label), text);
}

static void on_session_completed(PolkitAgentSession *session,
    gboolean authorized, gpointer data)
{
    (void)session;
    AuthDialog *dlg = data;

    if (authorized) {
        gtk_window_destroy(dlg->dialog);
        g_simple_async_result_complete(dlg->result);
    } else {
        gtk_label_set_text(GTK_LABEL(dlg->error_label), "Authentication failed");
        gtk_editable_set_text(GTK_EDITABLE(dlg->password_entry), "");
        gtk_widget_grab_focus(dlg->password_entry);
    }
}

static void on_unlock_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AuthDialog *dlg = data;

    const char *password = gtk_editable_get_text(GTK_EDITABLE(dlg->password_entry));
    polkit_agent_session_response(dlg->session, password);
}

static void on_cancel_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    AuthDialog *dlg = data;

    polkit_agent_session_cancel(dlg->session);
    gtk_window_destroy(dlg->dialog);
    g_simple_async_result_set_error(dlg->result,
        G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled by user");
    g_simple_async_result_complete(dlg->result);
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
    (void)listener; (void)action_id; (void)icon_name;
    (void)details; (void)cancellable;

    AuthDialog *dlg = g_new0(AuthDialog, 1);

    dlg->result = g_simple_async_result_new(G_OBJECT(listener),
        callback, user_data, obwl_polkit_agent_initiate_authentication);

    // use the first identity (usually the current user)
    PolkitIdentity *identity = identities ? identities->data : NULL;

    dlg->session = polkit_agent_session_new(identity, cookie);
    g_signal_connect(dlg->session, "request",       G_CALLBACK(on_session_request),    dlg);
    g_signal_connect(dlg->session, "show-error",    G_CALLBACK(on_session_show_error),  dlg);
    g_signal_connect(dlg->session, "completed",     G_CALLBACK(on_session_completed),   dlg);
    polkit_agent_session_initiate(dlg->session);

    // build the dialog
    dlg->dialog = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(dlg->dialog, "Authentication Required");
    gtk_window_set_modal(dlg->dialog, true);
    gtk_window_set_resizable(dlg->dialog, false);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(box,   20);
    gtk_widget_set_margin_end(box,     20);
    gtk_widget_set_margin_top(box,     20);
    gtk_widget_set_margin_bottom(box,  20);

    // lock icon + message
    GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    GtkWidget *lock_icon = gtk_image_new_from_icon_name("dialog-password-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(lock_icon), 48);
    gtk_box_append(GTK_BOX(header), lock_icon);

    GtkWidget *msg_label = gtk_label_new(message);
    gtk_label_set_wrap(GTK_LABEL(msg_label), true);
    gtk_label_set_max_width_chars(GTK_LABEL(msg_label), 40);
    gtk_widget_set_halign(msg_label, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(header), msg_label);
    gtk_box_append(GTK_BOX(box), header);

    // password entry
    dlg->password_entry = gtk_password_entry_new();
    gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(dlg->password_entry), true);
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed",
        G_CALLBACK(on_unlock_clicked), dlg);
    gtk_widget_add_controller(dlg->password_entry, key);
    gtk_box_append(GTK_BOX(box), dlg->password_entry);

    // error label
    dlg->error_label = gtk_label_new("");
    gtk_widget_add_css_class(dlg->error_label, "error");
    gtk_widget_set_halign(dlg->error_label, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(box), dlg->error_label);

    // buttons
    GtkWidget *btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(btn_row, GTK_ALIGN_END);

    GtkWidget *cancel_btn = gtk_button_new_with_label("Cancel");
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_cancel_clicked), dlg);
    gtk_box_append(GTK_BOX(btn_row), cancel_btn);

    GtkWidget *auth_btn = gtk_button_new_with_label("Authenticate");
    gtk_widget_add_css_class(auth_btn, "suggested-action");
    g_signal_connect(auth_btn, "clicked", G_CALLBACK(on_unlock_clicked), dlg);
    gtk_box_append(GTK_BOX(btn_row), auth_btn);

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
    return !g_simple_async_result_propagate_error(G_SIMPLE_ASYNC_RESULT(result), error);
}

static void obwl_polkit_agent_class_init(ObwlPolkitAgentClass *klass) {
    PolkitAgentListenerClass *listener_class = POLKIT_AGENT_LISTENER_CLASS(klass);
    listener_class->initiate_authentication        = obwl_polkit_agent_initiate_authentication;
    listener_class->initiate_authentication_finish = obwl_polkit_agent_initiate_authentication_finish;
}

static void obwl_polkit_agent_init(ObwlPolkitAgent *self) {
    (void)self;
}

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

    // we don't need a full GtkApplication here since we're not showing
    // persistent UI - just individual dialogs
    gtk_init();

    ObwlPolkitAgent *agent = obwl_polkit_agent_new();

    // register ourselves as the polkit agent for this session
    GError *err = NULL;
    PolkitSubject *subject = polkit_unix_session_new_for_process_sync(
        getpid(), NULL, &err);

    if (!subject || err) {
        log_error("failed to get session subject: %s",
            err ? err->message : "unknown");
        if (err) g_error_free(err);
        return 1;
    }

    gpointer handle = polkit_agent_listener_register(
        POLKIT_AGENT_LISTENER(agent),
        POLKIT_AGENT_REGISTER_FLAGS_NONE,
        subject,
        NULL, NULL, &err);

    g_object_unref(subject);

    if (!handle || err) {
        log_error("failed to register polkit agent: %s",
            err ? err->message : "unknown");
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
