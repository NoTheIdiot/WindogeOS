#include <dogeio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#define HTTP_TIMEOUT_MS 5000
#define HTTP_MAX_RESPONSE 4096

typedef struct __attribute__((packed)) {
    uint8_t dst[6];
    uint8_t src[6];
    uint16_t ether_type;
} eth_header_t;

typedef struct __attribute__((packed)) {
    uint16_t htype;
    uint16_t ptype;
    uint8_t hlen;
    uint8_t plen;
    uint16_t oper;
    uint8_t sha[6];
    uint8_t spa[4];
    uint8_t tha[6];
    uint8_t tpa[4];
} arp_header_t;

typedef struct __attribute__((packed)) {
    uint8_t version_ihl;
    uint8_t tos;
    uint16_t total_length;
    uint16_t identification;
    uint16_t flags_fragment;
    uint8_t ttl;
    uint8_t protocol;
    uint16_t checksum;
    uint8_t src[4];
    uint8_t dst[4];
} ipv4_header_t;

typedef struct __attribute__((packed)) {
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t data_offset;
    uint8_t flags;
    uint16_t window;
    uint16_t checksum;
    uint16_t urgent;
} tcp_header_t;

typedef struct __attribute__((packed)) {
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t length;
    uint16_t checksum;
} udp_header_t;

static const uint8_t local_ip[4] = {10, 0, 2, 15};
static const uint8_t gateway_ip[4] = {10, 0, 2, 2};
static const uint8_t dns_ip[4] = {10, 0, 2, 3};
static uint8_t gateway_mac[6];
extern uint8_t e1000e_mac[6];
static bool http_card_initialized;

static uint16_t htons(uint16_t value) {
    return (uint16_t)((value << 8) | (value >> 8));
}

static uint32_t htonl(uint32_t value) {
    return (uint32_t)(((value & 0xffu) << 24) |
                      ((value & 0xff00u) << 8) |
                      ((value & 0xff0000u) >> 8) |
                      ((value & 0xff000000u) >> 24));
}

static uint16_t ntohs(uint16_t value) {
    return htons(value);
}

