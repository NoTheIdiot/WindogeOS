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

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
} fmt_out_t;

static void out_char(fmt_out_t *out, char c) {
    if (out->buf) {
        if (out->cap > 0 && out->len + 1 < out->cap) {
            out->buf[out->len] = c;
        }
    } else {
        putchar(c);
    }
    out->len++;
}

static void out_repeat(fmt_out_t *out, char c, int count) {
    while (count-- > 0) {
        out_char(out, c);
    }
}

enum {
    FLG_LEFT   = 1 << 0,
    FLG_PLUS   = 1 << 1,
    FLG_SPACE  = 1 << 2,
    FLG_ZERO   = 1 << 3,
    FLG_HASH   = 1 << 4,
    FLG_UPPER  = 1 << 5,
    FLG_SIGNED = 1 << 6
};

enum {
    LEN_DEF = 0,
    LEN_HH,
    LEN_H,
    LEN_L,
    LEN_LL,
    LEN_Z
};

static size_t strnlen_local(const char *s, size_t max) {
    size_t n = 0;
    while (n < max && s[n] != '\0') n++;
    return n;
}

static void format_int(fmt_out_t *out, uint64_t val, int is_neg, int base,
                       int flags, int width, int prec) {
    char digits[65];
    int dlen = 0;
    const char *alphabet = (flags & FLG_UPPER) ? "0123456789ABCDEF" : "0123456789abcdef";

    if (!(prec == 0 && val == 0)) {
        if (val == 0) {
            digits[dlen++] = '0';
        } else {
            while (val > 0) {
                digits[dlen++] = alphabet[val % (uint64_t)base];
                val /= (uint64_t)base;
            }
        }
    }

    char sign = 0;
    if (flags & FLG_SIGNED) {
        if (is_neg) sign = '-';
        else if (flags & FLG_PLUS) sign = '+';
        else if (flags & FLG_SPACE) sign = ' ';
    }

    char prefix[2];
    int plen = 0;
    if ((flags & FLG_HASH) && (dlen > 0 || base == 16)) {
        if (base == 16 && (dlen > 0 && !(dlen == 1 && digits[0] == '0'))) {
            prefix[plen++] = '0';
            prefix[plen++] = (flags & FLG_UPPER) ? 'X' : 'x';
        } else if (base == 8 && (dlen == 0 || digits[dlen - 1] != '0')) {
            prefix[plen++] = '0';
        } else if (base == 2 && (dlen > 0 && !(dlen == 1 && digits[0] == '0'))) {
            prefix[plen++] = '0';
            prefix[plen++] = (flags & FLG_UPPER) ? 'B' : 'b';
        }
    }

    int zero_pad = (prec > dlen) ? (prec - dlen) : 0;
    int total = (sign ? 1 : 0) + plen + zero_pad + dlen;
    int space_pad = (width > total) ? (width - total) : 0;

    if ((flags & FLG_ZERO) && !(flags & FLG_LEFT) && prec < 0) {
        zero_pad += space_pad;
        space_pad = 0;
    }

    if (!(flags & FLG_LEFT)) out_repeat(out, ' ', space_pad);
    if (sign) out_char(out, sign);
    for (int i = 0; i < plen; i++) out_char(out, prefix[i]);
    out_repeat(out, '0', zero_pad);
    while (dlen > 0) out_char(out, digits[--dlen]);
    if (flags & FLG_LEFT) out_repeat(out, ' ', space_pad);
}

