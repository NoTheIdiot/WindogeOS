#ifndef DOGEIO_H
#define DOGEIO_H

#include <stdarg.h>
#include "root.h"

void putchar(char c);
void printf(const char *fmt, ...);
size_t input(char* prompt, char* buffer, size_t max);
int main(int argc, char **argv);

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
    int (*create)(char *name);
    int (*send)(uint32_t channel, const void *data, size_t len);
    int (*recv)(uint32_t channel, void *data, size_t len);
    int (*poll)(uint32_t channel);
    int (*close)(uint32_t channel);
} ipc_vtable;

extern const ipc_vtable ipc;

typedef struct {
    uint64_t width;
    uint64_t height;
    uint16_t bpp;
} fb_info_t;

typedef struct {
    void (*clear)(void);
    void (*set_cursor)(uint32_t x, uint32_t y);
    void (*pixel)(uint32_t x, uint32_t y, uint32_t color);
    void (*rect)(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
    int (*info)(fb_info_t *out);
} gfx_vtable;

extern const gfx_vtable gfx;

typedef struct {
    int (*read)(char* filename, char* buffer, size_t size);
    int (*write)(char* filename, char* buffer, size_t size);
    int (*create)(char* filename);
    int (*delete)(char*filename);
    int (*mkdir)(char* filename);
    int (*chdir)(char* filename);
    int (*exists)(char* filename);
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

typedef struct {
    uint8_t second;
    uint8_t minutes;
    uint8_t hour;
    uint8_t day;
    uint8_t month;
    uint16_t year;
    uint8_t weekday;
} time_data_t;

typedef struct {
    int (*get)(time_data_t *out);
} time_vtable;

extern const time_vtable time;

typedef struct {
    void (*sleep)(uint64_t ms);
    void (*shutdown)(void);
    void (*reboot)(void);
} system_vtable;

extern const system_vtable system;

#endif
