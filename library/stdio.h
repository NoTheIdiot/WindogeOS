#ifndef STDIO_H
#define STDIO_H

#include <stdarg.h>
#include "root.h"

static inline void putchar(char c) {
    root_text(TEXT_PUTCHAR, c);
}

static inline void puts(const char *s) {
    while (*s) {
        putchar(*s++);
    }
}

static inline void print_num(long num, int base) {
    char buf[32];
    int i = 0;

    if (num == 0) {
        putchar('0');
        return;
    }

    if (num < 0 && base == 10) {
        putchar('-');
        num = -num;
    }

    unsigned long unum = (unsigned long)num;
    while (unum > 0) {
        int rem = unum % base;
        buf[i++] = (rem < 10) ? (rem + '0') : (rem - 10 + 'a');
        unum /= base;
    }

    while (i > 0) {
        putchar(buf[--i]);
    }
}

static inline void printf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);

    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            putchar(*p);
            continue;
        }

        p++; // Move to the format specifier
        switch (*p) {
            case 'c': {
                char c = (char)va_arg(args, int);
                putchar(c);
                break;
            }
            case 's': {
                const char *s = va_arg(args, const char *);
                puts(s ? s : "(null)");
                break;
            }
            case 'd': {
                int d = va_arg(args, int);
                print_num(d, 10);
                break;
            }
            case 'x': {
                unsigned int x = va_arg(args, unsigned int);
                print_num(x, 16);
                break;
            }
            case '%': {
                putchar('%');
                break;
            }
            default: {
                putchar('%');
                putchar(*p);
                break;
            }
        }
    }

    va_end(args);
}

#endif