static void format_float(fmt_out_t *out, double val, int flags, int width, int prec) {
    if (prec < 0) prec = 6;
    if (prec > 18) prec = 18;

    union { double d; uint64_t u; } bits = { .d = val };
    int is_neg = (int)((bits.u >> 63) & 1);
    uint64_t exp = (bits.u >> 52) & 0x7FF;
    uint64_t frac = bits.u & 0xFFFFFFFFFFFFFULL;

    if (exp == 0x7FF) {
        const char *tag = frac ? ((flags & FLG_UPPER) ? "NAN" : "nan")
                               : ((flags & FLG_UPPER) ? "INF" : "inf");
        char sign = is_neg ? '-' : ((flags & FLG_PLUS) ? '+' : ((flags & FLG_SPACE) ? ' ' : 0));
        int total = 3 + (sign ? 1 : 0);
        int pad = (width > total) ? (width - total) : 0;
        if (!(flags & FLG_LEFT)) out_repeat(out, ' ', pad);
        if (sign) out_char(out, sign);
        for (int i = 0; i < 3; i++) out_char(out, tag[i]);
        if (flags & FLG_LEFT) out_repeat(out, ' ', pad);
        return;
    }

    if (is_neg) val = -val;

    double round_off = 0.5;
    for (int i = 0; i < prec; i++) round_off *= 0.1;
    val += round_off;

    uint64_t int_part = (uint64_t)val;
    double rem = val - (double)int_part;

    char ibuf[32];
    int ilen = 0;
    if (int_part == 0) {
        ibuf[ilen++] = '0';
    } else {
        while (int_part > 0) {
            ibuf[ilen++] = (char)('0' + (int_part % 10));
            int_part /= 10;
        }
    }

    char fbuf[20];
    for (int i = 0; i < prec; i++) {
        rem *= 10.0;
        int d = (int)rem;
        if (d > 9) d = 9;
        fbuf[i] = (char)('0' + d);
        rem -= (double)d;
    }

    char sign = 0;
    if (is_neg) sign = '-';
    else if (flags & FLG_PLUS) sign = '+';
    else if (flags & FLG_SPACE) sign = ' ';

    int has_dot = (prec > 0 || (flags & FLG_HASH));
    int total = (sign ? 1 : 0) + ilen + (has_dot ? 1 : 0) + prec;
    int pad = (width > total) ? (width - total) : 0;

    if (!(flags & FLG_LEFT) && !(flags & FLG_ZERO)) out_repeat(out, ' ', pad);
    if (sign) out_char(out, sign);
    if (!(flags & FLG_LEFT) && (flags & FLG_ZERO)) out_repeat(out, '0', pad);
    while (ilen > 0) out_char(out, ibuf[--ilen]);
    if (has_dot) out_char(out, '.');
    for (int i = 0; i < prec; i++) out_char(out, fbuf[i]);
    if (flags & FLG_LEFT) out_repeat(out, ' ', pad);
}

