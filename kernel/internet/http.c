#include <dogeio.h>
#include <string.h>
#include <stdint.h>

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

int http_fetch(const char *host, uint16_t port, const char *path,
               char *out_body, size_t out_cap, uint32_t timeout_ms) {
    if (!host || !path || !out_body || out_cap < 2) return -1;

    uint8_t ip[4];
    if (net_resolve_ipv4(host, ip, timeout_ms) < 0) return -1;
    if (tcp_connect(ip, NULL, port, timeout_ms) < 0) return -1;

    char req[512];
    size_t pos = 0;
    const char *a = "GET ";
    const char *b = " HTTP/1.1\r\nHost: ";
    const char *c = "\r\nConnection: close\r\n\r\n";

    size_t la = strlen(a);
    size_t lp = strlen(path);
    size_t lb = strlen(b);
    size_t lh = strlen(host);
    size_t lc = strlen(c);
    if (la + lp + lb + lh + lc >= sizeof(req)) {
        tcp_close();
        return -1;
    }

    memcpy(req + pos, a, la); pos += la;
    memcpy(req + pos, path, lp); pos += lp;
    memcpy(req + pos, b, lb); pos += lb;
    memcpy(req + pos, host, lh); pos += lh;
    memcpy(req + pos, c, lc); pos += lc;
    req[pos] = '\0';

    if (tcp_send(req, (uint16_t)pos) < 0) {
        tcp_close();
        return -1;
    }

    char raw[4096];
    size_t total = 0;
    uint32_t slices = timeout_ms / 50U;
    if (slices == 0) slices = 1;

    for (uint32_t i = 0; i < slices && total < sizeof(raw) - 1; i++) {
        int r = tcp_recv(raw + total, (uint16_t)(sizeof(raw) - 1 - total), 50);
        if (r > 0) {
            total += (size_t)r;
        } else if (r < 0) {
            break;
        }
    }
    tcp_close();

    if (total == 0) return -1;
    raw[total] = '\0';

    int status = parse_http_status_code(raw, total);
    sprintf("%d\n", status);

    const char *body = NULL;
    for (size_t i = 0; i + 3 < total; i++) {
        if (raw[i] == '\r' && raw[i + 1] == '\n' &&
            raw[i + 2] == '\r' && raw[i + 3] == '\n') {
            body = raw + i + 4;
            break;
        }
    }
    if (!body) return -1;

    size_t blen = (size_t)((raw + total) - body);
    if (blen >= out_cap) blen = out_cap - 1;
    memcpy(out_body, body, blen);
    out_body[blen] = '\0';
    return (int)blen;
}