static uint16_t ipv4_checksum(const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint32_t sum = 0;
    while (len >= 2) {
        sum += ((uint32_t)bytes[0] << 8) | bytes[1];
        bytes += 2;
        len -= 2;
    }
    if (len) {
        sum += (uint32_t)bytes[0] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static uint16_t tcp_udp_checksum(const uint8_t src[4], const uint8_t dst[4],
                                 uint8_t protocol, const void *segment, uint16_t segment_len) {
    uint32_t sum = 0;
    sum += ((uint32_t)src[0] << 8) | src[1];
    sum += ((uint32_t)src[2] << 8) | src[3];
    sum += ((uint32_t)dst[0] << 8) | dst[1];
    sum += ((uint32_t)dst[2] << 8) | dst[3];
    sum += protocol;
    sum += segment_len;

    const uint8_t *bytes = (const uint8_t *)segment;
    size_t len = segment_len;
    while (len >= 2) {
        sum += ((uint32_t)bytes[0] << 8) | bytes[1];
        bytes += 2;
        len -= 2;
    }
    if (len) {
        sum += (uint32_t)bytes[0] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffffu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static bool ip_equal(const uint8_t a[4], const uint8_t b[4]) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static bool parse_ipv4(const char *text, uint8_t out[4]) {
    uint32_t value = 0;
    for (int i = 0; i < 4; i++) {
        value = 0;
        if (*text < '0' || *text > '9') return false;
        while (*text >= '0' && *text <= '9') {
            value = value * 10 + (uint32_t)(*text++ - '0');
            if (value > 255) return false;
        }
        out[i] = (uint8_t)value;
        if (i < 3) {
            if (*text++ != '.') return false;
        }
    }
    return *text == '\0';
}

extern uint64_t apic_ticks(void);

static int arp_resolve(const uint8_t ip[4], uint8_t mac[6]) {
    uint8_t packet[42];
    eth_header_t *eth = (eth_header_t *)packet;
    arp_header_t *arp = (arp_header_t *)(packet + sizeof(*eth));

    for (int i = 0; i < 6; i++) {
        eth->dst[i] = 0xff;
        eth->src[i] = e1000e_mac[i];
    }
    eth->ether_type = htons(0x0806);
    arp->htype = htons(1);
    arp->ptype = htons(0x0800);
    arp->hlen = 6;
    arp->plen = 4;
    arp->oper = htons(1);
    for (int i = 0; i < 6; i++) {
        arp->sha[i] = e1000e_mac[i];
        arp->tha[i] = 0;
    }
    for (int i = 0; i < 4; i++) {
        arp->spa[i] = local_ip[i];
        arp->tpa[i] = ip[i];
    }

    uint64_t deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    for (int attempt = 0; attempt < 10; attempt++) {
        if (e1000e.send(packet, sizeof(packet)) < 0) return -1;

        while (apic_ticks() < deadline) {
            uint8_t rx[1518];
            int len = e1000e.get(rx, sizeof(rx));
            if (len < (int)(sizeof(*eth) + sizeof(*arp))) continue;
            eth_header_t *rx_eth = (eth_header_t *)rx;
            arp_header_t *rx_arp = (arp_header_t *)(rx + sizeof(*rx_eth));
            if (ntohs(rx_eth->ether_type) != 0x0806 ||
                ntohs(rx_arp->oper) != 2 ||
                !ip_equal(rx_arp->spa, ip)) continue;
            for (int i = 0; i < 6; i++) mac[i] = rx_arp->sha[i];
            return 0;
        }
        deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    }
    return -1;
}

static int resolve_host(const char *host, uint8_t ip[4]) {
    if (!http_card_initialized) {
        if (e1000e.init() < 0) return -1;
        http_card_initialized = true;
    }
    if (parse_ipv4(host, ip)) return 0;

    uint8_t packet[14 + 20 + 8 + 128];
    eth_header_t *eth = (eth_header_t *)packet;
    ipv4_header_t *ipv4 = (ipv4_header_t *)(packet + 14);
    udp_header_t *udp = (udp_header_t *)(packet + 14 + 20);
    uint8_t *dns = packet + 14 + 20 + 8;

    if (arp_resolve(gateway_ip, gateway_mac) < 0) return -1;
    for (int i = 0; i < 6; i++) {
        eth->dst[i] = gateway_mac[i];
        eth->src[i] = e1000e_mac[i];
    }
    eth->ether_type = htons(0x0800);

    ipv4->version_ihl = 0x45;
    ipv4->tos = 0;
    ipv4->identification = htons(1);
    ipv4->flags_fragment = 0;
    ipv4->ttl = 64;
    ipv4->protocol = 17;
    ipv4->checksum = 0;
    for (int i = 0; i < 4; i++) {
        ipv4->src[i] = local_ip[i];
        ipv4->dst[i] = dns_ip[i];
    }

    uint16_t dns_id = 0x5744;
    dns[0] = dns_id >> 8;
    dns[1] = dns_id & 0xff;
    dns[2] = 0x01; dns[3] = 0x00;
    dns[4] = 0; dns[5] = 1;
    dns[6] = dns[7] = dns[8] = dns[9] = dns[10] = dns[11] = 0;

    size_t pos = 12;
    const char *p = host;
    while (*p) {
        const char *dot = p;
        while (*dot && *dot != '.') dot++;
        size_t label_len = (size_t)(dot - p);
        if (label_len == 0 || label_len > 63 || pos + label_len + 1 > sizeof(packet) - 14 - 20 - 8) return -1;
        dns[pos++] = (uint8_t)label_len;
        for (size_t i = 0; i < label_len; i++) dns[pos++] = (uint8_t)p[i];
        p = dot;
        if (*p == '.') p++;
    }
    dns[pos++] = 0;
    dns[pos++] = 0; dns[pos++] = 1;
    dns[pos++] = 0; dns[pos++] = 1;

    udp->src_port = htons(53000);
    udp->dst_port = htons(53);
    udp->length = htons((uint16_t)(8 + pos));
    udp->checksum = 0;

    ipv4->total_length = htons((uint16_t)(20 + 8 + pos));
    ipv4->checksum = ipv4_checksum(ipv4, 20);
    udp->checksum = tcp_udp_checksum(local_ip, dns_ip, 17, udp, (uint16_t)(8 + pos));
    int packet_len = 14 + 20 + 8 + (int)pos;
    if (e1000e.send(packet, (uint16_t)packet_len) < 0) return -1;

    uint64_t deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    while (apic_ticks() < deadline) {
        uint8_t rx[1518];
        int len = e1000e.get(rx, sizeof(rx));
        if (len < 14 + 20 + 8 + 12) continue;
        eth_header_t *rx_eth = (eth_header_t *)rx;
        ipv4_header_t *rx_ip = (ipv4_header_t *)(rx + 14);
        udp_header_t *rx_udp = (udp_header_t *)(rx + 14 + 20);
        uint8_t *rx_dns = rx + 14 + 20 + 8;
        if (ntohs(rx_eth->ether_type) != 0x0800 ||
            rx_ip->protocol != 17 ||
            !ip_equal(rx_ip->dst, local_ip) ||
            ntohs(rx_udp->dst_port) != 53000) continue;
        if (rx_dns[0] != dns_id >> 8 || rx_dns[1] != (dns_id & 0xff)) continue;

        uint16_t answer_count = (uint16_t)((rx_dns[6] << 8) | rx_dns[7]);
        uint16_t qd_count = (uint16_t)((rx_dns[4] << 8) | rx_dns[5]);
        size_t offset = 12;
        for (uint16_t i = 0; i < qd_count; i++) {
            while (offset < (size_t)len && rx_dns[offset] != 0) {
                size_t label = rx_dns[offset++];
                offset += label;
            }
            offset++;
            offset += 4;
        }
        for (uint16_t i = 0; i < answer_count; i++) {
            if (offset >= (size_t)len) break;
            if ((rx_dns[offset] & 0xc0) == 0xc0) {
                offset += 2;
            } else {
                while (offset < (size_t)len && rx_dns[offset] != 0) {
                    size_t label = rx_dns[offset++];
                    offset += label;
                }
                offset++;
            }
            if (offset + 10 > (size_t)len) break;
            uint16_t type = (uint16_t)((rx_dns[offset] << 8) | rx_dns[offset + 1]);
            uint16_t rdata_len = (uint16_t)((rx_dns[offset + 8] << 8) | rx_dns[offset + 9]);
            offset += 10;
            if (type == 1 && rdata_len == 4 && offset + 4 <= (size_t)len) {
                ip[0] = rx_dns[offset];
                ip[1] = rx_dns[offset + 1];
                ip[2] = rx_dns[offset + 2];
                ip[3] = rx_dns[offset + 3];
                return 0;
            }
            offset += rdata_len;
        }
    }
    return -1;
}

static uint16_t tcp_checksum(const uint8_t src[4], const uint8_t dst[4],
                             const void *tcp_segment, uint16_t tcp_len) {
    return tcp_udp_checksum(src, dst, 6, tcp_segment, tcp_len);
}

static int send_tcp_packet(const uint8_t dst_ip[4], uint16_t dst_port,
                           uint32_t seq, uint32_t ack, uint8_t flags,
                           const void *payload, uint16_t payload_len) {
    bool mac_is_set = gateway_mac[0] | gateway_mac[1] | gateway_mac[2] |
                      gateway_mac[3] | gateway_mac[4] | gateway_mac[5];
    if (!mac_is_set && arp_resolve(gateway_ip, gateway_mac) < 0) return -1;

    uint8_t packet[1514];
    uint16_t tcp_len = (uint16_t)(20 + payload_len);
    eth_header_t *eth = (eth_header_t *)packet;
    ipv4_header_t *ipv4 = (ipv4_header_t *)(packet + 14);
    tcp_header_t *tcp = (tcp_header_t *)(packet + 14 + 20);
    uint8_t *data = packet + 14 + 20 + 20;

    for (int i = 0; i < 6; i++) {
        eth->dst[i] = gateway_mac[i];
        eth->src[i] = e1000e_mac[i];
    }
    eth->ether_type = htons(0x0800);
    ipv4->version_ihl = 0x45;
    ipv4->tos = 0;
    ipv4->identification = htons(2);
    ipv4->flags_fragment = 0;
    ipv4->ttl = 64;
    ipv4->protocol = 6;
    ipv4->checksum = 0;
    ipv4->total_length = htons((uint16_t)(20 + tcp_len));
    for (int i = 0; i < 4; i++) {
        ipv4->src[i] = local_ip[i];
        ipv4->dst[i] = dst_ip[i];
    }

    tcp->src_port = htons(49152);
    tcp->dst_port = htons(dst_port);
    tcp->seq = htonl(seq);
    tcp->ack = htonl(ack);
    tcp->data_offset = 0x50;
    tcp->flags = flags;
    tcp->window = htons(8192);
    tcp->checksum = 0;
    tcp->urgent = 0;
    for (uint16_t i = 0; i < payload_len; i++) data[i] = ((const uint8_t *)payload)[i];

    ipv4->checksum = ipv4_checksum(ipv4, 20);
    tcp->checksum = tcp_checksum(local_ip, dst_ip, tcp, tcp_len);
    return e1000e.send(packet, (uint16_t)(14 + 20 + tcp_len));
}

static int http_get(const char *host, const char *path,
                    char *out, size_t out_size) {
    if (!host || !host[0] || !path || !out || out_size == 0) return -1;
    if (!http_card_initialized) {
        if (e1000e.init() < 0) return -1;
        http_card_initialized = true;
    }
    uint8_t server_ip[4];
    if (resolve_host(host, server_ip) < 0) return -1;

    uint32_t client_seq = 0x10203040u;
    uint32_t server_seq = 0;
    if (send_tcp_packet(server_ip, 80, client_seq, 0, 0x02, NULL, 0) < 0) return -1;

    uint64_t deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    bool connected = false;
    while (apic_ticks() < deadline && !connected) {
        uint8_t rx[1518];
        int len = e1000e.get(rx, sizeof(rx));
        if (len < (int)(14 + 20 + 20)) continue;
        eth_header_t *eth = (eth_header_t *)rx;
        ipv4_header_t *ipv4 = (ipv4_header_t *)(rx + 14);
        tcp_header_t *tcp = (tcp_header_t *)(rx + 14 + 20);
        if (ntohs(eth->ether_type) != 0x0800 ||
            ipv4->protocol != 6 ||
            !ip_equal(ipv4->src, server_ip) ||
            ntohs(tcp->dst_port) != 49152 ||
            ntohs(tcp->src_port) != 80) continue;
        uint8_t flags = tcp->flags;
        if ((flags & 0x12) == 0x12) {
            server_seq = htonl(tcp->seq);
            send_tcp_packet(server_ip, 80, client_seq + 1,
                            server_seq + 1, 0x10, NULL, 0);
            connected = true;
        }
    }
    if (!connected) return -1;

    char request[512];
    size_t request_len = 0;
    static const char method[] = "GET ";
    static const char host_prefix[] = " HTTP/1.0\r\nHost: ";
    static const char connection[] = "\r\nConnection: close\r\n\r\n";
    const char *request_path = path[0] ? path : "/";
    #define HTTP_APPEND_LITERAL(text) do { \
        for (size_t i = 0; (text)[i] != '\0'; i++) { \
            if (request_len >= sizeof(request) - 1) return -1; \
            request[request_len++] = (text)[i]; \
        } \
    } while (0)
    HTTP_APPEND_LITERAL(method);
    for (const char *p = request_path; *p; p++) {
        if (request_len >= sizeof(request) - 1) return -1;
        request[request_len++] = *p;
    }
    HTTP_APPEND_LITERAL(host_prefix);
    for (const char *p = host; *p; p++) {
        if (request_len >= sizeof(request) - 1) return -1;
        request[request_len++] = *p;
    }
    HTTP_APPEND_LITERAL(connection);
    #undef HTTP_APPEND_LITERAL
    request[request_len] = '\0';

    uint32_t next_client_seq = client_seq + 1 + (uint32_t)request_len;
    if (send_tcp_packet(server_ip, 80, client_seq + 1,
                        server_seq + 1, 0x18,
                        request, (uint16_t)request_len) < 0) return -1;

    size_t received = 0;
    deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    while (apic_ticks() < deadline) {
        uint8_t rx[1518];
        int len = e1000e.get(rx, sizeof(rx));
        if (len < (int)(14 + 20 + 20)) continue;
        eth_header_t *eth = (eth_header_t *)rx;
        ipv4_header_t *ipv4 = (ipv4_header_t *)(rx + 14);
        tcp_header_t *tcp = (tcp_header_t *)(rx + 14 + 20);
        if (ntohs(eth->ether_type) != 0x0800 ||
            ipv4->protocol != 6 ||
            !ip_equal(ipv4->src, server_ip) ||
            ntohs(tcp->dst_port) != 49152 ||
            ntohs(tcp->src_port) != 80) continue;

        uint8_t ihl = (uint8_t)((ipv4->version_ihl & 0x0f) * 4);
        uint8_t tcp_len_bytes = (uint8_t)((tcp->data_offset >> 4) * 4);
        int payload_len = (int)len - 14 - (int)ihl - (int)tcp_len_bytes;
        if (payload_len > 0) {
            uint8_t *payload = rx + 14 + ihl + tcp_len_bytes;
            if (received < out_size) {
                size_t copy = (size_t)payload_len;
                if (copy > out_size - received) copy = out_size - received;
                memcpy(out + received, payload, copy);
                received += copy;
            }
            uint32_t segment_seq = htonl(tcp->seq);
            send_tcp_packet(server_ip, 80, next_client_seq,
                            segment_seq + (uint32_t)payload_len,
                            0x10, NULL, 0);
        }
        if (tcp->flags & 0x01) {
            uint32_t fin_seq = htonl(tcp->seq);
            send_tcp_packet(server_ip, 80, next_client_seq,
                            fin_seq + 1, 0x11, NULL, 0);
            break;
        }
    }
    out[received < out_size ? received : out_size - 1] = '\0';
    return (int)received;
}

static int http_init(void) {
    http_card_initialized = false;
    return 0;
}

static int https_get(const char *host, const char *path,
                     char *out, size_t out_size) {
    (void)host;
    (void)path;
    (void)out;
    (void)out_size;
    return -2;
}

const http_vtable http = {
    .init = http_init,
    .resolve = resolve_host,
    .get = http_get,
    .https_get = https_get,
};
