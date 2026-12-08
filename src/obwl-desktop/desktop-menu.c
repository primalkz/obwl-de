#include "desktop-menu.h"
#include "../common/log.h"
#include "../common/ipc.h"

#include <gio/gdesktopappinfo.h>
#include <string.h>
#include <sys/stat.h>

static GMenu *g_desktop_menu = NULL;

static void on_launch_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)data;
    const char *app_id = g_variant_get_string(param, NULL);
    GDesktopAppInfo *info = g_desktop_app_info_new(app_id);
    if (info) {
        g_app_info_launch(G_APP_INFO(info), NULL, NULL, NULL);
        g_object_unref(info);
    }
}

static void spawn_cmd(const char *cmd) {
    if (!cmd || !*cmd) return;

    // resolve obwl binaries from the build tree too
    char **parts = g_strsplit(cmd, " ", 2);
    if (parts && parts[0]) {
        char *resolved = g_find_program_in_path(parts[0]);
        if (!resolved) {
            char exe_path[PATH_MAX] = {0};
            ssize_t len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
            if (len > 0) {
                exe_path[len] = '\0';
                char *dir = g_path_get_dirname(exe_path);
                // same dir as current exe
                char *cand = g_build_filename(dir, parts[0], NULL);
                if (g_file_test(cand, G_FILE_TEST_IS_EXECUTABLE)) {
                    resolved = cand;
                } else {
                    g_free(cand);
                    // build/src/<name>/<name>
                    char *parent = g_path_get_dirname(dir);
                    cand = g_build_filename(parent, parts[0], parts[0], NULL);
                    if (g_file_test(cand, G_FILE_TEST_IS_EXECUTABLE)) {
                        resolved = cand;
                    } else {
                        g_free(cand);
                    }
                    g_free(parent);
                }
                g_free(dir);
            }
        }

        if (resolved) {
            char *full_cmd = parts[1] ? g_strdup_printf("%s %s", resolved, parts[1]) : g_strdup(resolved);
            g_spawn_command_line_async(full_cmd, NULL);
            g_free(full_cmd);
            g_free(resolved);
            g_strfreev(parts);
            return;
        }
    }
    if (parts) g_strfreev(parts);

    g_spawn_command_line_async(cmd, NULL);
}

static void on_spawn_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)data;
    spawn_cmd(g_variant_get_string(param, NULL));
}

static void on_settings_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)param; (void)data;
    spawn_cmd("obwl-settings");
}

static void on_control_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)param; (void)data;
    ipc_call("org.obwl.Control",
             "/org/obwl/Control",
             "org.obwl.Control",
             "Toggle", NULL);
}

static void on_launcher_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)param; (void)data;
    ipc_call("org.obwl.Launcher",
             "/org/obwl/Launcher",
             "org.obwl.Launcher",
             "Show", NULL);
}


static void on_new_folder_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)param; (void)data;
    const char *home = g_get_home_dir();
    char *desktop_dir = g_build_filename(home, "Desktop", NULL);
    if (!g_file_test(desktop_dir, G_FILE_TEST_IS_DIR)) {
        g_mkdir_with_parents(desktop_dir, 0755);
    }

    char *base = g_build_filename(desktop_dir, "New Folder", NULL);
    char *folder_path = g_strdup(base);
    int count = 1;
    while (g_file_test(folder_path, G_FILE_TEST_EXISTS)) {
        g_free(folder_path);
        count++;
        folder_path = g_strdup_printf("%s/New Folder (%d)", desktop_dir, count);
    }

    mkdir(folder_path, 0755);
    g_free(desktop_dir);
    g_free(base);
    g_free(folder_path);
}

static void on_open_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)data;
    const char *uri = g_variant_get_string(param, NULL);
    if (g_str_has_suffix(uri, ".desktop")) {
        char *path = g_filename_from_uri(uri, NULL, NULL);
        if (path) {
            GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(path);
            if (info) {
                g_app_info_launch(G_APP_INFO(info), NULL, NULL, NULL);
                g_object_unref(info);
            }
            g_free(path);
            return;
        }
    }
    g_app_info_launch_default_for_uri(uri, NULL, NULL);
}

