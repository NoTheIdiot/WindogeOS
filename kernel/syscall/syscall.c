#include <dogeio.h>
#include <string.h>
#include <stdint.h>
#include <syscalls.h>
#include <bool.h>
#include <io.h>
#include <limine.h>
#include "inter.h"

#include "text.h"
#include "doge.h"

extern volatile struct limine_memmap_request memmap_request;

uint64_t heap_pointer = USER_START;

extern mount_t exfat_vol;
extern uint64_t kernel_program_launcher_rsp;
extern uint64_t kernel_program_launcher_rflags;
__attribute__((noreturn)) extern void syscall_exit_to_launcher(void);
extern void syscall_entry(void);

uint8_t syscall_stack[65536] __attribute__((aligned(16)));
per_cpu_data_t bsp_cpu_data;
bool cpu_supports_nx;
bool cpu_supports_rdrand;

ipc_slot_t g_ipc_slot = {0};
int last_exit_code = 0;

static inline uint64_t handle_fs(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case FS_READ: {
            const char *user_filename = (const char *)regs->rsi;
            uint8_t *user_buffer = (uint8_t *)regs->rdx;
            uint64_t max_size = regs->r10;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            if (max_size == 0 || max_size > USER_IO_LIMIT || !is_valid_user_ptr(user_buffer, max_size)) {
                return ERR_BAD_PTR;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            uint64_t bytes_read = 0;

            int res = read_file(&exfat_vol, kfilename, kbuf, max_size, &bytes_read);
            if (res != 0) {
                return ERR_INVAL;
            }

            if (bytes_read > 0 && !copy_to_user(user_buffer, kbuf, bytes_read)) {
                return ERR_BAD_PTR;
            }

            return bytes_read;
        }

        case FS_READ_RAW_AT: {
            const char *user_filename = (const char *)regs->rsi;
            uint8_t *user_buffer = (uint8_t *)regs->rdx;
            uint64_t offset = regs->r10;
            uint64_t size = regs->r8;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename,
                                    sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }
            if (size > USER_IO_LIMIT ||
                (size > 0 && !is_valid_user_ptr(user_buffer, size))) {
                return ERR_INVAL;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            int bytes_read = fs_read_raw_at(kfilename, kbuf, offset, size);
            if (bytes_read < 0)
                return ERR_INVAL;
            if (bytes_read > 0 &&
                !copy_to_user(user_buffer, kbuf, (size_t)bytes_read)) {
                return ERR_BAD_PTR;
            }
            return (uint64_t)bytes_read;
        }

        case FS_WRITE: {
            const char *user_filename = (const char *)regs->rsi;
            const uint8_t *user_buffer = (const uint8_t *)regs->rdx;
            uint64_t size = regs->r10;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            if (size > USER_IO_LIMIT || (size > 0 && !is_valid_user_ptr(user_buffer, size))) {
                return ERR_BAD_PTR;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            if (size > 0 && !copy_from_user(kbuf, user_buffer, size)) {
                return ERR_BAD_PTR;
            }

            sprintf("[FS_WRITE] fname=%s user_buf=0x%llx size=%llu\n", kfilename, (unsigned long long)user_buffer, (unsigned long long)size);

            int res = write_file(&exfat_vol, kfilename, kbuf, size);
            return (res == 0) ? size : ERR_INVAL;
        }

        case FS_APPEND_RAW: {
            const char *user_filename = (const char *)regs->rsi;
            const uint8_t *user_buffer = (const uint8_t *)regs->rdx;
            uint64_t size = regs->r10;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }
            if (size > USER_IO_LIMIT ||
                (size > 0 && !is_valid_user_ptr(user_buffer, size))) {
                return ERR_INVAL;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            if (size > 0 && !copy_from_user(kbuf, user_buffer, size)) {
                return ERR_BAD_PTR;
            }

            int res = fs_append_raw(kfilename, kbuf, size);
            return (res == 0) ? size : ERR_INVAL;
        }

        case FS_CREATE: {
            const char *user_filename = (const char *)regs->rsi;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            int res = create_file(&exfat_vol, kfilename);
            return (res == 0) ? 0 : ERR_INVAL;
        }

        case FS_DELETE: {
            const char *user_filename = (const char *)regs->rsi;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            int res = delete_file(&exfat_vol, kfilename);
            return (res == 0) ? 0 : ERR_INVAL;
        }

        case FS_STAT: {
            const char *user_filename = (const char *)regs->rsi;
            doge_fs_stat_t *user_stat = (doge_fs_stat_t *)regs->rdx;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }
            if (!user_stat || !is_valid_user_ptr(user_stat, sizeof(doge_fs_stat_t))) {
                return ERR_BAD_PTR;
            }

            uint32_t file_size;
            if (fs_get_size(kfilename, &file_size) != 0) {
                return ERR_INVAL;
            }

            doge_fs_stat_t st = { .size = file_size };
            if (!copy_to_user(user_stat, &st, sizeof(st))) {
                return ERR_BAD_PTR;
            }
            return 0;
        }

        case FS_LISTDIR: {
            const char *user_path = (const char *)regs->rsi;
            fs_t *user_entries = (fs_t *)regs->rdx;
            uint64_t max_entries = regs->r10;

            char kpath[USER_PATH_LIMIT];
            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return ERR_BAD_PTR;
            }

            if (max_entries == 0 || max_entries > 256) {
                return ERR_INVAL;
            }

            size_t total_bytes = (size_t)max_entries * sizeof(fs_t);
            if (!is_valid_user_ptr(user_entries, total_bytes)) {
                return ERR_BAD_PTR;
            }

            static fs_t kentries[256];
            int count = fs_list(kpath, kentries, (int)max_entries);
            if (count < 0) {
                return ERR_INVAL;
            }
            if ((uint64_t)count > max_entries) {
                count = (int)max_entries;
            }

            if (count > 0) {
                if (!copy_to_user(user_entries, kentries, (size_t)count * sizeof(fs_t))) {
                    return ERR_BAD_PTR;
                }
            }

            return (uint64_t)count;
            }

        case FS_CHDIR: {
            const char *user_path = (const char *)regs->rsi;

            char kpath[USER_PATH_LIMIT];

            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return ERR_BAD_PTR;
            }

            int res = fs_chdir(kpath);

            return (res == 0) ? 0 : ERR_INVAL;
        }

        case FS_GETDIR: {
            char *user_buf = (char *)regs->rsi;
            uint64_t size = regs->rdx;

            if (!user_buf || size == 0 || size > USER_PATH_LIMIT) {
                return ERR_INVAL;
            }

            if (!is_valid_user_ptr(user_buf, size)) {
                return ERR_BAD_PTR;
            }

            char cwd[USER_PATH_LIMIT];
            get_cwd(cwd, sizeof(cwd));

            size_t len = strlen(cwd) + 1;

            if (len > size) {
                return ERR_INVAL;
            }

            if (!copy_to_user(user_buf, cwd, len)) {
                return ERR_BAD_PTR;
            }

            return len - 1;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

static inline uint64_t handle_mem(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case MEM_SBRK: {
            int64_t increment = (int64_t)regs->rsi;
            uint64_t old_brk = heap_pointer;

            if (increment == 0) {
                return old_brk;
            }

            if (increment < 0) {
                uint64_t dec = (uint64_t)(-(increment + 1)) + 1;
                if (heap_pointer < USER_START || dec > heap_pointer - USER_START) {
                    return ERR_INVAL;
                }
                heap_pointer -= dec;
                return old_brk;
            }

            uint64_t inc = (uint64_t)increment;
            if (inc > USER_LIMIT - heap_pointer) {
                return ERR_INVAL;
            }

            uint64_t new_brk = heap_pointer + inc;
            uint64_t page_start = ALIGN_DOWN(old_brk, PAGE_SIZE);
            uint64_t page_end = ALIGN_UP(new_brk, PAGE_SIZE);
            uint64_t flags = PAGE_USER_FLAGS | (cpu_supports_nx ? PAGE_NO_EXECUTE : 0);

            for (uint64_t va = page_start; va < page_end; va += PAGE_SIZE) {
                uint64_t phys = alloc_page();
                if (!phys) {
                    unmap_and_free_range(page_start, va);
                    return ERR_INVAL;
                }
                if (!map_page((uintptr_t)va, (uintptr_t)phys, flags)) {
                    free_page((uintptr_t)phys);
                    unmap_and_free_range(page_start, va);
                    return ERR_INVAL;
                }
                memset((void *)(uintptr_t)va, 0, PAGE_SIZE);
            }

            heap_pointer = new_brk;
            return old_brk;
        }

        case MEM_MAP: {
            uint64_t virt = regs->rsi;
            uint64_t size = regs->rdx;
            uint64_t user_flags = regs->r10;

            if (size == 0 || size > (16ULL * 1024 * 1024)) {
                return ERR_INVAL;
            }

            size_t aligned_size = (size_t)ALIGN_UP(size, PAGE_SIZE);
            if (virt == 0) {
                uint64_t base = ALIGN_UP(heap_pointer, PAGE_SIZE);
                if (aligned_size > USER_LIMIT - base) {
                    return ERR_INVAL;
                }
                virt = base;
                heap_pointer = base + aligned_size;
            } else {
                if ((virt % PAGE_SIZE) != 0 || !is_valid_user_ptr((const void *)(uintptr_t)virt, aligned_size)) {
                    return ERR_BAD_PTR;
                }
            }

            uint64_t pte_flags = PAGE_PRESENT | PAGE_USER;
            if (user_flags & PF_W) {
                pte_flags |= PAGE_WRITABLE;
            }
            if (!(user_flags & PF_X) && cpu_supports_nx) {
                pte_flags |= PAGE_NO_EXECUTE;
            }

            for (size_t off = 0; off < aligned_size; off += PAGE_SIZE) {
                uint64_t phys = alloc_page();
                if (!phys) {
                    unmap_and_free_range(virt, virt + off);
                    return ERR_INVAL;
                }
                if (!map_page((uintptr_t)(virt + off), (uintptr_t)phys, pte_flags)) {
                    free_page((uintptr_t)phys);
                    unmap_and_free_range(virt, virt + off);
                    return ERR_INVAL;
                }
                memset((void *)(uintptr_t)(virt + off), 0, PAGE_SIZE);
            }

            return virt;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

static inline uint64_t handle_ipc(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case 1: {
            const void *user_buf = (const void *)regs->rsi;
            size_t len = (size_t)regs->rdx;

            if (len == 0 || len > IPC_MSG_MAX) {
                return ERR_INVAL;
            }
            if (!copy_from_user(g_ipc_slot.data, user_buf, len)) {
                return ERR_BAD_PTR;
            }
            g_ipc_slot.len = len;
            g_ipc_slot.has_msg = true;
            return (uint64_t)len;
        }

        case 2: {
            void *user_buf = (void *)regs->rsi;
            size_t max_len = (size_t)regs->rdx;

            if (!g_ipc_slot.has_msg) {
                return 0;
            }
            if (max_len == 0 || !is_valid_user_ptr(user_buf, max_len)) {
                return ERR_BAD_PTR;
            }

            size_t to_copy = (g_ipc_slot.len < max_len) ? g_ipc_slot.len : max_len;
            if (!copy_to_user(user_buf, g_ipc_slot.data, to_copy)) {
                return ERR_BAD_PTR;
            }
            g_ipc_slot.has_msg = false;
            return (uint64_t)to_copy;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

#ifndef HTTP_URL_MAX
#define HTTP_URL_MAX   512
#endif
#ifndef HTTP_HOST_MAX
#define HTTP_HOST_MAX  256
#endif
#ifndef HTTP_PATH_MAX
#define HTTP_PATH_MAX  256
#endif
#ifndef HTTP_RESP_MAX
#define HTTP_RESP_MAX  4096
#endif

#ifndef ANSI_RED
#define ANSI_RED    "\x1b[31m"
#endif
#ifndef ANSI_YELLOW
#define ANSI_YELLOW "\x1b[33m"
#endif
#ifndef ANSI_BLUE
#define ANSI_BLUE   "\x1b[34m"
#endif
#ifndef ANSI_GREEN
#define ANSI_GREEN  "\x1b[32m"
#endif
#ifndef ANSI_RESET
#define ANSI_RESET  "\x1b[0m"
#endif

#ifndef LOG_ERR
#define LOG_ERR(fmt, ...)  sprintf(ANSI_RED   "[ERR] " fmt ANSI_RESET, ##__VA_ARGS__)
#endif
#ifndef LOG_WARN
#define LOG_WARN(fmt, ...) sprintf(ANSI_YELLOW "[WRN] " fmt ANSI_RESET, ##__VA_ARGS__)
#endif
#ifndef LOG_INFO
#define LOG_INFO(fmt, ...) sprintf(ANSI_BLUE  "[INF] " fmt ANSI_RESET, ##__VA_ARGS__)
#endif
#ifndef LOG_OK
#define LOG_OK(fmt, ...)   sprintf(ANSI_GREEN "[OK ] " fmt ANSI_RESET, ##__VA_ARGS__)
#endif

extern int  tls_connect(const uint8_t dst_ip[4], const uint8_t dst_mac[6],
                        uint16_t dst_port, const char *sni_host, uint32_t timeout_ms);
extern int  tls_send(const void *data, uint16_t len);
extern int  tls_recv(void *buffer, uint16_t capacity, uint32_t timeout_ms);
extern void tls_close(void);

typedef struct {
    const char *url;
    char       *out_body;
    uint64_t    out_cap;
    int32_t    *status;
} net_http_req_t;

static int net_ascii_tolower(int ch) {
    if (ch >= 'A' && ch <= 'Z') {
        return ch + ('a' - 'A');
    }
    return ch;
}

static int net_strncasecmp(const char *s1, const char *s2, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c1 = (unsigned char)net_ascii_tolower((unsigned char)s1[i]);
        unsigned char c2 = (unsigned char)net_ascii_tolower((unsigned char)s2[i]);
        if (c1 != c2) {
            return (int)c1 - (int)c2;
        }
        if (c1 == '\0') {
            return 0;
        }
    }
    return 0;
}

static int parse_http_status_code(const char *raw, size_t len) {
    int code = 0;
    size_t i = 0;
    while (i < len && raw[i] != ' ' && raw[i] != '\r' && raw[i] != '\n') {
        i++;
    }
    while (i < len && raw[i] == ' ') {
        i++;
    }
    while (i < len && raw[i] >= '0' && raw[i] <= '9') {
        code = code * 10 + (raw[i] - '0');
        i++;
    }
    return code > 0 ? code : -1;
}

static bool try_parse_ipv4_host(const char *text, uint8_t out_ip[4]) {
    if (!text || !*text || !out_ip) {
        return false;
    }

    for (size_t octet = 0; octet < 4; octet++) {
        if (*text < '0' || *text > '9') {
            return false;
        }

        unsigned value = 0;
        do {
            unsigned digit = (unsigned)(*text - '0');
            if (value > (255U - digit) / 10U) {
                return false;
            }
            value = value * 10U + digit;
            text++;
        } while (*text >= '0' && *text <= '9');

        out_ip[octet] = (uint8_t)value;
        if (octet < 3) {
            if (*text != '.') {
                return false;
            }
            text++;
        } else if (*text != '\0') {
            return false;
        }
    }

    return true;
}

static int parse_http_link(const char *url, char *host, size_t host_cap,
                           uint16_t *out_port, char *path, size_t path_cap) {
    if (!url || !*url || !host || host_cap < 2 || !out_port || !path || path_cap < 2) {
        return -1;
    }

    const char *p = url;
    const char *scheme_sep = strstr(p, "://");
    if (scheme_sep) {
        size_t scheme_len = (size_t)(scheme_sep - p);
        if (scheme_len != 4 || net_strncasecmp(p, "http", 4) != 0) {
            return -1;
        }
        p = scheme_sep + 3;
    }

    const char *slash = strchr(p, '/');
    const char *auth_end = slash ? slash : (p + strlen(p));
    if (auth_end == p) return -1;

    const char *colon = NULL;
    for (const char *c = p; c < auth_end; c++) {
        if (*c == ':') colon = c;
    }

    size_t host_len = (size_t)((colon ? colon : auth_end) - p);
    if (host_len == 0 || host_len >= host_cap) return -1;
    memcpy(host, p, host_len);
    host[host_len] = '\0';

    uint16_t port = 80;
    if (colon) {
        uint32_t val = 0;
        for (const char *c = colon + 1; c < auth_end; c++) {
            if (*c < '0' || *c > '9') return -1;
            val = val * 10U + (uint32_t)(*c - '0');
            if (val == 0 || val > UINT16_MAX) return -1;
        }
        port = (uint16_t)val;
    }
    *out_port = port;

    if (slash && *slash) {
        size_t path_len = strlen(slash);
        if (path_len >= path_cap) return -1;
        memcpy(path, slash, path_len + 1);
    } else {
        path[0] = '/';
        path[1] = '\0';
    }

    return 0;
}

static int parse_https_link(const char *url,
                            char *host_out, size_t host_cap,
                            uint16_t *port_out,
                            char *path_out, size_t path_cap) {
    if (!url || !host_out || host_cap == 0 || !port_out || !path_out || path_cap == 0) {
        return -1;
    }

    const char *prefix = "https://";
    size_t plen = strlen(prefix);
    if (strncmp(url, prefix, plen) != 0) {
        return -1;
    }

    const char *p = url + plen;
    if (*p == '\0' || *p == '/' || *p == ':') {
        return -1;
    }

    const char *slash = p;
    while (*slash != '\0' && *slash != '/') {
        slash++;
    }

    size_t authority_len = (size_t)(slash - p);
    const char *colon = p;
    while (colon < slash && *colon != ':') {
        colon++;
    }

    size_t host_len = (size_t)(colon - p);
    if (host_len == 0 || host_len + 1 > host_cap) {
        return -1;
    }
    memcpy(host_out, p, host_len);
    host_out[host_len] = '\0';

    uint16_t port = 443;
    if (colon < slash) {
        const char *q = colon + 1;
        if (q == slash) {
            return -1;
        }
        uint32_t val = 0;
        while (q < slash) {
            if (*q < '0' || *q > '9') {
                return -1;
            }
            val = val * 10u + (uint32_t)(*q - '0');
            if (val == 0 || val > 65535u) {
                return -1;
            }
            q++;
        }
        port = (uint16_t)val;
    }
    (void)authority_len;
    *port_out = port;

    if (*slash == '\0') {
        if (path_cap < 2) {
            return -1;
        }
        path_out[0] = '/';
        path_out[1] = '\0';
    } else {
        size_t path_len = strlen(slash);
        if (path_len + 1 > path_cap) {
            return -1;
        }
        memcpy(path_out, slash, path_len + 1);
    }

    return 0;
}

static uint64_t net_https_get(registers_t *regs, const uint8_t gateway_mac[6]) {
    uint32_t timeout_ms = (uint32_t)regs->rdx;
    if (timeout_ms == 0 || timeout_ms > NET_TIMEOUT_LIMIT_MS) {
        LOG_ERR("https invalid timeout=%u (max=%u)\n",
                timeout_ms, (unsigned)NET_TIMEOUT_LIMIT_MS);
        return ERR_INVAL;
    }

    net_http_req_t req;
    if (!copy_from_user(&req, (const void *)regs->rsi, sizeof(req))) {
        LOG_ERR("https copy_from_user(req) failed at user ptr 0x%llx\n",
                (unsigned long long)regs->rsi);
        return ERR_BAD_PTR;
    }
    if (req.out_cap < 2 || req.out_cap > HTTP_RESP_MAX) {
        LOG_ERR("https invalid out_cap=%llu (range 2..%u)\n",
                (unsigned long long)req.out_cap, (unsigned)HTTP_RESP_MAX);
        return ERR_INVAL;
    }
    if (!is_valid_user_ptr(req.out_body, (size_t)req.out_cap)) {
        LOG_ERR("https bad out_body ptr=0x%llx cap=%llu\n",
                (unsigned long long)(uintptr_t)req.out_body,
                (unsigned long long)req.out_cap);
        return ERR_BAD_PTR;
    }
    if (req.status != NULL && !is_valid_user_ptr(req.status, sizeof(int32_t))) {
        LOG_ERR("https bad status ptr=0x%llx\n",
                (unsigned long long)(uintptr_t)req.status);
        return ERR_BAD_PTR;
    }

    static char url[HTTP_URL_MAX];
    if (!copy_str_from_user(url, req.url, sizeof(url))) {
        LOG_ERR("https copy_str_from_user(url) failed ptr=0x%llx\n",
                (unsigned long long)(uintptr_t)req.url);
        return ERR_BAD_PTR;
    }

    static char host[HTTP_HOST_MAX];
    static char path[HTTP_PATH_MAX];
    uint16_t port = 443;
    if (parse_https_link(url, host, sizeof(host), &port, path, sizeof(path)) < 0) {
        LOG_ERR("https url parse failed url='%s'\n", url);
        return ERR_INVAL;
    }

    LOG_INFO("https target url='%s' host='%s' port=%u path='%s' timeout=%ums\n",
             url, host, (unsigned)port, path, timeout_ms);

    uint8_t ip[4];
    if (try_parse_ipv4_host(host, ip)) {
        if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) {
            LOG_ERR("https unspecified target ip 0.0.0.0 rejected\n");
            return ERR_INVAL;
        }
        LOG_OK("https ipv4 literal %u.%u.%u.%u\n", ip[0], ip[1], ip[2], ip[3]);
    } else {
        LOG_INFO("https resolving dns host='%s'\n", host);
        int dns_rc = net_resolve_ipv4(host, ip, timeout_ms);
        if (dns_rc < 0) {
            LOG_ERR("https dns failed host='%s' rc=%d\n", host, dns_rc);
            return (uint64_t)(int64_t)-1;
        }
        LOG_OK("https dns resolved '%s' -> %u.%u.%u.%u (rc=%d)\n",
               host, ip[0], ip[1], ip[2], ip[3], dns_rc);
    }

    static tls13_conn_t tls_conn;
    if (!tls13_connect(&tls_conn, ip, gateway_mac, port, host, timeout_ms)) {
        LOG_ERR("https tls13_connect failed dst=%u.%u.%u.%u:%u\n",
                ip[0], ip[1], ip[2], ip[3], (unsigned)port);
        return (uint64_t)(int64_t)-1;
    }
    LOG_OK("https tls13_connect established dst=%u.%u.%u.%u:%u\n",
           ip[0], ip[1], ip[2], ip[3], (unsigned)port);

    static char https_req[512];
    const char *a = "GET ";
    const char *b = " HTTP/1.1\r\nHost: ";
    const char *c = "\r\nConnection: close\r\n\r\n";
    size_t la = strlen(a);
    size_t lp = strlen(path);
    size_t lb = strlen(b);
    size_t lh = strlen(host);
    size_t lc = strlen(c);
    if (la + lp + lb + lh + lc >= sizeof(https_req)) {
        tls13_close(&tls_conn);
        LOG_ERR("https request header too long (%llu >= %llu)\n",
                (unsigned long long)(la + lp + lb + lh + lc),
                (unsigned long long)sizeof(https_req));
        return ERR_INVAL;
    }

    size_t pos = 0;
    memcpy(https_req + pos, a, la); pos += la;
    memcpy(https_req + pos, path, lp); pos += lp;
    memcpy(https_req + pos, b, lb); pos += lb;
    memcpy(https_req + pos, host, lh); pos += lh;
    memcpy(https_req + pos, c, lc); pos += lc;
    https_req[pos] = '\0';
    int n = (int)pos;

    int send_rc = tls13_write(&tls_conn, https_req, (size_t)n);
    if (send_rc < 0) {
        tls13_close(&tls_conn);
        LOG_ERR("https tls13_write failed len=%d rc=%d\n", n, send_rc);
        return (uint64_t)(int64_t)-1;
    }
    LOG_OK("https tls13_write sent=%d bytes rc=%d\n", n, send_rc);

    static char raw[HTTP_RESP_MAX];
    size_t total = 0;
    uint32_t slices = timeout_ms / 50U;
    if (slices == 0) slices = 1;

    for (uint32_t i = 0; i < slices && total < sizeof(raw) - 1; i++) {
        int r = tls13_read(&tls_conn, raw + total, sizeof(raw) - 1 - total, 50);
        if (r > 0) {
            total += (size_t)r;
        } else if (r == 0) {
            break;
        } else {
            LOG_WARN("https tls13_read error rc=%d after %llu bytes\n",
                     r, (unsigned long long)total);
            break;
        }
    }
    tls13_close(&tls_conn);

    if (total == 0) {
        LOG_ERR("https recv 0 bytes within %ums (slices=%u)\n",
                timeout_ms, slices);
        return (uint64_t)(int64_t)-1;
    }
    raw[total] = '\0';
    LOG_INFO("https recv total=%llu bytes\n", (unsigned long long)total);

    int status = parse_http_status_code(raw, total);
    if (status <= 0) {
        LOG_WARN("https status parse failed on %llu bytes\n",
                 (unsigned long long)total);
    } else if (status >= 400) {
        LOG_WARN("https response status=%d\n", status);
    } else {
        LOG_OK("https response status=%d\n", status);
    }

    if (req.status != NULL && status > 0) {
        int32_t st = (int32_t)status;
        if (!copy_to_user(req.status, &st, sizeof(st))) {
            LOG_ERR("https copy_to_user(status) failed ptr=0x%llx\n",
                    (unsigned long long)(uintptr_t)req.status);
            return ERR_BAD_PTR;
        }
    }

    const char *body = NULL;
    for (size_t i = 0; i + 3 < total; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' &&
            raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            body = raw + i + 4;
            break;
        }
    }
    if (!body) {
        LOG_ERR("https missing CRLFCRLF header end in %llu bytes\n",
                (unsigned long long)total);
        return (uint64_t)(int64_t)-1;
    }

    size_t blen = (size_t)((raw + total) - body);
    size_t max_copy = (size_t)req.out_cap - 1;
    if (blen > max_copy) {
        LOG_WARN("https body truncated from %llu to %llu bytes\n",
                 (unsigned long long)blen, (unsigned long long)max_copy);
        blen = max_copy;
    }

    if (!copy_to_user(req.out_body, body, blen)) {
        LOG_ERR("https copy_to_user(out_body) failed ptr=0x%llx len=%llu\n",
                (unsigned long long)(uintptr_t)req.out_body,
                (unsigned long long)blen);
        return ERR_BAD_PTR;
    }
    char nul = '\0';
    if (!copy_to_user(req.out_body + blen, &nul, 1)) {
        LOG_ERR("https copy_to_user(NUL) failed\n");
        return ERR_BAD_PTR;
    }

    LOG_OK("https complete body_len=%llu status=%d\n",
           (unsigned long long)blen, status);
    return (uint64_t)blen;
}

static inline uint64_t handle_net(registers_t *regs) {
    static const uint8_t gateway_mac[6] = {
        0x52, 0x55, 0x0A, 0x00, 0x02, 0x02
    };

    LOG_INFO("net enter op=%llu rsi=0x%llx rdx=0x%llx r10=0x%llx\n",
             (unsigned long long)regs->rdi,
             (unsigned long long)regs->rsi,
             (unsigned long long)regs->rdx,
             (unsigned long long)regs->r10);

    switch (regs->rdi) {
        case NET_HTTPS_GET:
            return net_https_get(regs, gateway_mac);
        
        case NET_HTTP_GET: {
            uint32_t timeout_ms = (uint32_t)regs->rdx;
            if (timeout_ms == 0 || timeout_ms > NET_TIMEOUT_LIMIT_MS) {
                LOG_ERR("http invalid timeout=%u (max=%u)\n",
                        timeout_ms, (unsigned)NET_TIMEOUT_LIMIT_MS);
                return ERR_INVAL;
            }

            net_http_req_t req;
            if (!copy_from_user(&req, (const void *)regs->rsi, sizeof(req))) {
                LOG_ERR("http copy_from_user(req) failed at user ptr 0x%llx\n",
                        (unsigned long long)regs->rsi);
                return ERR_BAD_PTR;
            }
            if (req.out_cap < 2 || req.out_cap > HTTP_RESP_MAX) {
                LOG_ERR("http invalid out_cap=%llu (range 2..%u)\n",
                        (unsigned long long)req.out_cap, (unsigned)HTTP_RESP_MAX);
                return ERR_INVAL;
            }
            if (!is_valid_user_ptr(req.out_body, (size_t)req.out_cap)) {
                LOG_ERR("http bad out_body ptr=0x%llx cap=%llu\n",
                        (unsigned long long)(uintptr_t)req.out_body,
                        (unsigned long long)req.out_cap);
                return ERR_BAD_PTR;
            }
            if (req.status != NULL && !is_valid_user_ptr(req.status, sizeof(int32_t))) {
                LOG_ERR("http bad status ptr=0x%llx\n",
                        (unsigned long long)(uintptr_t)req.status);
                return ERR_BAD_PTR;
            }

            static char url[HTTP_URL_MAX];
            if (!copy_str_from_user(url, req.url, sizeof(url))) {
                LOG_ERR("http copy_str_from_user(url) failed ptr=0x%llx\n",
                        (unsigned long long)(uintptr_t)req.url);
                return ERR_BAD_PTR;
            }

            static char host[HTTP_HOST_MAX];
            static char path[HTTP_PATH_MAX];
            uint16_t port = 80;
            if (parse_http_link(url, host, sizeof(host), &port, path, sizeof(path)) < 0) {
                LOG_ERR("http url parse failed url='%s'\n", url);
                return ERR_INVAL;
            }

            LOG_INFO("http target url='%s' host='%s' port=%u path='%s' timeout=%ums\n",
                     url, host, (unsigned)port, path, timeout_ms);

            uint8_t ip[4];
            if (try_parse_ipv4_host(host, ip)) {
                if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) {
                    LOG_ERR("http unspecified target ip 0.0.0.0 rejected\n");
                    return ERR_INVAL;
                }
                LOG_OK("http ipv4 literal %u.%u.%u.%u\n", ip[0], ip[1], ip[2], ip[3]);
            } else {
                LOG_INFO("http resolving dns host='%s'\n", host);
                int dns_rc = net_resolve_ipv4(host, ip, timeout_ms);
                if (dns_rc < 0) {
                    LOG_ERR("http dns failed host='%s' rc=%d\n", host, dns_rc);
                    return (uint64_t)(int64_t)-1;
                }
                LOG_OK("http dns resolved '%s' -> %u.%u.%u.%u (rc=%d)\n",
                       host, ip[0], ip[1], ip[2], ip[3], dns_rc);
            }

            int conn_rc = tcp_connect(ip, gateway_mac, port, timeout_ms);
            if (conn_rc < 0) {
                LOG_ERR("http tcp_connect failed dst=%u.%u.%u.%u:%u rc=%d\n",
                        ip[0], ip[1], ip[2], ip[3], (unsigned)port, conn_rc);
                return (uint64_t)(int64_t)-1;
            }
            LOG_OK("http tcp_connect established dst=%u.%u.%u.%u:%u rc=%d\n",
                   ip[0], ip[1], ip[2], ip[3], (unsigned)port, conn_rc);

            static char http_req[512];
            const char *a = "GET ";
            const char *b = " HTTP/1.1\r\nHost: ";
            const char *c = "\r\nConnection: close\r\n\r\n";
            size_t la = strlen(a);
            size_t lp = strlen(path);
            size_t lb = strlen(b);
            size_t lh = strlen(host);
            size_t lc = strlen(c);
            if (la + lp + lb + lh + lc >= sizeof(http_req)) {
                tcp_close();
                LOG_ERR("http request header too long (%llu >= %llu)\n",
                        (unsigned long long)(la + lp + lb + lh + lc),
                        (unsigned long long)sizeof(http_req));
                return ERR_INVAL;
            }

            size_t pos = 0;
            memcpy(http_req + pos, a, la); pos += la;
            memcpy(http_req + pos, path, lp); pos += lp;
            memcpy(http_req + pos, b, lb); pos += lb;
            memcpy(http_req + pos, host, lh); pos += lh;
            memcpy(http_req + pos, c, lc); pos += lc;
            http_req[pos] = '\0';
            int n = (int)pos;

            int send_rc = tcp_send((const uint8_t *)http_req, (uint16_t)n);
            if (send_rc < 0) {
                tcp_close();
                LOG_ERR("http tcp_send failed len=%d rc=%d\n", n, send_rc);
                return (uint64_t)(int64_t)-1;
            }
            LOG_OK("http tcp_send sent=%d bytes rc=%d\n", n, send_rc);

            static char raw[HTTP_RESP_MAX];
            size_t total = 0;
            uint32_t slices = timeout_ms / 50U;
            if (slices == 0) slices = 1;

            for (uint32_t i = 0; i < slices && total < sizeof(raw) - 1; i++) {
                int r = tcp_recv((uint8_t *)(raw + total),
                                 (uint16_t)(sizeof(raw) - 1 - total), 50);
                if (r > 0) {
                    total += (size_t)r;
                } else if (r < 0) {
                    LOG_WARN("http tcp_recv error rc=%d after %llu bytes\n",
                             r, (unsigned long long)total);
                    break;
                }
            }
            tcp_close();

            if (total == 0) {
                LOG_ERR("http recv 0 bytes within %ums (slices=%u)\n",
                        timeout_ms, slices);
                return (uint64_t)(int64_t)-1;
            }
            raw[total] = '\0';
            LOG_INFO("http recv total=%llu bytes\n", (unsigned long long)total);

            int status = parse_http_status_code(raw, total);
            if (status <= 0) {
                LOG_WARN("http status parse failed on %llu bytes\n",
                         (unsigned long long)total);
            } else if (status >= 400) {
                LOG_WARN("http response status=%d\n", status);
            } else {
                LOG_OK("http response status=%d\n", status);
            }

            if (req.status != NULL && status > 0) {
                int32_t st = (int32_t)status;
                if (!copy_to_user(req.status, &st, sizeof(st))) {
                    LOG_ERR("http copy_to_user(status) failed ptr=0x%llx\n",
                            (unsigned long long)(uintptr_t)req.status);
                    return ERR_BAD_PTR;
                }
            }

            const char *body = NULL;
            for (size_t i = 0; i + 3 < total; i++) {
                if (raw[i] == '\r' && raw[i + 1] == '\n' &&
                    raw[i + 2] == '\r' && raw[i + 3] == '\n') {
                    body = raw + i + 4;
                    break;
                }
            }
            if (!body) {
                LOG_ERR("http missing CRLFCRLF header end in %llu bytes\n",
                        (unsigned long long)total);
                return (uint64_t)(int64_t)-1;
            }

            size_t blen = (size_t)((raw + total) - body);
            size_t max_copy = (size_t)req.out_cap - 1;
            if (blen > max_copy) {
                LOG_WARN("http body truncated from %llu to %llu bytes\n",
                         (unsigned long long)blen, (unsigned long long)max_copy);
                blen = max_copy;
            }

            if (!copy_to_user(req.out_body, body, blen)) {
                LOG_ERR("http copy_to_user(out_body) failed ptr=0x%llx len=%llu\n",
                        (unsigned long long)(uintptr_t)req.out_body,
                        (unsigned long long)blen);
                return ERR_BAD_PTR;
            }
            char nul = '\0';
            if (!copy_to_user(req.out_body + blen, &nul, 1)) {
                LOG_ERR("http copy_to_user(NUL) failed\n");
                return ERR_BAD_PTR;
            }

            LOG_OK("http complete body_len=%llu status=%d\n",
                   (unsigned long long)blen, status);
            return (uint64_t)blen;
        }

        case NET_PING: {
            uint8_t address[4];
            uint32_t timeout_ms = (uint32_t)regs->rdx;
            if (timeout_ms == 0 || timeout_ms > NET_TIMEOUT_LIMIT_MS) {
                LOG_ERR("ping invalid timeout=%u\n", timeout_ms);
                return ERR_INVAL;
            }
            if (!copy_from_user(address, (const void *)regs->rsi, sizeof(address))) {
                LOG_ERR("ping copy_from_user(addr) failed ptr=0x%llx\n",
                        (unsigned long long)regs->rsi);
                return ERR_BAD_PTR;
            }
            if (address[0] == 0 && address[1] == 0 && address[2] == 0 && address[3] == 0) {
                LOG_WARN("ping target is 0.0.0.0\n");
            }
            int ping_rc = net_ping_ipv4(address, timeout_ms);
            if (ping_rc < 0) {
                LOG_ERR("ping failed dst=%u.%u.%u.%u timeout=%ums rc=%d\n",
                        address[0], address[1], address[2], address[3],
                        timeout_ms, ping_rc);
            } else {
                LOG_OK("ping reply dst=%u.%u.%u.%u timeout=%ums rc=%d\n",
                       address[0], address[1], address[2], address[3],
                       timeout_ms, ping_rc);
            }
            return (uint64_t)(int64_t)ping_rc;
        }

        case NET_DNS_RESOLVE: {
            static char hostname[256];
            uint8_t address[4];
            uint32_t timeout_ms = (uint32_t)regs->r10;
            if (timeout_ms == 0 || timeout_ms > NET_TIMEOUT_LIMIT_MS) {
                LOG_ERR("dns invalid timeout=%u\n", timeout_ms);
                return ERR_INVAL;
            }
            if (!copy_str_from_user(hostname, (const char *)regs->rsi,
                                    sizeof(hostname)) ||
                !is_valid_user_ptr((const void *)regs->rdx, sizeof(address))) {
                LOG_ERR("dns bad ptr host=0x%llx out=0x%llx\n",
                        (unsigned long long)regs->rsi,
                        (unsigned long long)regs->rdx);
                return ERR_BAD_PTR;
            }
            int rc = net_resolve_ipv4(hostname, address, timeout_ms);
            if (rc != 0) {
                LOG_ERR("dns failed host='%s' timeout=%ums rc=%d\n",
                        hostname, timeout_ms, rc);
                return (uint64_t)(int64_t)rc;
            }
            if (!copy_to_user((void *)regs->rdx, address, sizeof(address))) {
                LOG_ERR("dns copy_to_user failed ptr=0x%llx\n",
                        (unsigned long long)regs->rdx);
                return ERR_BAD_PTR;
            }
            LOG_OK("dns resolved '%s' -> %u.%u.%u.%u\n",
                   hostname, address[0], address[1], address[2], address[3]);
            return 0;
        }

        case NET_TCP_CONNECT: {
            uint8_t address[4];
            uint64_t port = regs->rdx;
            uint64_t timeout_ms = regs->r10;
            if (port == 0 || port > UINT16_MAX ||
                timeout_ms == 0 || timeout_ms > NET_TIMEOUT_LIMIT_MS) {
                LOG_ERR("tcp_connect invalid port=%llu timeout=%llu\n",
                        (unsigned long long)port, (unsigned long long)timeout_ms);
                return ERR_INVAL;
            }
            if (!copy_from_user(address, (const void *)regs->rsi, sizeof(address))) {
                LOG_ERR("tcp_connect bad addr ptr=0x%llx\n",
                        (unsigned long long)regs->rsi);
                return ERR_BAD_PTR;
            }
            int rc = tcp_connect(address, gateway_mac, (uint16_t)port, (uint32_t)timeout_ms);
            if (rc < 0) {
                LOG_ERR("tcp_connect failed dst=%u.%u.%u.%u:%llu rc=%d\n",
                        address[0], address[1], address[2], address[3],
                        (unsigned long long)port, rc);
            } else {
                LOG_OK("tcp_connect ok dst=%u.%u.%u.%u:%llu rc=%d\n",
                       address[0], address[1], address[2], address[3],
                       (unsigned long long)port, rc);
            }
            return (uint64_t)(int64_t)rc;
        }

        case NET_TCP_SEND: {
            uint64_t length = regs->rdx;
            if (length > NET_IO_LIMIT) {
                LOG_ERR("tcp_send len=%llu exceeds NET_IO_LIMIT=%u\n",
                        (unsigned long long)length, (unsigned)NET_IO_LIMIT);
                return ERR_INVAL;
            }
            if (length == 0) {
                LOG_WARN("tcp_send len=0\n");
                return (uint64_t)(int64_t)tcp_send(NULL, 0);
            }
            static uint8_t buffer[NET_IO_LIMIT];
            if (!copy_from_user(buffer, (const void *)regs->rsi, (size_t)length)) {
                LOG_ERR("tcp_send bad buf ptr=0x%llx len=%llu\n",
                        (unsigned long long)regs->rsi, (unsigned long long)length);
                return ERR_BAD_PTR;
            }
            int rc = tcp_send(buffer, (uint16_t)length);
            if (rc < 0) {
                LOG_ERR("tcp_send failed len=%llu rc=%d\n",
                        (unsigned long long)length, rc);
            } else {
                LOG_OK("tcp_send sent=%llu rc=%d\n",
                       (unsigned long long)length, rc);
            }
            return (uint64_t)(int64_t)rc;
        }

        case NET_TCP_RECV: {
            uint64_t capacity = regs->rdx;
            uint64_t timeout_ms = regs->r10;
            if (capacity == 0 || capacity > NET_IO_LIMIT ||
                timeout_ms == 0 || timeout_ms > NET_TIMEOUT_LIMIT_MS) {
                LOG_ERR("tcp_recv invalid cap=%llu timeout=%llu\n",
                        (unsigned long long)capacity, (unsigned long long)timeout_ms);
                return ERR_INVAL;
            }
            if (!is_valid_user_ptr((const void *)regs->rsi, (size_t)capacity)) {
                LOG_ERR("tcp_recv bad buf ptr=0x%llx cap=%llu\n",
                        (unsigned long long)regs->rsi, (unsigned long long)capacity);
                return ERR_BAD_PTR;
            }
            static uint8_t buffer[NET_IO_LIMIT];
            int received = tcp_recv(buffer, (uint16_t)capacity, (uint32_t)timeout_ms);
            if (received < 0) {
                LOG_ERR("tcp_recv failed cap=%llu timeout=%llums rc=%d\n",
                        (unsigned long long)capacity,
                        (unsigned long long)timeout_ms, received);
                return (uint64_t)(int64_t)received;
            }
            if (received == 0) {
                LOG_WARN("tcp_recv timeout 0 bytes cap=%llu timeout=%llums\n",
                         (unsigned long long)capacity, (unsigned long long)timeout_ms);
                return 0;
            }
            if (!copy_to_user((void *)regs->rsi, buffer, (size_t)received)) {
                LOG_ERR("tcp_recv copy_to_user failed ptr=0x%llx len=%d\n",
                        (unsigned long long)regs->rsi, received);
                return ERR_BAD_PTR;
            }
            LOG_OK("tcp_recv got=%d bytes cap=%llu\n",
                   received, (unsigned long long)capacity);
            return (uint64_t)received;
        }

        case NET_TCP_CLOSE: {
            tcp_close();
            LOG_INFO("tcp_close socket closed\n");
            return 0;
        }

        default:
            LOG_ERR("net unknown opcode=%llu\n", (unsigned long long)regs->rdi);
            return ERR_UNKNOWN_OPCODE;
    }
}
extern int run(char* filename, size_t file_size, int argc, char** argv);
extern int create(char* filename, size_t file_size, int argc, char** argv);


static inline uint64_t handle_proc(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case 1: {
            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, (const char *)regs->rsi, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            size_t file_size = (size_t)regs->rdx;
            /* x86_64 `syscall` clobbers RCX with return RIP; read argc from r10/r9 if passed there */
            int argc = (int)regs->r10;
            const char *const *user_argv = (const char *const *)regs->r8;

            static char kargv_storage[MAX_EXEC_ARGS][MAX_ARG_LEN];
            static char *kargv_ptrs[MAX_EXEC_ARGS + 1];

            if (argc < 0 || argc > MAX_EXEC_ARGS) {
                return ERR_INVAL;
            }

            if (argc > 0) {
                if (!user_argv || !is_valid_user_ptr(user_argv, (size_t)argc * sizeof(char *))) {
                    return ERR_BAD_PTR;
                }
                for (int i = 0; i < argc; i++) {
                    const char *uarg = NULL;
                    if (!copy_from_user(&uarg, &user_argv[i], sizeof(uarg))) {
                        return ERR_BAD_PTR;
                    }
                    if (!uarg) {
                        argc = i;
                        break;
                    }
                    if (!copy_str_from_user(kargv_storage[i], uarg, MAX_ARG_LEN)) {
                        return ERR_BAD_PTR;
                    }
                    kargv_ptrs[i] = kargv_storage[i];
                }
            }
            kargv_ptrs[argc] = NULL;

            sprintf("[SYSCALL] PROC spawn: file=%s size=%llu argc=%d argv=%p\n",
                    kfilename, (unsigned long long)file_size, argc, (void *)user_argv);

            uint64_t saved_kernel_rsp = bsp_cpu_data.kernel_rsp;
            uint64_t saved_user_scratch = bsp_cpu_data.user_rsp_scratch;
            uint64_t saved_heap = heap_pointer;

            uint64_t stack_bottom = (uint64_t)&syscall_stack[0];
            uint64_t sp_now = current_rsp_u64();
            uint64_t child_rsp = (sp_now - 256ULL) & ~0xFULL;

            if (child_rsp > stack_bottom + 4096ULL && child_rsp <= saved_kernel_rsp) {
                bsp_cpu_data.kernel_rsp = child_rsp;
            } else if (saved_kernel_rsp > stack_bottom + NESTED_SYSCALL_SLICE) {
                bsp_cpu_data.kernel_rsp = (saved_kernel_rsp - NESTED_SYSCALL_SLICE) & ~0xFULL;
            }

            heap_pointer = USER_START;
            refresh_kernel_gs_base();

            sprintf("[PROC] Before");
            int run_result = run(kfilename, file_size, argc,
                                 (argc > 0) ? kargv_ptrs : NULL);
            sprintf("[PROC] After");

            bsp_cpu_data.kernel_rsp = saved_kernel_rsp;
            bsp_cpu_data.user_rsp_scratch = saved_user_scratch;
            heap_pointer = saved_heap;

            sprintf("[PROC] restore:\n");
            sprintf("  saved_kernel_rsp=0x%llx\n", saved_kernel_rsp);
            sprintf("  current_kernel_rsp=0x%llx\n", bsp_cpu_data.kernel_rsp);
            sprintf("  saved_user_scratch=0x%llx\n", saved_user_scratch);
            sprintf("  current_user_scratch=0x%llx\n",
                    bsp_cpu_data.user_rsp_scratch);
            sprintf("  saved_heap=0x%llx\n", saved_heap);
            sprintf("  current_heap=0x%llx\n", heap_pointer);

            refresh_kernel_gs_base();
            return run_result == 0 ? 0 : ERR_INVAL;
        }

        case 3: {
            sprintf("[SYSCALL] PROC exit\n");
            cleanup_pages();
            reset_syscall_run_state();
            heap_pointer = USER_START;
            if (kernel_program_launcher_rsp == 0) {
                halt();
            }
            syscall_exit_to_launcher();
            return 0;
        }

        case 2: {
            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, (const char *)regs->rsi, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            size_t file_size = (size_t)regs->rdx;
            int argc = (int)regs->r10;
            const char *const *user_argv = (const char *const *)regs->r8;

            static char kargv_storage[MAX_EXEC_ARGS][MAX_ARG_LEN];
            static char *kargv_ptrs[MAX_EXEC_ARGS + 1];

            if (argc < 0 || argc > MAX_EXEC_ARGS) {
                return ERR_INVAL;
            }

            if (argc > 0) {
                if (!user_argv || !is_valid_user_ptr(user_argv, (size_t)argc * sizeof(char *))) {
                    return ERR_BAD_PTR;
                }
                for (int i = 0; i < argc; i++) {
                    const char *uarg = NULL;
                    if (!copy_from_user(&uarg, &user_argv[i], sizeof(uarg))) {
                        return ERR_BAD_PTR;
                    }
                    if (!uarg) {
                        argc = i;
                        break;
                    }
                    if (!copy_str_from_user(kargv_storage[i], uarg, MAX_ARG_LEN)) {
                        return ERR_BAD_PTR;
                    }
                    kargv_ptrs[i] = kargv_storage[i];
                }
            }
            kargv_ptrs[argc] = NULL;

            sprintf("[SYSCALL] PROC create: file=%s size=%llu argc=%d argv=%p\n",
                    kfilename, (unsigned long long)file_size, argc, (void *)user_argv);

            int pid = create(kfilename, file_size, argc,
                             (argc > 0) ? kargv_ptrs : NULL);
            return (pid >= 0) ? (uint64_t)pid : ERR_INVAL;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

uint64_t syscall_handler(registers_t *regs) {
    sprintf("[SYSCALL] rax=%llu rdi=%llu rsi=%llu\n", regs->rax, regs->rdi, regs->rsi);
    switch (regs->rax) {
        case TEXT: {
            return handle_text(regs);
        }

        case DOGE: {
            return handle_doge(regs);
        }

        case FS: {
            return handle_fs(regs);
        }

        case MEM: {
            return handle_mem(regs);
        }

        case IPC: {
            return handle_ipc(regs);
        }

        case PROC: {
            return handle_proc(regs);
        }

        case NET: {
            return handle_net(regs);
        }

        default: {
            printf("Unknown syscall attempted to execute: %llu\n", regs->rax);
            return ERR_UNKNOWN_SYSCALL;
        }
    }
}

void init_syscalls(void) {
    uint32_t max_basic_leaf;
    uint32_t cpuid_ebx;
    uint32_t cpuid_ecx;
    uint32_t cpuid_edx;
    __asm__ volatile (
        "cpuid"
        : "=a"(max_basic_leaf), "=b"(cpuid_ebx),
          "=c"(cpuid_ecx), "=d"(cpuid_edx)
        : "a"(0), "c"(0)
    );
    (void)cpuid_ebx;
    (void)cpuid_edx;
    if (max_basic_leaf >= 1) {
        uint32_t basic_features;
        __asm__ volatile (
            "cpuid"
            : "=a"(basic_features), "=b"(cpuid_ebx),
              "=c"(cpuid_ecx), "=d"(cpuid_edx)
            : "a"(1), "c"(0)
        );
        (void)basic_features;
        cpu_supports_rdrand = (cpuid_ecx & (1U << 30)) != 0;
    }

    uint32_t max_extended_leaf;
    __asm__ volatile (
        "cpuid"
        : "=a"(max_extended_leaf), "=b"(cpuid_ebx),
          "=c"(cpuid_ecx), "=d"(cpuid_edx)
        : "a"(0x80000000U), "c"(0)
    );
    (void)cpuid_ebx;
    (void)cpuid_ecx;
    if (max_extended_leaf >= 0x80000001U) {
        uint32_t extended_features;
        __asm__ volatile (
            "cpuid"
            : "=a"(extended_features), "=b"(cpuid_ebx),
              "=c"(cpuid_ecx), "=d"(cpuid_edx)
            : "a"(0x80000001U), "c"(0)
        );
        (void)extended_features;
        cpu_supports_nx = (cpuid_edx & (1U << 20)) != 0;
    }

    uint64_t efer = rdmsr(MSR_IA32_EFER) | EFER_SCE;
    if (cpu_supports_nx) {
        efer |= EFER_NXE;
    }
    wrmsr(MSR_IA32_EFER, efer);

    uint64_t kernel_cs = 0x08;
    uint64_t user_base = 0x10;

    uint64_t star = (kernel_cs << 32) | (user_base << 48);
    wrmsr(MSR_IA32_STAR, star);

    wrmsr(MSR_IA32_LSTAR, (uint64_t)syscall_entry);
    wrmsr(MSR_IA32_FMASK, RFLAGS_IF | RFLAGS_TF | RFLAGS_DF);

    bsp_cpu_data.kernel_rsp = (uint64_t)&syscall_stack[sizeof(syscall_stack)];
    bsp_cpu_data.user_rsp_scratch = 0;

    refresh_kernel_gs_base();

    uint64_t gs_base = (uint64_t)&bsp_cpu_data;
    uint64_t readback_gs = rdmsr(MSR_IA32_KERNEL_GS_BASE);
    sprintf("[SYSCALL] init: lstar=0x%llx kernel_rsp=0x%llx gs_base=0x%llx readback=0x%llx nx=%d rdrand=%d\n",
            (uint64_t)syscall_entry,
            bsp_cpu_data.kernel_rsp,
            gs_base,
            readback_gs,
            cpu_supports_nx ? 1 : 0,
            cpu_supports_rdrand ? 1 : 0);
}