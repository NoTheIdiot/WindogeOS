#ifndef DOGEIO_H
#define DOGEIO_H

#include <stdarg.h>
#include "root.h"

void putchar(char c);
void printf(const char *fmt, ...);
size_t input(char* prompt, char* buffer, size_t max);

void wait(uint64_t ms);
int dns_resolve(char *host, uint8_t ip[4]);
int http_get(char *host, char *path, char *out, size_t out_size);
int https_get(char *host, char *path, char *out, size_t out_size);
int net_init(void);
int net_status(void);

typedef struct {
    int (*init)(void);
    int (*status)(void);
    int (*dns)(char *host, uint8_t ip[4]);
    int (*http)(char *host, char *path, char *out, size_t out_size);
    int (*https)(char *host, char *path, char *out, size_t out_size);
} net_vtable;

extern const net_vtable network;

typedef struct {
    int (*read)(char* filename, char* buffer, size_t size);
    int (*write)(char* filename, char* buffer, size_t size);
    int (*create)(char* filename);
    int (*delete)(char*filename);
} fs_vtable;

extern const fs_vtable fs;

typedef struct {
    void (*start)(char* program, size_t size, int argc, char** argv);
    int (*create)(char* program, size_t size, int argc, char** argv);
    int (*getpid)(void);
    void (*yield)(void);
    void (*exit)(void);
} proc_vtable;

extern const proc_vtable proccess;

#endif
