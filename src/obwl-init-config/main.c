#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <unistd.h>

/* obwl-init-config - first-run setup.
 * copies default configs from the data dir into ~/.config/ without
 * overwriting anything that already exists.
 * run by obwl-session on first login (if no obwl config is detected). */

// can be overridden at runtime for dev use: OBWL_DATA_DIR=./data/default-config obwl-init-config
#ifdef OBWL_DATA_DIR_DEFAULT
#define DATA_DIR_DEFAULT OBWL_DATA_DIR_DEFAULT
#else
#define DATA_DIR_DEFAULT "/usr/share/obwl/default-config"
#endif

static int copy_file(const char *src, const char *dst) {
    // don't overwrite - idempotent on repeated runs
    struct stat st;
    if (stat(dst, &st) == 0) return 0;

    FILE *in = fopen(src, "rb");
    if (!in) {
        fprintf(stderr, "obwl-init-config: can't open %s: %m\n", src);
        return -1;
    }

    FILE *out = fopen(dst, "wb");
    if (!out) {
        fprintf(stderr, "obwl-init-config: can't create %s: %m\n", dst);
        fclose(in);
        return -1;
    }

    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
        fwrite(buf, 1, n, out);

    fclose(in);
    fclose(out);
    printf("  installed %s\n", dst);
    return 0;
}

static int mkdirs(const char *path) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return mkdir(tmp, 0755);
}

static void copy_dir(const char *src_dir, const char *dst_dir) {
    mkdirs(dst_dir);

    DIR *dp = opendir(src_dir);
    if (!dp) return;

    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;

        char src[512], dst[512];
        snprintf(src, sizeof(src), "%s/%s", src_dir, ent->d_name);
        snprintf(dst, sizeof(dst), "%s/%s", dst_dir, ent->d_name);

        struct stat st;
        if (stat(src, &st) < 0) continue;

        if (S_ISDIR(st.st_mode)) {
            copy_dir(src, dst);
        } else {
            copy_file(src, dst);
        }
    }

    closedir(dp);
}

int main(int argc, char *argv[]) {
    (void)argc; (void)argv;

    const char *home = getenv("HOME");
    if (!home || !*home) {
        fprintf(stderr, "obwl-init-config: HOME not set\n");
        return 1;
    }

    const char *data_dir = getenv("OBWL_DATA_DIR");
    if (!data_dir || !*data_dir) {
        data_dir = DATA_DIR_DEFAULT;
        if (access(data_dir, F_OK) != 0 && access("/usr/share/obwl/default-config", F_OK) == 0)
            data_dir = "/usr/share/obwl/default-config";
    }

    printf("obwl-init-config: setting up ~/.config/ (from %s) ...\n", data_dir);

    char labwc_src[512], labwc_dst[512];
    snprintf(labwc_src, sizeof(labwc_src), "%s/labwc", data_dir);
    snprintf(labwc_dst, sizeof(labwc_dst), "%s/.config/labwc", home);
    copy_dir(labwc_src, labwc_dst);

    char obwl_src[512], obwl_dst[512];
    snprintf(obwl_src, sizeof(obwl_src), "%s/obwl", data_dir);
    snprintf(obwl_dst, sizeof(obwl_dst), "%s/.config/obwl", home);
    copy_dir(obwl_src, obwl_dst);

    char fc_src[512], fc_dst[512];
    snprintf(fc_src, sizeof(fc_src), "%s/fontconfig/99-obwl-rendering.conf", data_dir);
    snprintf(fc_dst, sizeof(fc_dst), "%s/.config/fontconfig/conf.d", home);
    mkdirs(fc_dst);
    char fc_dst_file[1024];
    snprintf(fc_dst_file, sizeof(fc_dst_file), "%s/99-obwl-rendering.conf", fc_dst);
    copy_file(fc_src, fc_dst_file);

    // GTK4 settings - goes to ~/.config/gtk-4.0/settings.ini
    char gtk_dst[512];
    snprintf(gtk_dst, sizeof(gtk_dst), "%s/.config/gtk-4.0", home);
    mkdirs(gtk_dst);
    char gtk_src_file[1024], gtk_dst_file[1024];
    snprintf(gtk_src_file, sizeof(gtk_src_file), "%s/obwl/gtk-settings.ini", data_dir);
    snprintf(gtk_dst_file, sizeof(gtk_dst_file), "%s/settings.ini", gtk_dst);
    copy_file(gtk_src_file, gtk_dst_file);
    // the settings portal overrides settings.ini and its automatic mode skips hinting on 1x screens
    system("gsettings set org.gnome.desktop.interface font-rendering manual 2>/dev/null");

    // run fc-cache to apply the new fontconfig
    printf("obwl-init-config: rebuilding font cache...\n");
    system("fc-cache -f 2>/dev/null");

    printf("obwl-init-config: done.\n");
    return 0;
}