static void on_copypath_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)data;
    const char *uri = g_variant_get_string(param, NULL);
    char *path = g_filename_from_uri(uri, NULL, NULL);
    GdkDisplay *dpy = gdk_display_get_default();
    GdkClipboard *clip = gdk_display_get_clipboard(dpy);
    gdk_clipboard_set_text(clip, path ? path : uri);
    g_free(path);
}

static void on_trash_action(GSimpleAction *action, GVariant *param, gpointer data) {
    (void)action; (void)data;
    const char *uri = g_variant_get_string(param, NULL);
    GError *err = NULL;
    GFile *f = g_file_new_for_uri(uri);
    g_file_trash(f, NULL, &err);
    g_object_unref(f);
    if (err) g_error_free(err);
}

static const char *category_group(const char *categories) {
    if (!categories) return "Other";
    static const struct { const char *xdg; const char *label; } map[] = {
        { "AudioVideo",  "Multimedia"  },
        { "Audio",       "Multimedia"  },
        { "Video",       "Multimedia"  },
        { "Development", "Development" },
        { "Education",   "Education"   },
        { "Game",        "Games"       },
        { "Graphics",    "Graphics"    },
        { "Network",     "Internet"    },
        { "Office",      "Office"      },
        { "Science",     "Science"     },
        { "System",      "System"      },
        { "Utility",     "Accessories" },
        { NULL, NULL }
    };
    for (int i = 0; map[i].xdg; i++) {
        if (strstr(categories, map[i].xdg))
            return map[i].label;
    }
    return "Other";
}

static int app_name_cmp(gconstpointer a, gconstpointer b) {
    GAppInfo *ia = G_APP_INFO(*(GAppInfo**)a);
    GAppInfo *ib = G_APP_INFO(*(GAppInfo**)b);
    return g_utf8_collate(g_app_info_get_name(ia) ?: "",
                          g_app_info_get_name(ib) ?: "");
}

static GMenu *build_apps_menu(void) {
    static const char *groups[] = {
        "Accessories", "Development", "Education", "Games", "Graphics",
        "Internet", "Multimedia", "Office", "Science", "System", "Other", NULL
    };

    GHashTable *buckets = g_hash_table_new_full(g_str_hash, g_str_equal,
        NULL, (GDestroyNotify)g_ptr_array_unref);

    GList *all = g_app_info_get_all();
    for (GList *l = all; l; l = l->next) {
        GAppInfo *info = l->data;
        if (!g_app_info_should_show(info)) continue;

        const char *cats = g_desktop_app_info_get_categories(
            G_DESKTOP_APP_INFO(info));
        const char *group = category_group(cats);

        GPtrArray *bucket = g_hash_table_lookup(buckets, group);
        if (!bucket) {
            bucket = g_ptr_array_new_with_free_func(g_object_unref);
            g_hash_table_insert(buckets, (gpointer)group, bucket);
        }
        g_ptr_array_add(bucket, g_object_ref(info));
    }
    g_list_free_full(all, g_object_unref);

    GMenu *apps = g_menu_new();
    for (int gi = 0; groups[gi]; gi++) {
        GPtrArray *bucket = g_hash_table_lookup(buckets, groups[gi]);
        if (!bucket || bucket->len == 0) continue;
        g_ptr_array_sort(bucket, app_name_cmp);

        GMenu *sub = g_menu_new();
        for (guint i = 0; i < bucket->len; i++) {
            GAppInfo *info = g_ptr_array_index(bucket, i);
            const char *id = g_app_info_get_id(info);
            if (!id) continue;
            GMenuItem *item = g_menu_item_new(g_app_info_get_name(info), NULL);
            GIcon *icon = g_app_info_get_icon(info);
            if (icon)
                g_menu_item_set_icon(item, icon);
            g_menu_item_set_action_and_target(item, "desk.launch", "s", id);
            g_menu_append_item(sub, item);
            g_object_unref(item);
        }
        g_menu_append_submenu(apps, groups[gi], G_MENU_MODEL(sub));
        g_object_unref(sub);
    }
    g_hash_table_destroy(buckets);
    return apps;
}

