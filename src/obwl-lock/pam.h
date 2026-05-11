#pragma once

#include <stdbool.h>
#include <glib.h>

/* PAM authentication helpers.
 * the actual PAM conversation runs on a worker thread since it blocks.
 * the callback fires on the main thread via g_idle_add. */

typedef void (*PamResultCb)(bool success, gpointer data);

// authenticate user - cb is called on the main thread when done
void pam_auth_async(const char *username, const char *password,
    PamResultCb cb, gpointer data);
