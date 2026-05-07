#include "pam.h"
#include "../common/log.h"

#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>
#include <glib.h>

typedef struct {
    char       *username;
    char       *password;
    PamResultCb cb;
    gpointer    data;
    bool        result;
} PamTask;

// pam conversation callback
static int pam_conv_fn(int num_msg, const struct pam_message **msg,
    struct pam_response **resp, void *appdata_ptr)
{
    const char *password = appdata_ptr;

    *resp = calloc(num_msg, sizeof(struct pam_response));
    if (!*resp) return PAM_BUF_ERR;

    for (int i = 0; i < num_msg; i++) {
        if (msg[i]->msg_style == PAM_PROMPT_ECHO_OFF
            || msg[i]->msg_style == PAM_PROMPT_ECHO_ON)
        {
            (*resp)[i].resp = strdup(password);
        }
    }

    return PAM_SUCCESS;
}

static gboolean deliver_result(gpointer data) {
    PamTask *task = data;
    task->cb(task->result, task->data);
    g_free(task->username);
    g_free(task->password);
    g_free(task);
    return G_SOURCE_REMOVE;
}

static void pam_thread(gpointer data, gpointer pool) {
    (void)pool;
    PamTask *task = data;

    struct pam_conv conv = {
        .conv        = pam_conv_fn,
        .appdata_ptr = task->password,
    };

    pam_handle_t *pamh = NULL;
    int ret = pam_start("login", task->username, &conv, &pamh);
    if (ret != PAM_SUCCESS) {
        log_error("pam_start failed: %s", pam_strerror(pamh, ret));
        task->result = false;
        goto done;
    }

    ret = pam_authenticate(pamh, 0);
    if (ret != PAM_SUCCESS) {
        log_debug("pam auth failed: %s", pam_strerror(pamh, ret));
        task->result = false;
    } else {
        task->result = true;
        log_info("pam auth succeeded");
    }

    pam_end(pamh, ret);

done:
    // deliver result on main thread
    g_idle_add(deliver_result, task);
}

void pam_auth_async(const char *username, const char *password,
    PamResultCb cb, gpointer data)
{
    PamTask *task = g_new0(PamTask, 1);
    task->username = g_strdup(username);
    task->password = g_strdup(password);
    task->cb       = cb;
    task->data     = data;

    // use a thread pool to avoid spinning up a new thread per attempt
    static GThreadPool *pool = NULL;
    if (!pool)
        pool = g_thread_pool_new(pam_thread, NULL, 1, false, NULL);

    g_thread_pool_push(pool, task, NULL);
}
