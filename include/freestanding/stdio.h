#ifndef ARCTIAN_FREESTANDING_STDIO_H
#define ARCTIAN_FREESTANDING_STDIO_H

#include <stdarg.h>
#include <stddef.h>

int snprintf(char *dst, size_t n, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
int vsnprintf(char *dst, size_t n, const char *fmt, va_list ap)
    __attribute__((format(printf, 3, 0)));

#endif
