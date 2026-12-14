#ifndef NET_H
#define NET_H

#include <stdint.h>
#include <bool.h>
#include <dogeio.h>
#include <syscalls.h>
#include "inter.h"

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

#endif