static void menu_add_action(GMenu *sec, const char *label, const char *icon_name, const char *action_name) {
    GMenuItem *it = g_menu_item_new(label, NULL);
    if (icon_name) {
        GIcon *icon = g_themed_icon_new(icon_name);
        g_menu_item_set_icon(it, icon);
        g_object_unref(icon);
    }
    g_menu_item_set_action_and_target(it, action_name, NULL);
    g_menu_append_item(sec, it);
    g_object_unref(it);
}

static void menu_add_spawn(GMenu *sec, const char *label, const char *icon_name, const char *cmd) {
    GMenuItem *it = g_menu_item_new(label, NULL);
    if (icon_name) {
        GIcon *icon = g_themed_icon_new(icon_name);
        g_menu_item_set_icon(it, icon);
        g_object_unref(icon);
    }
    g_menu_item_set_action_and_target(it, "desk.spawn", "s", cmd);
    g_menu_append_item(sec, it);
    g_object_unref(it);
}

static GMenu *build_desktop_menu(void) {
    GMenu *menu = g_menu_new();

    GMenu *apps_sec = g_menu_new();
    menu_add_action(apps_sec, "Applications", "view-app-grid-symbolic", "desk.launcher");
    GMenu *apps_sub = build_apps_menu();
    GMenuItem *all_apps_item = g_menu_item_new_submenu("App Categories", G_MENU_MODEL(apps_sub));
    GIcon *cat_icon = g_themed_icon_new("applications-other-symbolic");
    g_menu_item_set_icon(all_apps_item, cat_icon);
    g_object_unref(cat_icon);
    g_menu_append_item(apps_sec, all_apps_item);
    g_object_unref(all_apps_item);
    g_object_unref(apps_sub);
    g_menu_append_section(menu, NULL, G_MENU_MODEL(apps_sec));
    g_object_unref(apps_sec);

    GMenu *tools_sec = g_menu_new();
    menu_add_spawn(tools_sec, "Terminal", "utilities-terminal-symbolic", "sh -c \"exec $(command -v foot alacritty kitty xterm | head -n1)\"");
    menu_add_spawn(tools_sec, "Files", "system-file-manager-symbolic", "sh -c \"exec $(command -v thunar nautilus pcmanfm | head -n1)\"");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(tools_sec));
    g_object_unref(tools_sec);

    GMenu *desk_sec = g_menu_new();
    menu_add_action(desk_sec, "New Folder", "folder-new-symbolic", "desk.newfolder");
    menu_add_spawn(desk_sec, "Change Wallpaper...", "preferences-desktop-wallpaper-symbolic",
        "sh -c \"zenity --file-selection "
        "--file-filter='Images|*.png *.jpg *.jpeg *.webp' 2>/dev/null "
        "| xargs -I{} obwl-wallpaper --set '{}' fill\"");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(desk_sec));
    g_object_unref(desk_sec);

    GMenu *sys_sec = g_menu_new();
    menu_add_action(sys_sec, "Settings", "preferences-system-symbolic", "desk.settings");
    menu_add_action(sys_sec, "Control Center", "emblem-system-symbolic", "desk.control");

    // submenu so the main menu stays compact
    GMenu *power_sub = g_menu_new();
    menu_add_spawn(power_sub, "Lock Screen", "system-lock-screen-symbolic", "loginctl lock-session");
    menu_add_spawn(power_sub, "Log Out", "system-log-out-symbolic", "labwc --exit");
    menu_add_spawn(power_sub, "Restart", "system-restart-symbolic", "systemctl reboot");
    menu_add_spawn(power_sub, "Shut Down", "system-shutdown-symbolic", "systemctl poweroff");

    GMenuItem *power_item = g_menu_item_new_submenu("Power", G_MENU_MODEL(power_sub));
    GIcon *power_icon = g_themed_icon_new("system-shutdown-symbolic");
    g_menu_item_set_icon(power_item, power_icon);
    g_object_unref(power_icon);
    g_menu_append_item(sys_sec, power_item);
    g_object_unref(power_item);
    g_object_unref(power_sub);

    g_menu_append_section(menu, NULL, G_MENU_MODEL(sys_sec));
    g_object_unref(sys_sec);

    return menu;
}

