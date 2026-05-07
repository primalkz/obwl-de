#include "log.h"

#include <stdarg.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static const char *g_component = "obwl";
static ObwlLogLevel g_min_level = LOG_INFO;

void obwl_log_init(const char *component, ObwlLogLevel min_level) {
    g_component = component;
    g_min_level = min_level;
}

void obwl_log(ObwlLogLevel level, const char *fmt, ...) {
    if (level < g_min_level)
        return;

    static const char *labels[] = { "DEBUG", "INFO", "WARN", "ERROR" };
    static const char *colors[] = { "\033[36m", "\033[32m", "\033[33m", "\033[31m" };

    // check if stderr is a tty so we don't dump escape codes into journal
    static int tty = -1;
    if (tty < 0)
        tty = isatty(fileno(stderr));

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm *tm = localtime(&ts.tv_sec);
    char timebuf[16];
    strftime(timebuf, sizeof(timebuf), "%H:%M:%S", tm);

    if (tty) {
        fprintf(stderr, "%s%s\033[0m [%s] %s: ",
            colors[level], labels[level], timebuf, g_component);
    } else {
        fprintf(stderr, "%s [%s] %s: ", labels[level], timebuf, g_component);
    }

    va_list args;
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);

    fputc('\n', stderr);
}
