#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

extern void sleep_ms(uint64_t ms);
extern int http_fetch(const char *host, uint16_t port, const char *path,
                      char *out_body, size_t out_cap, uint32_t timeout_ms);

#define ETH_MAX_FRAME    1514
#define MAX_UDP_PAYLOAD  (1500 - 20 - 8)
#define MAX_ICMP_PAYLOAD (1500 - 20 - 8)

typedef struct __attribute__((packed)) {
    uint8_t  dst[6];
    uint8_t  src[6];
    uint16_t ethertype;
    uint16_t htype;
    uint16_t ptype;
    uint8_t  hlen;
    uint8_t  plen;
    uint16_t oper;
    uint8_t  sha[6];
    uint8_t  spa[4];
    uint8_t  tha[6];
    uint8_t  tpa[4];
} arp_pkt_t;

typedef struct __attribute__((packed)) {
    uint8_t  dst[6];
    uint8_t  src[6];
    uint16_t ethertype;
    uint8_t  ver_ihl;
    uint8_t  tos;
    uint16_t tot_len;
    uint16_t id;
    uint16_t frag_off;
    uint8_t  ttl;
    uint8_t  proto;
    uint16_t ip_csum;
    uint8_t  src_ip[4];
    uint8_t  dst_ip[4];
    uint8_t  icmp_type;
    uint8_t  icmp_code;
    uint16_t icmp_csum;
    uint16_t icmp_id;
    uint16_t icmp_seq;
    char     payload[];
} icmp_pkt_t;

typedef struct __attribute__((packed)) {
    uint8_t  dst[6];
    uint8_t  src[6];
    uint16_t ethertype;
    uint8_t  ver_ihl;
    uint8_t  tos;
    uint16_t tot_len;
    uint16_t id;
    uint16_t frag_off;
    uint8_t  ttl;
    uint8_t  proto;
    uint16_t ip_csum;
    uint8_t  src_ip[4];
    uint8_t  dst_ip[4];
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t udp_len;
    uint16_t udp_csum;
    char     payload[];
} udp_pkt_t;

static uint8_t g_test_gw_mac[6] = { 0x52, 0x55, 0x0A, 0x00, 0x02, 0x02 };

static inline uint16_t bswap16(uint16_t v) {
    return (uint16_t)((v << 8) | (v >> 8));
}

