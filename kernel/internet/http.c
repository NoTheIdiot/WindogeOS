#include <dogeio.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "tls13_crypto.h"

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
    for (int attempt = 0; attempt < 10 && apic_ticks() < deadline; attempt++) {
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
        __asm__ volatile("pause");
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
    if (!host || !host[0] || !path || !out || out_size == 0) return -1;
    uint8_t server_ip[4];
    if (resolve_host(host, server_ip) < 0) return -1;

    uint32_t client_seq = 0x20406080u;
    uint32_t server_seq = 0;
    if (send_tcp_packet(server_ip, 443, client_seq, 0, 0x02, NULL, 0) < 0) return -1;

    uint64_t deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    bool connected = false;
    while (apic_ticks() < deadline && !connected) {
        uint8_t rx[1518];
        int len = e1000e.get(rx, sizeof(rx));
        if (len < (int)(14 + 20 + 20)) continue;
        eth_header_t *eth = (eth_header_t *)rx;
        ipv4_header_t *ipv4 = (ipv4_header_t *)(rx + 14);
        tcp_header_t *tcp = (tcp_header_t *)(rx + 14 + 20);
        if (ntohs(eth->ether_type) != 0x0800 || ipv4->protocol != 6 ||
            !ip_equal(ipv4->src, server_ip) ||
            ntohs(tcp->dst_port) != 49152 || ntohs(tcp->src_port) != 443) continue;
        if ((tcp->flags & 0x12) == 0x12) {
            server_seq = htonl(tcp->seq);
            send_tcp_packet(server_ip, 443, client_seq + 1,
                            server_seq + 1, 0x10, NULL, 0);
            connected = true;
        }
    }
    if (!connected) return -1;

    uint8_t private_key[32], public_key[32];
    uint64_t ticks = apic_ticks();
    for (int i = 0; i < 32; i++) {
        private_key[i] = (uint8_t)((ticks >> ((i & 7) * 8)) ^ (0x5a + i));
    }
    uint8_t basepoint[32] = {9};
    x25519(public_key, private_key, basepoint);

    uint8_t client_random[32];
    for (int i = 0; i < 32; i++) {
        client_random[i] = (uint8_t)(ticks >> ((i & 7) * 8)) ^ (uint8_t)(0x41+i);
    }

    uint8_t client_hello[1024];
    size_t ch = 0;
    client_hello[ch++] = 1;
    size_t ch_len_pos = ch;
    ch += 3;
    client_hello[ch++] = 0x03; client_hello[ch++] = 0x03;
    memcpy(client_hello + ch, client_random, 32); ch += 32;
    client_hello[ch++] = 0;
    client_hello[ch++] = 0; client_hello[ch++] = 2;
    client_hello[ch++] = 0x13; client_hello[ch++] = 0x03;
    client_hello[ch++] = 1; client_hello[ch++] = 0;

    size_t ext_len_pos = ch;
    ch += 2;
    client_hello[ch++] = 0; client_hello[ch++] = 0x10;
    size_t sni_len = 4 + strlen(host);
    client_hello[ch++] = (uint8_t)(sni_len >> 8); client_hello[ch++] = (uint8_t)sni_len;
    client_hello[ch++] = (uint8_t)(strlen(host) >> 8); client_hello[ch++] = (uint8_t)strlen(host);
    client_hello[ch++] = 0;
    client_hello[ch++] = (uint8_t)strlen(host);
    memcpy(client_hello + ch, host, strlen(host)); ch += strlen(host);

    client_hello[ch++] = 0; client_hello[ch++] = 43;
    client_hello[ch++] = 0; client_hello[ch++] = 5;
    client_hello[ch++] = 2; client_hello[ch++] = 0x03; client_hello[ch++] = 0x04;

    client_hello[ch++] = 0; client_hello[ch++] = 51;
    client_hello[ch++] = 0; client_hello[ch++] = 36;
    client_hello[ch++] = 0; client_hello[ch++] = 36;
    client_hello[ch++] = 0; client_hello[ch++] = 29;
    client_hello[ch++] = 0; client_hello[ch++] = 32;
    memcpy(client_hello + ch, public_key, 32); ch += 32;

    client_hello[ch++] = 0; client_hello[ch++] = 13;
    client_hello[ch++] = 0; client_hello[ch++] = 18;
    client_hello[ch++] = 0; client_hello[ch++] = 16;
    client_hello[ch++] = 0x04; client_hello[ch++] = 0x03;
    client_hello[ch++] = 0x08; client_hello[ch++] = 0x04;
    client_hello[ch++] = 0x04; client_hello[ch++] = 0x01;
    client_hello[ch++] = 0x05; client_hello[ch++] = 0x03;
    client_hello[ch++] = 0x02; client_hello[ch++] = 0x03;
    client_hello[ch++] = 0x08; client_hello[ch++] = 0x07;
    client_hello[ch++] = 0x08; client_hello[ch++] = 0x05;
    client_hello[ch++] = 0x08; client_hello[ch++] = 0x06;

    size_t ext_len = ch - (ext_len_pos + 2);
    client_hello[ext_len_pos] = (uint8_t)(ext_len >> 8);
    client_hello[ext_len_pos + 1] = (uint8_t)ext_len;
    size_t handshake_len = ch - 4;
    client_hello[ch_len_pos] = (uint8_t)(handshake_len >> 16);
    client_hello[ch_len_pos + 1] = (uint8_t)(handshake_len >> 8);
    client_hello[ch_len_pos + 2] = (uint8_t)handshake_len;

    uint8_t tls_record[2048];
    tls_record[0] = 22; tls_record[1] = 0x03; tls_record[2] = 0x01;
    tls_record[3] = (uint8_t)(ch >> 8); tls_record[4] = (uint8_t)ch;
    memcpy(tls_record + 5, client_hello, ch);
    if (send_tcp_packet(server_ip, 443, client_seq + 1,
                        server_seq + 1, 0x18,
                        tls_record, (uint16_t)(ch + 5)) < 0) return -1;

    uint8_t server_share[32], server_random[32];
    bool got_server_hello = false;
    uint8_t rx_tls[4096];
    size_t rx_tls_len = 0;
    deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    while (apic_ticks() < deadline && !got_server_hello) {
        uint8_t rx[1518];
        int len = e1000e.get(rx, sizeof(rx));
        if (len < (int)(14 + 20 + 20)) continue;
        eth_header_t *eth = (eth_header_t *)rx;
        ipv4_header_t *ipv4 = (ipv4_header_t *)(rx + 14);
        tcp_header_t *tcp = (tcp_header_t *)(rx + 14 + 20);
        if (ntohs(eth->ether_type) != 0x0800 || ipv4->protocol != 6 ||
            !ip_equal(ipv4->src, server_ip) ||
            ntohs(tcp->dst_port) != 49152 || ntohs(tcp->src_port) != 443) continue;
        uint8_t ihl = (uint8_t)((ipv4->version_ihl & 0x0f) * 4);
        uint8_t tcp_len_bytes = (uint8_t)((tcp->data_offset >> 4) * 4);
        int payload_len = len - 14 - ihl - tcp_len_bytes;
        if (payload_len > 0) {
            uint8_t *payload = rx + 14 + ihl + tcp_len_bytes;
            if (rx_tls_len + (size_t)payload_len <= sizeof(rx_tls)) {
                memcpy(rx_tls + rx_tls_len, payload, (size_t)payload_len);
                rx_tls_len += (size_t)payload_len;
            }
            uint32_t segment_seq = htonl(tcp->seq);
            send_tcp_packet(server_ip, 443, client_seq + 1,
                            segment_seq + (uint32_t)payload_len, 0x10, NULL, 0);
        }
        if (rx_tls_len < 5) continue;
        uint16_t record_len = (uint16_t)((rx_tls[3] << 8) | rx_tls[4]);
        if (rx_tls_len < 5 + (size_t)record_len) continue;
        uint8_t *handshake = rx_tls + 5;
        if (rx_tls[0] == 22 && handshake[0] == 2) {
            size_t hs_len = ((size_t)handshake[1] << 16) |
                            ((size_t)handshake[2] << 8) | handshake[3];
            size_t p = 4;
            p += 2 + 32;
            if (p >= rx_tls_len) continue;
            memcpy(server_random, handshake + p - 32, 32);
            p += handshake[p] + 1;
            p += 2 + 1;
            while (p + 4 <= 5 + hs_len) {
                uint16_t ext_type = (uint16_t)((handshake[p] << 8) | handshake[p + 1]);
                uint16_t ext_len = (uint16_t)((handshake[p + 2] << 8) | handshake[p + 3]);
                p += 4;
                if (ext_type == 51 && ext_len >= 36) {
                    p += 2;
                    uint16_t group = (uint16_t)((handshake[p] << 8) | handshake[p + 1]);
                    p += 2;
                    uint16_t share_len = (uint16_t)((handshake[p] << 8) | handshake[p + 1]);
                    p += 2;
                    if (group == 29 && share_len == 32) {
                        memcpy(server_share, handshake + p, 32);
                        got_server_hello = true;
                    }
                }
                p += ext_len;
            }
        }
    }
    if (!got_server_hello) return -1;

    uint8_t shared[32];
    x25519(shared, private_key, server_share);

    uint8_t zero32[32]={0}, early[32], derived[32], handshake_secret[32];
    hkdf_extract_sha256(zero32, zero32, early);
    hkdf_expand_label_sha256(early, "derived", zero32, 32, derived, 32);
    hkdf_extract_sha256(derived, shared, handshake_secret);

    uint8_t empty_hash[32]={0};
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, client_hello, ch);
    sha256_update(&ctx, rx_tls + 5, 5 + ((size_t)rx_tls[3] << 8) + rx_tls[4] - 5);
    sha256_final(&ctx, empty_hash);

    uint8_t server_hs_secret[32], client_hs_secret[32];
    hkdf_expand_label_sha256(handshake_secret, "s hs traffic",
                             empty_hash, 32, server_hs_secret, 32);
    hkdf_expand_label_sha256(handshake_secret, "c hs traffic",
                             empty_hash, 32, client_hs_secret, 32);
    uint8_t server_key[32], server_iv[12];
    hkdf_expand_label_sha256(server_hs_secret, "key", zero32, 0, server_key, 32);
    hkdf_expand_label_sha256(server_hs_secret, "iv", zero32, 0, server_iv, 12);
    (void)server_random;

    sha256_ctx_t transcript;
    sha256_init(&transcript);
    sha256_update(&transcript, client_hello, ch);
    size_t server_hello_record_len = 5 + (size_t)((rx_tls[3] << 8) | rx_tls[4]);
    sha256_update(&transcript, rx_tls + 5,
                  server_hello_record_len > 5 ? server_hello_record_len - 5 : 0);

    uint8_t server_finished_key[32];
    hkdf_expand_label_sha256(server_hs_secret, "finished", zero32, 0,
                             server_finished_key, 32);

    bool got_finished = false;
    uint8_t server_transcript_hash[32];
    size_t record_pos = server_hello_record_len;
    uint64_t server_record_seq = 0;
    deadline = apic_ticks() + HTTP_TIMEOUT_MS;
    while (apic_ticks() < deadline && !got_finished) {
        while (record_pos + 5 <= rx_tls_len) {
            uint16_t record_len = (uint16_t)((rx_tls[record_pos + 3] << 8) |
                                              rx_tls[record_pos + 4]);
            if (record_pos + 5 + record_len > rx_tls_len) break;
            if (rx_tls[record_pos] == 23 && record_len >= 16) {
                uint8_t nonce[12];
                memcpy(nonce, server_iv, 12);
                for (int i = 0; i < 8; i++) {
                    nonce[11-i] ^= (uint8_t)(server_record_seq >> (i*8));
                }
                uint8_t aad[5];
                memcpy(aad, rx_tls + record_pos, 5);
                uint8_t cipher[4096], plain[4096];
                size_t cipher_len = record_len - 16;
                memcpy(cipher, rx_tls + record_pos + 5, cipher_len);
                if (chacha20_poly1305_decrypt(server_key, nonce, aad, 5,
                                              cipher, cipher_len,
                                              cipher + cipher_len, plain) == 0) {
                    size_t plain_len = cipher_len;
                    size_t p = 0;
                    while (p + 4 <= plain_len) {
                        uint8_t type = plain[p];
                        size_t len = ((size_t)plain[p + 1] << 16) |
                                     ((size_t)plain[p + 2] << 8) | plain[p + 3];
                        if (p + 4 + len > plain_len) break;
                        if (type == 20 && len == 32) {
                            sha256_final(&transcript, server_transcript_hash);
                            uint8_t verify[32];
                            hmac_sha256(server_finished_key, 32,
                                        server_transcript_hash, 32, verify);
                            if (memcmp(plain + p + 4, verify, 32) != 0) {
                                return -1;
                            }
                            sha256_init(&transcript);
                            sha256_update(&transcript, client_hello, ch);
                            sha256_update(&transcript, rx_tls + 5,
                                          server_hello_record_len > 5 ? server_hello_record_len - 5 : 0);
                            sha256_update(&transcript, plain, p);
                            sha256_update(&transcript, plain + p, len + 4);
                            got_finished = true;
                        } else if (type == 20) {
                            return -1;
                        } else if (type != 23) {
                            sha256_update(&transcript, plain + p, len + 4);
                        }
                        p += 4 + len;
                    }
                }
                server_record_seq++;
            }
            record_pos += 5 + record_len;
        }
        if (got_finished) break;

        uint8_t rx[1518];
        int len = e1000e.get(rx, sizeof(rx));
        if (len < (int)(14 + 20 + 20)) continue;
        eth_header_t *eth = (eth_header_t *)rx;
        ipv4_header_t *ipv4 = (ipv4_header_t *)(rx + 14);
        tcp_header_t *tcp = (tcp_header_t *)(rx + 14 + 20);
        if (ntohs(eth->ether_type) != 0x0800 || ipv4->protocol != 6 ||
            !ip_equal(ipv4->src, server_ip) ||
            ntohs(tcp->dst_port) != 49152 || ntohs(tcp->src_port) != 443) continue;
        uint8_t ihl = (uint8_t)((ipv4->version_ihl & 0x0f) * 4);
        uint8_t tcp_len_bytes = (uint8_t)((tcp->data_offset >> 4) * 4);
        int payload_len = len - 14 - ihl - tcp_len_bytes;
        if (payload_len > 0) {
            uint8_t *payload = rx + 14 + ihl + tcp_len_bytes;
            if (rx_tls_len + (size_t)payload_len <= sizeof(rx_tls)) {
                memcpy(rx_tls + rx_tls_len, payload, (size_t)payload_len);
                rx_tls_len += (size_t)payload_len;
            }
            uint32_t segment_seq = htonl(tcp->seq);
            send_tcp_packet(server_ip, 443, client_seq + 1,
                            segment_seq + (uint32_t)payload_len, 0x10, NULL, 0);
        }
    }
    if (!got_finished) return -1;

    uint8_t client_finished_key[32];
    hkdf_expand_label_sha256(client_hs_secret, "finished", zero32, 0,
                             client_finished_key, 32);

    sha256_final(&transcript, server_transcript_hash);
    uint8_t client_verify[32];
    hmac_sha256(client_finished_key, 32, server_transcript_hash, 32, client_verify);

    uint8_t finished[37];
    finished[0]=20; finished[1]=0; finished[2]=0; finished[3]=32;
    memcpy(finished+4,client_verify,32);
    uint8_t client_key[32], client_iv[12];
    hkdf_expand_label_sha256(client_hs_secret, "key", zero32, 0, client_key, 32);
    hkdf_expand_label_sha256(client_hs_secret, "iv", zero32, 0, client_iv, 12);
    uint8_t finished_cipher[64], finished_tag[16], finished_nonce[12];
    memcpy(finished_nonce,client_iv,12);
    uint8_t finished_aad[5]={23,0x03,0x03,0,0};
    size_t finished_plain_len=37;
    finished[36]=22;
    chacha20_poly1305_encrypt(client_key,finished_nonce,finished_aad,5,
                              finished,finished_plain_len,
                              finished_cipher,finished_tag);
    uint16_t finished_record_len=(uint16_t)(finished_plain_len+16);
    finished_aad[3]=(uint8_t)(finished_record_len>>8);
    finished_aad[4]=(uint8_t)finished_record_len;
    uint8_t finished_record[128];
    finished_record[0]=23; finished_record[1]=0x03; finished_record[2]=0x03;
    finished_record[3]=finished_aad[3]; finished_record[4]=finished_aad[4];
    memcpy(finished_record+5,finished_cipher,finished_plain_len);
    memcpy(finished_record+5+finished_plain_len,finished_tag,16);
    send_tcp_packet(server_ip,443,client_seq+1+0,
                    server_seq+1,0x18,finished_record,
                    (uint16_t)(5+finished_plain_len+16));

    /* Derive application secrets and send an HTTP/1.1 GET record. */
    uint8_t derived_master[32], master[32];
    uint8_t empty_hash2[32];
    sha256_ctx_t appctx;
    sha256_init(&appctx);
    sha256_update(&appctx,finished,36);
    sha256_final(&appctx,empty_hash2);
    hkdf_expand_label_sha256(handshake_secret,"derived",empty_hash2,32,derived_master,32);
    hkdf_extract_sha256(derived_master,zero32,master);
    uint8_t client_app[32], server_app[32];
    hkdf_expand_label_sha256(master,"c ap traffic",empty_hash2,32,client_app,32);
    hkdf_expand_label_sha256(master,"s ap traffic",empty_hash2,32,server_app,32);
    (void)server_app;

    char request[512];
    size_t request_len=0;
    static const char http_get[]="GET ";
    static const char http_host[]=" HTTP/1.1\r\nHost: ";
    static const char http_end[]="\r\nConnection: close\r\n\r\n";
    for(size_t i=0;http_get[i];i++) request[request_len++]=http_get[i];
    for(const char *p=path;*p;p++) request[request_len++]=*p;
    for(size_t i=0;http_host[i];i++) request[request_len++]=http_host[i];
    for(const char *p=host;*p;p++) request[request_len++]=*p;
    for(size_t i=0;http_end[i];i++) request[request_len++]=http_end[i];
    request[request_len++]=23;
    request[request_len]='\0';

    uint8_t app_key[32],app_iv[12];
    hkdf_expand_label_sha256(client_app,"key",zero32,0,app_key,32);
    hkdf_expand_label_sha256(client_app,"iv",zero32,0,app_iv,12);
    uint8_t app_nonce[12]; memcpy(app_nonce,app_iv,12);
    uint8_t app_cipher[1024],app_tag[16];
    chacha20_poly1305_encrypt(app_key,app_nonce,finished_aad,5,
                              (uint8_t *)request,request_len,
                              app_cipher,app_tag);
    uint16_t app_len=(uint16_t)(request_len+16);
    uint8_t app_record[1280];
    app_record[0]=23;app_record[1]=0x03;app_record[2]=0x03;
    app_record[3]=(uint8_t)(app_len>>8);app_record[4]=(uint8_t)app_len;
    memcpy(app_record+5,app_cipher,request_len);
    memcpy(app_record+5+request_len,app_tag,16);
    send_tcp_packet(server_ip,443,client_seq+1+(uint32_t)(finished_plain_len+16),
                    server_seq+1,0x18,app_record,(uint16_t)(5+request_len+16));
    return -2;
}

const http_vtable http = {
    .init = http_init,
    .resolve = resolve_host,
    .get = http_get,
    .https_get = https_get,
};
