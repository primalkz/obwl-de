#pragma once

#include <stdbool.h>
#include <glib.h>

typedef struct Child Child;

typedef struct {
    const char *name;     // for logging
    const char *argv[8];  // NULL-terminated command + args
    bool        respawn;  // should we restart this if it crashes?
} ChildSpec;

// spawn and supervise a set of children
// respawn_cb is called when a child exits unexpectedly (optional)
void supervise_start(const ChildSpec *specs, int n_specs);

// send SIGTERM to all children and wait up to timeout_ms
void supervise_stop(int timeout_ms);
