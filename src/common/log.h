#pragma once

#include <stdio.h>
#include <errno.h>
#include <string.h>

typedef enum {
    LOG_DEBUG = 0,
    LOG_INFO,
    LOG_WARN,
    LOG_ERROR,
} ObwlLogLevel;

void obwl_log_init(const char *component, ObwlLogLevel min_level);
void obwl_log(ObwlLogLevel level, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

// convenience macros - the component name gets prepended
#define log_debug(fmt, ...) obwl_log(LOG_DEBUG, fmt, ##__VA_ARGS__)
#define log_info(fmt, ...)  obwl_log(LOG_INFO,  fmt, ##__VA_ARGS__)
#define log_warn(fmt, ...)  obwl_log(LOG_WARN,  fmt, ##__VA_ARGS__)
#define log_error(fmt, ...) obwl_log(LOG_ERROR, fmt, ##__VA_ARGS__)

// like log_error but also prints strerror(errno)
#define log_errno(fmt, ...) obwl_log(LOG_ERROR, fmt ": %s", ##__VA_ARGS__, strerror(errno))
