#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

extern void sleep_ms(uint64_t ms);

#define ETH_MAX_FRAME 1514
#define MAX_UDP_PAYLOAD (1500 - 20 - 8)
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
    sprintf("net_test_arp: sent rc=%d\n", rc);

    uint8_t rx_buf[2048];
    for (int i = 0; i < 500; i++) {
        int len = net_recv(rx_buf, sizeof(rx_buf));
        if (len >= (int)sizeof(arp_pkt_t)) {
            arp_pkt_t *rep = (arp_pkt_t *)rx_buf;
            if (bswap16(rep->ethertype) == 0x0806 && bswap16(rep->oper) == 2) {
                memcpy(out_gw_mac, rep->sha, 6);
                printf("net_test_arp: reply from %02x:%02x:%02x:%02x:%02x:%02x (len=%d)\n",
                       out_gw_mac[0], out_gw_mac[1], out_gw_mac[2],
                       out_gw_mac[3], out_gw_mac[4], out_gw_mac[5], len);
                sprintf("net_test_arp: reply from %02x:%02x:%02x:%02x:%02x:%02x (len=%d)\n",
                        out_gw_mac[0], out_gw_mac[1], out_gw_mac[2],
                        out_gw_mac[3], out_gw_mac[4], out_gw_mac[5], len);
                return true;
            }
        }
        sleep_ms(1);
    }

    printf("net_test_arp: timed out\n");
    sprintf("net_test_arp: timed out\n");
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
    ping->tot_len = bswap16(20 + 8 + payload_len);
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
    return net_send(frame_buf, total_frame_len);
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
    sprintf("net_test_ping: sent rc=%d\n", rc);

    if (rc < 0) {
        return false;
    }

    int elapsed = wait_for_ping_reply(gateway_ip, sequence, 500);
    if (elapsed < 0) {
        printf("net_test_ping: timed out\n");
        sprintf("net_test_ping: timed out\n");
        return false;
    }

    printf("net_test_ping: pong from %u.%u.%u.%u seq=%u (time=%dms)\n",
           gateway_ip[0], gateway_ip[1], gateway_ip[2], gateway_ip[3],
           sequence, elapsed);
    sprintf("net_test_ping: pong from %u.%u.%u.%u seq=%u (time=%dms)\n",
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
    pkt->tot_len = bswap16(20 + 8 + payload_len);
    pkt->ttl     = 64;
    pkt->proto   = 17;
    pkt->src_ip[0] = 10; pkt->src_ip[1] = 0; pkt->src_ip[2] = 2; pkt->src_ip[3] = 15;
    pkt->dst_ip[0] = 10; pkt->dst_ip[1] = 0; pkt->dst_ip[2] = 2; pkt->dst_ip[3] = 2;
    pkt->ip_csum = net_checksum(&pkt->ver_ihl, 20);

    pkt->src_port = bswap16(src_port);
    pkt->dst_port = bswap16(dst_port);
    pkt->udp_len  = bswap16(8 + payload_len);
    memcpy(pkt->payload, msg, payload_len);

    size_t total_frame_len = sizeof(udp_pkt_t) + payload_len;
    int rc = net_send(frame_buf, total_frame_len);
    printf("net_send_udp_str: sent %zu bytes, rc=%d\n", payload_len, rc);
    sprintf("net_send_udp_str: sent %zu bytes, rc=%d\n", payload_len, rc);
    return rc;
}

void test_networking(void) {
    sleep_ms(500);
    uint8_t gw_mac[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};
    net_test_arp(gw_mac);
    bool ping_ok = net_test_ping(gw_mac, "WindogeOS Ping!");
    net_send_udp_str(gw_mac, 12345, 9999, "I'm going to touch you");
    bool tcp_ok = net_test_tcp_https(gw_mac);
    if (ping_ok && tcp_ok) {
        sprintf("NET_TEST_OK\n");
    } else {
        sprintf("NET_TEST_FAILED ping=%d tcp=%d\n", ping_ok, tcp_ok);
    }
}
