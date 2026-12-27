#ifndef DOGEIO_H
#define DOGEIO_H

#include <stdarg.h>
#include "root.h"

void putchar(char c);
void printf(const char *fmt, ...);
size_t input(char* prompt, char* buffer, size_t max);

void wait(uint64_t ms);

typedef struct {
    int (*read)(char* filename, char* buffer, size_t size);
    int (*write)(char* filename, char* buffer, size_t size);
    int (*create)(char* filename);
} fs_vtable;

extern const fs_vtable fs;

#endif
