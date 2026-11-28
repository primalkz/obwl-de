#include "apps.h"
#include "../common/log.h"

#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <ctype.h>

GList *apps_scan(void) {
    GList *result = NULL;

    // GDesktopAppInfo scans all the right XDG_DATA_DIRS automatically
    GList *app_infos = g_app_info_get_all();

    for (GList *l = app_infos; l; l = l->next) {
        GDesktopAppInfo *info = G_DESKTOP_APP_INFO(l->data);
        if (!G_IS_DESKTOP_APP_INFO(info)) continue;

        // skip apps that shouldn't appear in menus
        if (!g_app_info_should_show(G_APP_INFO(info))) continue;
        if (g_desktop_app_info_get_is_hidden(info))   continue;

        AppEntry *e = g_new0(AppEntry, 1);

        const char *name = g_app_info_get_name(G_APP_INFO(info));
        e->name = g_strdup(name ?: "");

        const char *generic = g_desktop_app_info_get_generic_name(info);
        e->generic_name = g_strdup(generic ?: "");

        const char *comment = g_desktop_app_info_get_string(info, "Comment");
        e->comment = g_strdup(comment ?: "");

        const char *icon_s = g_desktop_app_info_get_string(info, "Icon");
        e->icon = g_strdup(icon_s ?: "application-x-executable");

        // strip %u %f etc from exec field
        const char *exec_raw = g_app_info_get_commandline(G_APP_INFO(info));
        if (exec_raw) {
            char *exec_clean = g_strdup(exec_raw);
            // remove %<letter> placeholders
            char *pct = exec_clean;
            while ((pct = strchr(pct, '%')) != NULL) {
                if (*(pct + 1)) {
                    memmove(pct, pct + 2, strlen(pct + 2) + 1);
                } else {
                    *pct = '\0';
                }
            }
            // trim trailing whitespace
            int len = strlen(exec_clean);
            while (len > 0 && isspace(exec_clean[len - 1]))
                exec_clean[--len] = '\0';
            e->exec = exec_clean;
        } else {
            e->exec = g_strdup("");
        }

        const char *cats = g_desktop_app_info_get_categories(info);
        e->categories = g_strdup(cats ?: "");

        result = g_list_append(result, e);
    }

    g_list_free_full(app_infos, g_object_unref);

    log_debug("app scan: found %d apps", g_list_length(result));
    return result;
}

void apps_list_free(GList *list) {
    for (GList *l = list; l; l = l->next) {
        AppEntry *e = l->data;
        g_free(e->name);
        g_free(e->generic_name);
        g_free(e->comment);
        g_free(e->icon);
        g_free(e->exec);
        g_free(e->categories);
        g_free(e);
    }
    g_list_free(list);
}

// case-insensitive substring score:
// - name starts with query: 100
// - name contains query: 80
// - generic_name contains query: 50
// - comment/categories contain query: 20
static int score_entry(AppEntry *e, const char *q) {
    if (!q || !*q) return 50;  // no query = show everything with equal score

    char *q_lower = g_utf8_strdown(q, -1);
    char *name_lower = g_utf8_strdown(e->name, -1);
    char *generic_lower = g_utf8_strdown(e->generic_name, -1);
    char *comment_lower = g_utf8_strdown(e->comment, -1);

    int score = 0;

    if (g_str_has_prefix(name_lower, q_lower)) {
        score = 100;
    } else if (strstr(name_lower, q_lower)) {
        score = 80;
    } else if (strstr(generic_lower, q_lower)) {
        score = 50;
    } else if (strstr(comment_lower, q_lower)) {
        score = 20;
    }

    g_free(q_lower);
    g_free(name_lower);
    g_free(generic_lower);
    g_free(comment_lower);

    return score;
}

static int compare_entries(gconstpointer a, gconstpointer b) {
    const AppEntry *ea = a, *eb = b;
    if (ea->score != eb->score) return eb->score - ea->score;
    return g_strcmp0(ea->name, eb->name);
}

GList *apps_search(GList *all, const char *query) {
    GList *result = NULL;

    for (GList *l = all; l; l = l->next) {
        AppEntry *e = l->data;
        e->score = score_entry(e, query);
        if (e->score > 0)
            result = g_list_append(result, e);
    }

    return g_list_sort(result, compare_entries);
}