void desktop_menu_init(DesktopState *desk) {
    GSimpleActionGroup *actions = g_simple_action_group_new();
    static const GActionEntry entries[] = {
        { .name = "launcher",  .activate = on_launcher_action,   .parameter_type = NULL },
        { .name = "settings",  .activate = on_settings_action,   .parameter_type = NULL },
        { .name = "control",   .activate = on_control_action,    .parameter_type = NULL },
        { .name = "newfolder", .activate = on_new_folder_action, .parameter_type = NULL },
        { .name = "launch",    .activate = on_launch_action,     .parameter_type = "s"  },
        { .name = "spawn",     .activate = on_spawn_action,      .parameter_type = "s"  },
        { .name = "open",      .activate = on_open_action,       .parameter_type = "s"  },
        { .name = "copypath",  .activate = on_copypath_action,   .parameter_type = "s"  },
        { .name = "trash",     .activate = on_trash_action,      .parameter_type = "s"  },
    };
    g_action_map_add_action_entries(G_ACTION_MAP(actions),
        entries, G_N_ELEMENTS(entries), NULL);
    gtk_widget_insert_action_group(GTK_WIDGET(desk->win), "desk",
        G_ACTION_GROUP(actions));
    g_object_unref(actions);
}

void desktop_menu_reveal_icons(GtkWidget *widget) {
    if (!widget) return;
    if (GTK_IS_IMAGE(widget)) {
        gtk_widget_set_visible(widget, TRUE);
        gtk_image_set_pixel_size(GTK_IMAGE(widget), 16);
    }
    for (GtkWidget *child = gtk_widget_get_first_child(widget);
         child != NULL;
         child = gtk_widget_get_next_sibling(child)) {
        desktop_menu_reveal_icons(child);
    }
}

static GtkWidget *g_active_bg_popover = NULL;

// actions fire after the popover closes so unparent on idle
void desktop_menu_unparent_later(GtkWidget *pop) {
    g_idle_add_once((GSourceOnceFunc)gtk_widget_unparent, pop);
}

static void on_popover_closed(GtkPopover *pop, gpointer data) {
    (void)data;
    if (GTK_WIDGET(pop) == g_active_bg_popover)
        g_active_bg_popover = NULL;
    desktop_menu_unparent_later(GTK_WIDGET(pop));
}

void desktop_menu_show(DesktopState *desk, double x, double y) {
    if (g_active_bg_popover) {
        gtk_popover_popdown(GTK_POPOVER(g_active_bg_popover));
        g_active_bg_popover = NULL;
    }

    if (!g_desktop_menu)
        g_desktop_menu = build_desktop_menu();

    GtkWidget *pop = gtk_popover_menu_new_from_model(G_MENU_MODEL(g_desktop_menu));
    g_active_bg_popover = pop;
    gtk_popover_set_has_arrow(GTK_POPOVER(pop), false);
    g_signal_connect(pop, "closed", G_CALLBACK(on_popover_closed), NULL);
    GtkWidget *parent = desk->root ? desk->root : GTK_WIDGET(desk->win);
    gtk_widget_set_parent(pop, parent);
    gtk_popover_set_pointing_to(GTK_POPOVER(pop),
        &(GdkRectangle){(int)x, (int)y, 1, 1});
    gtk_popover_popup(GTK_POPOVER(pop));

    // gtkPopoverMenu renders item icons tiny without this
    desktop_menu_reveal_icons(pop);
}

void desktop_menu_cleanup(DesktopState *desk) {
    (void)desk;
    if (g_active_bg_popover) {
        gtk_widget_unparent(g_active_bg_popover);
        g_active_bg_popover = NULL;
    }
    if (g_desktop_menu) {
        g_object_unref(g_desktop_menu);
        g_desktop_menu = NULL;
    }
}

