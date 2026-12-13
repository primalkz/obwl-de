#include "displays.h"
#include "wlr-output-management-unstable-v1-client-protocol.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wayland-client.h>

typedef struct {
    struct zwlr_output_mode_v1 *proxy;
    int32_t w, h, refresh;
    bool preferred;
} Mode;

typedef struct {
    struct zwlr_output_head_v1 *proxy;
    char *name, *desc;
    bool enabled;
    double scale;
    int32_t x, y, transform;
    struct zwlr_output_mode_v1 *cur_mode;
    GPtrArray *modes;  // Mode *
} Head;

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct zwlr_output_manager_v1 *mgr;
    uint32_t mgr_ver;
    uint32_t serial;
    bool got_done;
    int cfg_status;  // 0 pending 1 ok -1 fail
    GPtrArray *heads;  // Head *
} State;

static void mode_free(gpointer p) {
    Mode *m = p;
    if (m->proxy) wl_proxy_destroy((struct wl_proxy *)m->proxy);
    g_free(m);
}

static void head_free(gpointer p) {
    Head *h = p;
    g_free(h->name);
    g_free(h->desc);
    g_ptr_array_free(h->modes, true);
    if (h->proxy) wl_proxy_destroy((struct wl_proxy *)h->proxy);
    g_free(h);
}

static void on_mode_size(void *d, struct zwlr_output_mode_v1 *m, int32_t w, int32_t h) {
    (void)m;
    Mode *md = d; md->w = w; md->h = h;
}
static void on_mode_refresh(void *d, struct zwlr_output_mode_v1 *m, int32_t r) {
    (void)m;
    ((Mode *)d)->refresh = r;
}
static void on_mode_preferred(void *d, struct zwlr_output_mode_v1 *m) {
    (void)m;
    ((Mode *)d)->preferred = true;
}
static void on_mode_finished(void *d, struct zwlr_output_mode_v1 *m) { (void)d; (void)m; }

static const struct zwlr_output_mode_v1_listener mode_listener = {
    .size = on_mode_size,
    .refresh = on_mode_refresh,
    .preferred = on_mode_preferred,
    .finished = on_mode_finished,
};

static void on_head_name(void *d, struct zwlr_output_head_v1 *hd, const char *s) {
    (void)hd; Head *h = d; g_free(h->name); h->name = g_strdup(s);
}
static void on_head_desc(void *d, struct zwlr_output_head_v1 *hd, const char *s) {
    (void)hd; Head *h = d; g_free(h->desc); h->desc = g_strdup(s);
}
static void on_head_phys(void *d, struct zwlr_output_head_v1 *hd, int32_t w, int32_t h) {
    (void)d; (void)hd; (void)w; (void)h;
}
static void on_head_mode(void *d, struct zwlr_output_head_v1 *hd, struct zwlr_output_mode_v1 *m) {
    (void)hd;
    Head *h = d;
    Mode *md = g_new0(Mode, 1);
    md->proxy = m;
    g_ptr_array_add(h->modes, md);
    zwlr_output_mode_v1_add_listener(m, &mode_listener, md);
}
static void on_head_enabled(void *d, struct zwlr_output_head_v1 *hd, int32_t en) {
    (void)hd; ((Head *)d)->enabled = en != 0;
}
static void on_head_cur_mode(void *d, struct zwlr_output_head_v1 *hd, struct zwlr_output_mode_v1 *m) {
    (void)hd; ((Head *)d)->cur_mode = m;
}
static void on_head_pos(void *d, struct zwlr_output_head_v1 *hd, int32_t x, int32_t y) {
    (void)hd; Head *h = d; h->x = x; h->y = y;
}
static void on_head_transform(void *d, struct zwlr_output_head_v1 *hd, int32_t t) {
    (void)hd; ((Head *)d)->transform = t;
}
static void on_head_scale(void *d, struct zwlr_output_head_v1 *hd, wl_fixed_t s) {
    (void)hd; ((Head *)d)->scale = wl_fixed_to_double(s);
}
static void on_head_finished(void *d, struct zwlr_output_head_v1 *hd) { (void)d; (void)hd; }
static void on_head_make(void *d, struct zwlr_output_head_v1 *hd, const char *s) { (void)d; (void)hd; (void)s; }
static void on_head_model(void *d, struct zwlr_output_head_v1 *hd, const char *s) { (void)d; (void)hd; (void)s; }
static void on_head_serial(void *d, struct zwlr_output_head_v1 *hd, const char *s) { (void)d; (void)hd; (void)s; }
static void on_head_adaptive(void *d, struct zwlr_output_head_v1 *hd, uint32_t s) { (void)d; (void)hd; (void)s; }

