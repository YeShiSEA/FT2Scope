#pragma once

/* C-compatible front end for the central application logger. */
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

void ft2scope_log(const char *tag, const char *level, const char *fmt, ...);
void ft2scope_logv(const char *tag, const char *level, const char *fmt, va_list ap);

#ifdef __cplusplus
}
#endif