static int vformat(fmt_out_t *out, const char *fmt, va_list args) {
    if (!fmt) return 0;

    for (const char *p = fmt; *p != '\0'; p++) {
        if (*p != '%') {
            out_char(out, *p);
            continue;
        }
        p++;
        if (*p == '\0') break;
        if (*p == '%') {
            out_char(out, '%');
            continue;
        }

        int flags = 0;
        for (;;) {
            if (*p == '-') flags |= FLG_LEFT;
            else if (*p == '+') flags |= FLG_PLUS;
            else if (*p == ' ') flags |= FLG_SPACE;
            else if (*p == '0') flags |= FLG_ZERO;
            else if (*p == '#') flags |= FLG_HASH;
            else break;
            p++;
        }

        int width = 0;
        if (*p == '*') {
            width = va_arg(args, int);
            if (width < 0) {
                flags |= FLG_LEFT;
                width = -width;
            }
            p++;
        } else {
            while (*p >= '0' && *p <= '9') {
                width = width * 10 + (*p - '0');
                p++;
            }
        }

        int prec = -1;
        if (*p == '.') {
            p++;
            prec = 0;
            if (*p == '*') {
                prec = va_arg(args, int);
                if (prec < 0) prec = -1;
                p++;
            } else {
                while (*p >= '0' && *p <= '9') {
                    prec = prec * 10 + (*p - '0');
                    p++;
                }
            }
        }

        int len = LEN_DEF;
        if (*p == 'h') {
            p++;
            if (*p == 'h') { len = LEN_HH; p++; }
            else len = LEN_H;
        } else if (*p == 'l') {
            p++;
            if (*p == 'l') { len = LEN_LL; p++; }
            else len = LEN_L;
        } else if (*p == 'z' || *p == 'j' || *p == 't') {
            len = LEN_LL;
            p++;
        }

        if (*p == '\0') break;

        switch (*p) {
            case 'c': {
                char c = (char)va_arg(args, int);
                int pad = (width > 1) ? (width - 1) : 0;
                if (!(flags & FLG_LEFT)) out_repeat(out, ' ', pad);
                out_char(out, c);
                if (flags & FLG_LEFT) out_repeat(out, ' ', pad);
                break;
            }
            case 's': {
                const char *s = va_arg(args, const char *);
                if (!s) s = "(null)";
                size_t slen = (prec >= 0) ? strnlen_local(s, (size_t)prec) : strnlen_local(s, (size_t)-1);
                int pad = (width > (int)slen) ? (width - (int)slen) : 0;
                if (!(flags & FLG_LEFT)) out_repeat(out, ' ', pad);
                for (size_t i = 0; i < slen; i++) out_char(out, s[i]);
                if (flags & FLG_LEFT) out_repeat(out, ' ', pad);
                break;
            }
            case 'd':
            case 'i': {
                int64_t sval = 0;
                if (len == LEN_LL) sval = va_arg(args, long long);
                else if (len == LEN_L) sval = va_arg(args, long);
                else if (len == LEN_H) sval = (short)va_arg(args, int);
                else if (len == LEN_HH) sval = (signed char)va_arg(args, int);
                else sval = va_arg(args, int);

                int is_neg = (sval < 0);
                uint64_t uval = is_neg ? ((uint64_t)(-(sval + 1)) + 1ULL) : (uint64_t)sval;
                format_int(out, uval, is_neg, 10, flags | FLG_SIGNED, width, prec);
                break;
            }
            case 'u':
            case 'x':
            case 'X':
            case 'o':
            case 'b': {
                uint64_t uval = 0;
                if (len == LEN_LL) uval = va_arg(args, unsigned long long);
                else if (len == LEN_L) uval = va_arg(args, unsigned long);
                else if (len == LEN_H) uval = (unsigned short)va_arg(args, unsigned int);
                else if (len == LEN_HH) uval = (unsigned char)va_arg(args, unsigned int);
                else uval = va_arg(args, unsigned int);

                int base = 10;
                if (*p == 'x') base = 16;
                else if (*p == 'X') { base = 16; flags |= FLG_UPPER; }
                else if (*p == 'o') base = 8;
                else if (*p == 'b') base = 2;

                format_int(out, uval, 0, base, flags, width, prec);
                break;
            }
            case 'p': {
                uintptr_t ptr = (uintptr_t)va_arg(args, void *);
                if (ptr == 0) {
                    const char *nil = "(nil)";
                    int pad = (width > 5) ? (width - 5) : 0;
                    if (!(flags & FLG_LEFT)) out_repeat(out, ' ', pad);
                    for (int i = 0; i < 5; i++) out_char(out, nil[i]);
                    if (flags & FLG_LEFT) out_repeat(out, ' ', pad);
                } else {
                    format_int(out, (uint64_t)ptr, 0, 16, flags | FLG_HASH, width, prec);
                }
                break;
            }
            case 'F':
                flags |= FLG_UPPER;
            case 'f': {
                double fval = va_arg(args, double);
                format_float(out, fval, flags, width, prec);
                break;
            }
            case 'n': {
                int *nptr = va_arg(args, int *);
                if (nptr) *nptr = (int)out->len;
                break;
            }
            default: {
                out_char(out, '%');
                out_char(out, *p);
                break;
            }
        }
    }

    if (out->buf && out->cap > 0) {
        size_t term = (out->len < out->cap) ? out->len : (out->cap - 1);
        out->buf[term] = '\0';
    }
    return (int)out->len;
}

int vprintf(const char *fmt, va_list args) {
    fmt_out_t out = { .buf = NULL, .cap = 0, .len = 0 };
    return vformat(&out, fmt, args);
}

int printf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int ret = vprintf(fmt, args);
    va_end(args);
    return ret;
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list args) {
    fmt_out_t out = { .buf = buf, .cap = size, .len = 0 };
    return vformat(&out, fmt, args);
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int ret = vsnprintf(buf, size, fmt, args);
    va_end(args);
    return ret;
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