static const struct zwlr_output_head_v1_listener head_listener = {
    .name = on_head_name,
    .description = on_head_desc,
    .physical_size = on_head_phys,
    .mode = on_head_mode,
    .enabled = on_head_enabled,
    .current_mode = on_head_cur_mode,
    .position = on_head_pos,
    .transform = on_head_transform,
    .scale = on_head_scale,
    .finished = on_head_finished,
    .make = on_head_make,
    .model = on_head_model,
    .serial_number = on_head_serial,
    .adaptive_sync = on_head_adaptive,
};

static void on_mgr_head(void *d, struct zwlr_output_manager_v1 *mgr, struct zwlr_output_head_v1 *hd) {
    (void)mgr;
    State *st = d;
    Head *h = g_new0(Head, 1);
    h->proxy = hd;
    h->scale = 1.0;
    h->modes = g_ptr_array_new_with_free_func(mode_free);
    g_ptr_array_add(st->heads, h);
    zwlr_output_head_v1_add_listener(hd, &head_listener, h);
}
static void on_mgr_done(void *d, struct zwlr_output_manager_v1 *mgr, uint32_t serial) {
    (void)mgr;
    State *st = d; st->serial = serial; st->got_done = true;
}
static void on_mgr_finished(void *d, struct zwlr_output_manager_v1 *mgr) { (void)d; (void)mgr; }

static const struct zwlr_output_manager_v1_listener mgr_listener = {
    .head = on_mgr_head,
    .done = on_mgr_done,
    .finished = on_mgr_finished,
};

static void on_global(void *d, struct wl_registry *reg, uint32_t id, const char *iface, uint32_t ver) {
    State *st = d;
    if (strcmp(iface, zwlr_output_manager_v1_interface.name) == 0) {
        st->mgr_ver = ver < 4 ? ver : 4;
        st->mgr = wl_registry_bind(reg, id, &zwlr_output_manager_v1_interface, st->mgr_ver);
        zwlr_output_manager_v1_add_listener(st->mgr, &mgr_listener, st);
    }
}
static void on_global_rm(void *d, struct wl_registry *reg, uint32_t id) { (void)d; (void)reg; (void)id; }

static const struct wl_registry_listener reg_listener = {
    .global = on_global,
    .global_remove = on_global_rm,
};

static bool state_connect(State *st) {
    memset(st, 0, sizeof(*st));
    st->dpy = wl_display_connect(NULL);
    if (!st->dpy) return false;
    st->heads = g_ptr_array_new_with_free_func(head_free);
    st->reg = wl_display_get_registry(st->dpy);
    wl_registry_add_listener(st->reg, &reg_listener, st);
    wl_display_roundtrip(st->dpy);
    if (!st->mgr) return false;
    while (!st->got_done && wl_display_dispatch(st->dpy) != -1) {}
    return st->got_done;
}

static void state_free(State *st) {
    if (st->heads) g_ptr_array_free(st->heads, true);
    if (st->mgr) wl_proxy_destroy((struct wl_proxy *)st->mgr);
    if (st->reg) wl_registry_destroy(st->reg);
    if (st->dpy) wl_display_disconnect(st->dpy);
}

static void disp_output_free(gpointer p) {
    DispOutput *o = p;
    g_free(o->name);
    g_free(o->desc);
    if (o->modes) g_object_unref(o->modes);
    g_free(o);
}

void disp_outputs_free(GPtrArray *outputs) {
    if (outputs) g_ptr_array_free(outputs, true);
}

