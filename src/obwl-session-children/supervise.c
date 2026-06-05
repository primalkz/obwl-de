#include "supervise.h"
#include "../common/log.h"

#include <glib-unix.h>
#include <sys/wait.h>
#include <signal.h>
#include <string.h>
#include <errno.h>

struct Child {
    ChildSpec spec;
    GPid      pid;
    int       crash_count;
    guint64   last_crash_us;
    guint     watch_id;
    guint     respawn_timer;
};

static GList *g_children = NULL;

static void spawn_child(Child *c);  // forward

static guint respawn_delay(int crash_count) {
    // exponential backoff: 1s, 2s, 4s, 8s, cap at 30s
    guint delay = 1u << MIN(crash_count, 5);
    return MIN(delay, 30u);
}

static gboolean do_respawn(gpointer data) {
    Child *c = data;
    c->respawn_timer = 0;
    log_info("respawning %s", c->spec.name);
    spawn_child(c);
    return G_SOURCE_REMOVE;
}

static void on_child_exit(GPid pid, gint status, gpointer data) {
    (void)pid;
    Child *c = data;
    c->pid      = 0;
    c->watch_id = 0;
    g_spawn_close_pid(pid);

    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        log_info("%s exited cleanly", c->spec.name);
        return;
    }

    log_warn("%s crashed (status=%d)", c->spec.name, status);

    if (!c->spec.respawn) return;

    // give up if it's crashing too fast (5 times in 60s)
    guint64 now = g_get_monotonic_time();
    if (now - c->last_crash_us < 60 * G_USEC_PER_SEC)
        c->crash_count++;
    else
        c->crash_count = 1;

    c->last_crash_us = now;

    if (c->crash_count >= 5) {
        log_error("%s crashed 5 times in 60s - giving up", c->spec.name);
        return;
    }

    guint delay = respawn_delay(c->crash_count);
    log_info("will respawn %s in %us", c->spec.name, delay);
    c->respawn_timer = g_timeout_add_seconds(delay, do_respawn, c);
}

static void spawn_child(Child *c) {
    GError *err = NULL;
    // build argv from the const array (g_spawn needs char**)
    char *argv[8] = {0};
    int argc = 0;
    while (c->spec.argv[argc] && argc < 7) {
        argv[argc] = (char *)c->spec.argv[argc];
        argc++;
    }

    gboolean ok = g_spawn_async(NULL, argv, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD,
        NULL, NULL, &c->pid, &err);

    if (!ok) {
        log_error("failed to spawn %s: %s", c->spec.name,
            err ? err->message : "unknown");
        if (err) g_error_free(err);
        return;
    }

    c->watch_id = g_child_watch_add(c->pid, on_child_exit, c);
    log_info("started %s (pid=%d)", c->spec.name, (int)c->pid);
}

void supervise_start(const ChildSpec *specs, int n_specs) {
    for (int i = 0; i < n_specs; i++) {
        Child *c = g_new0(Child, 1);
        c->spec = specs[i];
        g_children = g_list_append(g_children, c);
        spawn_child(c);
    }
}

void supervise_stop(int timeout_ms) {
    // send SIGTERM to everyone
    for (GList *l = g_children; l; l = l->next) {
        Child *c = l->data;
        if (c->respawn_timer) {
            g_source_remove(c->respawn_timer);
            c->respawn_timer = 0;
        }
        if (c->pid > 0) {
            kill(c->pid, SIGTERM);
        }
    }

    // spin the event loop until all children are gone or timeout
    gint64 deadline = g_get_monotonic_time() + timeout_ms * 1000LL;
    while (g_children && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, false);
        // check if all pids are gone
        bool all_done = true;
        for (GList *l = g_children; l; l = l->next) {
            Child *c = l->data;
            if (c->pid > 0) { all_done = false; break; }
        }
        if (all_done) break;
        g_usleep(50000);
    }

    // sigkill anything that ignored sigterm
    for (GList *l = g_children; l; l = l->next) {
        Child *c = l->data;
        if (c->pid > 0) {
            log_warn("killing %s (pid=%d)", c->spec.name, (int)c->pid);
            kill(c->pid, SIGKILL);
        }
    }
}
