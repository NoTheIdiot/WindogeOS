#include "dogeio.h"
#include "root.h"
#include "stdint.h"
#include <stdarg.h>

extern int main(int argc, char **argv);

void __attribute__((noreturn)) _start(int argc, char **argv) {
    (void)main(argc, argv);
    proccess.exit();
    __builtin_unreachable();
}

void putchar(char c) {
    root_text(TEXT_PUTCHAR, c);
}

static inline void puts(const char *s) {
    if (!s) {
        s = "(null)";
    }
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

void printf(const char *fmt, ...) {
    if (!fmt) return;

    va_list args;
    va_start(args, fmt);

    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            putchar(*p);
            continue;
        }

        p++; // Move to the format specifier
        if (*p == '\0') break;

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

void wait(uint64_t ms) {
    root_util(UTIL_SLEEPMS, ms);
}

static void gfx_clear(void) {
    root_text(TEXT_CLEAR);
}

static void gfx_set_cursor(uint32_t x, uint32_t y) {
    root_text(TEXT_SET_CURSOR, x, y);
}

static void gfx_pixel(uint32_t x, uint32_t y, uint32_t color) {
    root_text(TEXT_DRAW_PIXEL, x, y, color);
}

static void gfx_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    root_text(TEXT_DRAW_RECT, x, y, w, h, color);
}

static int gfx_info(fb_info_t *out) {
    if (!out) return -1;
    return (int)root_text(TEXT_GET_FB_INFO, out);
}

const gfx_vtable gfx = {
    .clear = gfx_clear,
    .set_cursor = gfx_set_cursor,
    .pixel = gfx_pixel,
    .rect = gfx_rect,
    .info = gfx_info,
};

int dns_resolve(char *host, uint8_t ip[4]) {
    return (int)root_net(NET_DNS_RESOLVE, host, ip);
}

int http_get(char *host, char *path, char *out, size_t out_size) {
    return (int)root_net(NET_HTTP_GET, host, path, out, out_size);
}

int https_get(char *host, char *path, char *out, size_t out_size) {
    return (int)root_net(NET_HTTPS_GET, host, path, out, out_size);
}

int net_init(void) {
    return (int)root_net(NET_INIT);
}

int net_status(void) {
    return (int)root_net(NET_STATUS);
}

const net_vtable network = {
    .init = net_init,
    .status = net_status,
    .dns = dns_resolve,
    .http = http_get,
    .https = https_get,
};

static int ipc_create(char *name) {
    return (int)root_ipc(IPC_CREATE, name);
}

static int ipc_send(uint32_t channel, const void *data, size_t len) {
    return (int)root_ipc(IPC_SEND, channel, (void *)data, len);
}

static int ipc_recv(uint32_t channel, void *data, size_t len) {
    return (int)root_ipc(IPC_RECV, channel, data, len);
}

static int ipc_poll(uint32_t channel) {
    return (int)root_ipc(IPC_POLL, channel);
}

static int ipc_close(uint32_t channel) {
    return (int)root_ipc(IPC_CLOSE, channel);
}

const ipc_vtable ipc = {
    .create = ipc_create,
    .send = ipc_send,
    .recv = ipc_recv,
    .poll = ipc_poll,
    .close = ipc_close,
};

size_t input(char* prompt, char* buffer, size_t max) {
    return root_text(TEXT_INPUT, prompt, buffer, max);
}

// file system operations
int fs_read(char* filename, char* buffer, size_t size) {
    return (int)root_fs(FS_READ, filename, buffer, size);
}

int fs_write(char* filename, char* buffer, size_t size) {
    return (int)root_fs(FS_WRITE, filename, buffer, size);
}

int fs_create(char* filename) {
    return (int)root_fs(FS_CREATE, filename);
}

int fs_delete(char* filename) {
    return (int)root_fs(FS_DELETE, filename);
}

int fs_mkdir(char* filename) {
    return (int)root_fs(FS_MKDIR, filename);
}

int fs_chdir(char* filename) {
    return (int)root_fs(FS_CHDIR, filename);
}

int fs_exists(char* filename) {
    return (int)root_fs(FS_EXISTS, filename);
}

const fs_vtable fs = {
    .read = fs_read,
    .write = fs_write,
    .create = fs_create,
    .delete = fs_delete,
    .mkdir = fs_mkdir,
    .chdir = fs_chdir,
    .exists = fs_exists,
};

static int time_get(time_data_t *out) {
    if (!out) return -1;
    return (int)root_util(UTIL_GETTIME, out);
}

const time_vtable time = {
    .get = time_get,
};

static void system_sleep(uint64_t ms) {
    wait(ms);
}

static void system_shutdown(void) {
    root_util(UTIL_SHUTDOWN);
}

static void system_reboot(void) {
    root_util(UTIL_REBOOT);
}

const system_vtable system = {
    .sleep = system_sleep,
    .shutdown = system_shutdown,
    .reboot = system_reboot,
};

// process
void start_process(char* program, size_t size, int argc, char** argv) {
    root_proc(PROC_RUN, program, size, argc, argv);
}

int create_process(char* program, size_t size, int argc, char** argv) {
    return (int)root_proc(PROC_CREATE, program, size, argc, argv);
}

int getpid(void) {
    return (int)root_proc(PROC_GETPID);
}

void yield(void) {
    root_proc(PROC_YIELD);
}

void exit(void) {
    root_proc(PROC_EXIT);
}

const proc_vtable proccess = {
    .start = start_process,
    .create = create_process,
    .getpid = getpid,
    .yield = yield,
    .exit = exit,
};