static uint16_t net_checksum(const void *data, size_t len) {
    const uint16_t *p = (const uint16_t *)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += *p++;
        len -= 2;
    }
    if (len) {
        sum += *(const uint8_t *)p;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static bool parse_http_url(const char *url, char *host_out, size_t host_cap,
                           uint16_t *port_out, char *path_out, size_t path_cap) {
    if (!url || !host_out || !port_out || !path_out || host_cap < 2 || path_cap < 2) {
        return false;
    }

    const char *p = url;
    const char *prefix = "http://";
    size_t plen = strlen(prefix);
    if (strncmp(p, prefix, plen) == 0) {
        p += plen;
    }

    const char *slash = p;
    while (*slash && *slash != '/') {
        slash++;
    }

    const char *colon = p;
    while (colon < slash && *colon != ':') {
        colon++;
    }

    size_t hlen = (size_t)((colon < slash ? colon : slash) - p);
    if (hlen == 0 || hlen >= host_cap) {
        return false;
    }
    memcpy(host_out, p, hlen);
    host_out[hlen] = '\0';

    uint16_t port = 80;
    if (colon < slash) {
        uint32_t val = 0;
        const char *q = colon + 1;
        bool has_digits = false;
        while (q < slash) {
            if (*q < '0' || *q > '9') {
                return false;
            }
            has_digits = true;
            val = val * 10U + (uint32_t)(*q - '0');
            if (val > 65535U) {
                return false;
            }
            q++;
        }
        if (!has_digits || val == 0) {
            return false;
        }
        port = (uint16_t)val;
    }
    *port_out = port;

    if (*slash == '\0') {
        path_out[0] = '/';
        path_out[1] = '\0';
    } else {
        size_t pa_len = strlen(slash);
        if (pa_len >= path_cap) {
            return false;
        }
        memcpy(path_out, slash, pa_len + 1);
    }

    return true;
}

int net_ping_http_url(const char *url, uint32_t timeout_ms) {
    char host[128];
    char path[256];
    uint16_t port = 80;
    if (!parse_http_url(url, host, sizeof(host), &port, path, sizeof(path))) {
        return -1;
    }

    uint8_t ip[4] = {0};
    int dns_rc = net_resolve_ipv4(host, ip, timeout_ms);
    if (dns_rc < 0) {
        return dns_rc;
    }

    int conn_rc = tcp_connect(ip, g_test_gw_mac, port, timeout_ms);
    if (conn_rc < 0) {
        return conn_rc;
    }

    char req[512];
    size_t pos = 0;
    const char *a = "GET ";
    const char *b = " HTTP/1.1\r\nHost: ";
    const char *c = "\r\nConnection: close\r\n\r\n";

    memcpy(req + pos, a, strlen(a)); pos += strlen(a);
    memcpy(req + pos, path, strlen(path)); pos += strlen(path);
    memcpy(req + pos, b, strlen(b)); pos += strlen(b);
    memcpy(req + pos, host, strlen(host)); pos += strlen(host);
    memcpy(req + pos, c, strlen(c)); pos += strlen(c);

    int sent_rc = tcp_send(req, (uint16_t)pos);
    if (sent_rc < 0) {
        tcp_close();
        return sent_rc;
    }

    char resp[512];
    int total = 0;
    uint32_t slices = timeout_ms / 100U;
    if (slices == 0) slices = 1;

    for (uint32_t i = 0; i < slices && total < (int)sizeof(resp) - 1; i++) {
        int r = tcp_recv(resp + total, (uint16_t)(sizeof(resp) - 1 - total), 100);
        if (r > 0) {
            total += r;
            break;
        }
        if (r < 0) {
            break;
        }
    }
    tcp_close();

    if (total <= 0) {
        return total;
    }
    resp[total] = '\0';

    int status_code = 0;
    const char *sp = resp;
    while (*sp && *sp != ' ' && *sp != '\r' && *sp != '\n') {
        sp++;
    }
    while (*sp == ' ') {
        sp++;
    }
    while (*sp >= '0' && *sp <= '9') {
        status_code = status_code * 10 + (*sp - '0');
        sp++;
    }

    if (status_code > 0) {
        sprintf("%d\n", status_code);
        return status_code;
    }
    return -1;
}

bool net_test_arp(uint8_t out_gw_mac[6]) {
    arp_pkt_t arp;
    memset(&arp, 0, sizeof(arp));
    memset(arp.dst, 0xFF, 6);
    memcpy(arp.src, net_mac, 6);
    arp.ethertype = bswap16(0x0806);
    arp.htype     = bswap16(1);
    arp.ptype     = bswap16(0x0800);
    arp.hlen      = 6;
    arp.plen      = 4;
    arp.oper      = bswap16(1);
    memcpy(arp.sha, net_mac, 6);
    arp.spa[0] = 10; arp.spa[1] = 0; arp.spa[2] = 2; arp.spa[3] = 15;
    arp.tpa[0] = 10; arp.tpa[1] = 0; arp.tpa[2] = 2; arp.tpa[3] = 2;

    int rc = net_send(&arp, sizeof(arp));
    printf("net_test_arp: sent rc=%d\n", rc);

    uint8_t rx_buf[2048];
    for (int i = 0; i < 500; i++) {
        int len = net_recv(rx_buf, sizeof(rx_buf));
        if (len >= (int)sizeof(arp_pkt_t)) {
            arp_pkt_t *rep = (arp_pkt_t *)rx_buf;
            if (bswap16(rep->ethertype) == 0x0806 && bswap16(rep->oper) == 2) {
                memcpy(out_gw_mac, rep->sha, 6);
                memcpy(g_test_gw_mac, rep->sha, 6);
                printf("net_test_arp: reply from %02x:%02x:%02x:%02x:%02x:%02x (len=%d)\n",
                       out_gw_mac[0], out_gw_mac[1], out_gw_mac[2],
                       out_gw_mac[3], out_gw_mac[4], out_gw_mac[5], len);
                return true;
            }
        }
        sleep_ms(1);
    }

    printf("net_test_arp: timed out\n");
    return false;
}

static int send_ping_request(const uint8_t gw_mac[6], const uint8_t dst_ip[4],
                             const char *msg, uint16_t sequence) {
    if (!gw_mac || !dst_ip || !msg) {
        return -1;
    }

    size_t payload_len = strlen(msg);
    if (payload_len > MAX_ICMP_PAYLOAD) {
        payload_len = MAX_ICMP_PAYLOAD;
    }

    uint8_t frame_buf[ETH_MAX_FRAME];
    memset(frame_buf, 0, sizeof(icmp_pkt_t) + payload_len);

    icmp_pkt_t *ping = (icmp_pkt_t *)frame_buf;
    memcpy(ping->dst, gw_mac, 6);
    memcpy(ping->src, net_mac, 6);
    ping->ethertype = bswap16(0x0800);

    ping->ver_ihl = 0x45;
    ping->tot_len = bswap16((uint16_t)(20 + 8 + payload_len));
    ping->ttl     = 64;
    ping->proto   = 1;
    ping->src_ip[0] = 10; ping->src_ip[1] = 0; ping->src_ip[2] = 2; ping->src_ip[3] = 15;
    memcpy(ping->dst_ip, dst_ip, 4);
    ping->ip_csum = net_checksum(&ping->ver_ihl, 20);

    ping->icmp_type = 8;
    ping->icmp_code = 0;
    ping->icmp_id   = bswap16(0x1337);
    ping->icmp_seq  = bswap16(sequence);
    memcpy(ping->payload, msg, payload_len);
    ping->icmp_csum = net_checksum(&ping->icmp_type, 8 + payload_len);

    size_t total_frame_len = sizeof(icmp_pkt_t) + payload_len;
    return net_send(frame_buf, (uint16_t)total_frame_len);
}

static int wait_for_ping_reply(const uint8_t dst_ip[4], uint16_t sequence,
                               uint32_t timeout_ms) {
    uint8_t rx_buf[2048];
    for (uint32_t elapsed = 0; elapsed < timeout_ms; elapsed++) {
        int len = net_recv(rx_buf, sizeof(rx_buf));
        if (len >= (int)sizeof(icmp_pkt_t)) {
            icmp_pkt_t *reply = (icmp_pkt_t *)rx_buf;
            uint16_t ip_length = bswap16(reply->tot_len);
            uint8_t ip_header_length = (uint8_t)((reply->ver_ihl & 0x0F) * 4);
            if (bswap16(reply->ethertype) == 0x0800 &&
                reply->ver_ihl == 0x45 &&
                reply->proto == 1 &&
                ip_header_length == 20 &&
                ip_length >= ip_header_length + 8 &&
                len >= 14 + ip_length &&
                memcmp(reply->src_ip, dst_ip, 4) == 0 &&
                reply->dst_ip[0] == 10 && reply->dst_ip[1] == 0 &&
                reply->dst_ip[2] == 2 && reply->dst_ip[3] == 15 &&
                reply->icmp_type == 0 && reply->icmp_code == 0 &&
                bswap16(reply->icmp_id) == 0x1337 &&
                bswap16(reply->icmp_seq) == sequence &&
                net_checksum(&reply->ver_ihl, ip_header_length) == 0 &&
                net_checksum(&reply->icmp_type, ip_length - ip_header_length) == 0) {
                return (int)elapsed;
            }
        }
        sleep_ms(1);
    }
    return -1;
}

int net_ping_ipv4(const uint8_t dst_ip[4], uint32_t timeout_ms) {
    static const uint8_t gateway_mac[6] = {
        0x52, 0x55, 0x0A, 0x00, 0x02, 0x02
    };
    static uint16_t sequence = 1;
    if (!dst_ip || timeout_ms == 0 || timeout_ms > 120000) {
        return -1;
    }

    uint16_t current_sequence = sequence++;
    if (send_ping_request(gateway_mac, dst_ip, "WindogeOS Ping!",
                          current_sequence) < 0) {
        return -1;
    }
    return wait_for_ping_reply(dst_ip, current_sequence, timeout_ms);
}

bool net_test_ping(const uint8_t gw_mac[6], const char *msg) {
    static const uint8_t gateway_ip[4] = { 10, 0, 2, 2 };
    const uint16_t sequence = 1;
    int rc = send_ping_request(gw_mac, gateway_ip, msg, sequence);
    printf("net_test_ping: sent rc=%d\n", rc);

    if (rc < 0) {
        return false;
    }

    int elapsed = wait_for_ping_reply(gateway_ip, sequence, 500);
    if (elapsed < 0) {
        printf("net_test_ping: timed out\n");
        return false;
    }

    printf("net_test_ping: pong from %u.%u.%u.%u seq=%u (time=%dms)\n",
           gateway_ip[0], gateway_ip[1], gateway_ip[2], gateway_ip[3],
           sequence, elapsed);
    return true;
}

int net_send_udp_str(const uint8_t gw_mac[6], uint16_t src_port, uint16_t dst_port, const char *msg) {
    size_t payload_len = strlen(msg);
    if (payload_len > MAX_UDP_PAYLOAD) {
        payload_len = MAX_UDP_PAYLOAD;
    }

    uint8_t frame_buf[ETH_MAX_FRAME];
    memset(frame_buf, 0, sizeof(udp_pkt_t) + payload_len);

    udp_pkt_t *pkt = (udp_pkt_t *)frame_buf;
    memcpy(pkt->dst, gw_mac, 6);
    memcpy(pkt->src, net_mac, 6);
    pkt->ethertype = bswap16(0x0800);

    pkt->ver_ihl = 0x45;
    pkt->tot_len = bswap16((uint16_t)(20 + 8 + payload_len));
    pkt->ttl     = 64;
    pkt->proto   = 17;
    pkt->src_ip[0] = 10; pkt->src_ip[1] = 0; pkt->src_ip[2] = 2; pkt->src_ip[3] = 15;
    pkt->dst_ip[0] = 10; pkt->dst_ip[1] = 0; pkt->dst_ip[2] = 2; pkt->dst_ip[3] = 2;
    pkt->ip_csum = net_checksum(&pkt->ver_ihl, 20);

    pkt->src_port = bswap16(src_port);
    pkt->dst_port = bswap16(dst_port);
    pkt->udp_len  = bswap16((uint16_t)(8 + payload_len));
    memcpy(pkt->payload, msg, payload_len);

    size_t total_frame_len = sizeof(udp_pkt_t) + payload_len;
    int rc = net_send(frame_buf, (uint16_t)total_frame_len);
    printf("net_send_udp_str: sent %zu bytes, rc=%d\n", payload_len, rc);
    return rc;
}

bool net_test_dns(void) {
    uint8_t ip[4] = {0};
    int rc = net_resolve_ipv4("example.com", ip, 2000);
    printf("net_test_dns: rc=%d ip=%u.%u.%u.%u\n", rc, ip[0], ip[1], ip[2], ip[3]);
    return rc == 0;
}

bool net_test_http(void) {
    const char *url = "http://10.0.2.2:8000/";
    int status = net_ping_http_url(url, 3000);
    if (status < 200 || status >= 400) {
        return false;
    }

    char body[2048];
    int n = http_fetch("10.0.2.2", 8000, "/", body, sizeof(body), 3000);
    if (n <= 0) {
        return false;
    }
    return true;
}

void test_networking(void) {
    sleep_ms(500);
    uint8_t gw_mac[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};
    net_test_arp(gw_mac);
    bool ping_ok = net_test_ping(gw_mac, "WindogeOS Ping!");
    net_send_udp_str(gw_mac, 12345, 9999, "I'm going to touch you");
    bool dns_ok = net_test_dns();
    bool tcp_ok = net_test_tcp_https(gw_mac);
    bool http_ok = net_test_http();
    (void)ping_ok;
    (void)dns_ok;
    (void)tcp_ok;
    (void)http_ok;
}