GPtrArray *disp_query(void) {
    State st;
    if (!state_connect(&st)) { state_free(&st); return NULL; }
    GPtrArray *out = g_ptr_array_new_with_free_func(disp_output_free);
    for (guint i = 0; i < st.heads->len; i++) {
        Head *h = g_ptr_array_index(st.heads, i);
        if (!h->name) continue;
        DispOutput *o = g_new0(DispOutput, 1);
        o->name = g_strdup(h->name);
        o->desc = g_strdup(h->desc);
        o->enabled = h->enabled;
        o->scale = h->scale > 0 ? h->scale : 1.0;
        o->x = h->x;
        o->y = h->y;
        o->modes = gtk_string_list_new(NULL);
        guint idx = 0;
        for (guint j = 0; j < h->modes->len; j++) {
            Mode *m = g_ptr_array_index(h->modes, j);
            if (m->w <= 0 || m->h <= 0) continue;
            bool cur = (m->proxy == h->cur_mode);
            if (cur) { o->cur_w = m->w; o->cur_h = m->h; o->cur_refresh = m->refresh; }
            char wx[32];
            snprintf(wx, sizeof(wx), "%dx%d", m->w, m->h);
            guint n = g_list_model_get_n_items(G_LIST_MODEL(o->modes));
            guint match = G_MAXUINT;
            for (guint k = 0; k < n; k++) {
                GtkStringObject *so = g_list_model_get_item(G_LIST_MODEL(o->modes), k);
                if (strcmp(gtk_string_object_get_string(so), wx) == 0) match = k;
                g_object_unref(so);
                if (match != G_MAXUINT) break;
            }
            if (match == G_MAXUINT) {
                gtk_string_list_append(o->modes, wx);
                if (cur) o->cur_mode = idx;
                idx++;
            } else if (cur) {
                o->cur_mode = match;
            }
        }
        g_ptr_array_add(out, o);
    }
    state_free(&st);
    return out;
}

static void on_cfg_ok(void *d, struct zwlr_output_configuration_v1 *c) { (void)c; ((State *)d)->cfg_status = 1; }
static void on_cfg_fail(void *d, struct zwlr_output_configuration_v1 *c) { (void)c; ((State *)d)->cfg_status = -1; }
static const struct zwlr_output_configuration_v1_listener cfg_listener = {
    .succeeded = on_cfg_ok,
    .failed = on_cfg_fail,
    .cancelled = on_cfg_fail,
};

static struct zwlr_output_mode_v1 *pick_mode(Head *h, int w, int hgt) {
    Mode *best = NULL;
    for (guint i = 0; i < h->modes->len; i++) {
        Mode *m = g_ptr_array_index(h->modes, i);
        if (w > 0 && hgt > 0) {
            if (m->w == w && m->h == hgt && (!best || m->refresh > best->refresh))
                best = m;
        } else if (!best || (m->preferred && !best->preferred)) {
            best = m;
        }
    }
    return best ? best->proxy : h->cur_mode;
}

bool disp_apply(const char *name, int w, int hgt, double scale, int enabled,
                bool set_pos, int x, int y) {
    State st;
    if (!state_connect(&st)) { state_free(&st); return false; }
    struct zwlr_output_configuration_v1 *cfg =
        zwlr_output_manager_v1_create_configuration(st.mgr, st.serial);
    zwlr_output_configuration_v1_add_listener(cfg, &cfg_listener, &st);
    for (guint i = 0; i < st.heads->len; i++) {
        Head *h = g_ptr_array_index(st.heads, i);
        bool target = h->name && strcmp(h->name, name) == 0;
        bool en = (target && enabled >= 0) ? (enabled != 0) : h->enabled;
        if (!en) {
            zwlr_output_configuration_v1_disable_head(cfg, h->proxy);
            continue;
        }
        struct zwlr_output_configuration_head_v1 *ch =
            zwlr_output_configuration_v1_enable_head(cfg, h->proxy);
        struct zwlr_output_mode_v1 *md = (target && w > 0 && hgt > 0)
            ? pick_mode(h, w, hgt) : (h->cur_mode ? h->cur_mode : pick_mode(h, 0, 0));
        if (md) zwlr_output_configuration_head_v1_set_mode(ch, md);
        zwlr_output_configuration_head_v1_set_scale(ch,
            wl_fixed_from_double(target && scale > 0 ? scale : (h->scale > 0 ? h->scale : 1.0)));
        zwlr_output_configuration_head_v1_set_position(ch,
            target && set_pos ? x : h->x, target && set_pos ? y : h->y);
        zwlr_output_configuration_head_v1_set_transform(ch, h->transform);
    }
    zwlr_output_configuration_v1_apply(cfg);
    while (st.cfg_status == 0 && wl_display_dispatch(st.dpy) != -1) {}
    zwlr_output_configuration_v1_destroy(cfg);
    bool ok = st.cfg_status == 1;
    state_free(&st);
    return ok;
}
