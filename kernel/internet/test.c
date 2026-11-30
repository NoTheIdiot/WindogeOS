#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

extern void sleep_ms(uint64_t ms);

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
    char     payload[15];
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
    char     payload[21];
} test_udp_pkt_t;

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

bool net_test_ping(const uint8_t gw_mac[6]) {
    icmp_pkt_t ping;
    memset(&ping, 0, sizeof(ping));
    memcpy(ping.dst, gw_mac, 6);
    memcpy(ping.src, net_mac, 6);
    ping.ethertype = bswap16(0x0800);

    ping.ver_ihl = 0x45;
    ping.tot_len = bswap16(20 + 8 + sizeof(ping.payload));
    ping.ttl     = 64;
    ping.proto   = 1;
    ping.src_ip[0] = 10; ping.src_ip[1] = 0; ping.src_ip[2] = 2; ping.src_ip[3] = 15;
    ping.dst_ip[0] = 10; ping.dst_ip[1] = 0; ping.dst_ip[2] = 2; ping.dst_ip[3] = 2;
    ping.ip_csum = net_checksum(&ping.ver_ihl, 20);

    ping.icmp_type = 8;
    ping.icmp_code = 0;
    ping.icmp_id   = bswap16(0x1337);
    ping.icmp_seq  = bswap16(1);
    memcpy(ping.payload, "WindogeOS Ping!", sizeof(ping.payload));
    ping.icmp_csum = net_checksum(&ping.icmp_type, 8 + sizeof(ping.payload));

    int rc = net_send(&ping, sizeof(ping));
    printf("net_test_ping: sent rc=%d\n", rc);
    sprintf("net_test_ping: sent rc=%d\n", rc);

    uint8_t rx_buf[2048];
    for (int i = 0; i < 500; i++) {
        int len = net_recv(rx_buf, sizeof(rx_buf));
        if (len >= (int)sizeof(icmp_pkt_t)) {
            icmp_pkt_t *rep = (icmp_pkt_t *)rx_buf;
            if (bswap16(rep->ethertype) == 0x0800 && rep->proto == 1 && rep->icmp_type == 0) {
                printf("net_test_ping: pong from %u.%u.%u.%u seq=%u (len=%d)\n",
                       rep->src_ip[0], rep->src_ip[1], rep->src_ip[2], rep->src_ip[3],
                       bswap16(rep->icmp_seq), len);
                sprintf("net_test_ping: pong from %u.%u.%u.%u seq=%u (len=%d)\n",
                        rep->src_ip[0], rep->src_ip[1], rep->src_ip[2], rep->src_ip[3],
                        bswap16(rep->icmp_seq), len);
                return true;
            }
        }
        sleep_ms(1);
    }

    printf("net_test_ping: timed out\n");
    sprintf("net_test_ping: timed out\n");
    return false;
}

int net_test_udp(const uint8_t gw_mac[6]) {
    test_udp_pkt_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    memcpy(pkt.dst, gw_mac, 6);
    memcpy(pkt.src, net_mac, 6);
    pkt.ethertype = bswap16(0x0800);

    pkt.ver_ihl = 0x45;
    pkt.tot_len = bswap16(20 + 8 + sizeof(pkt.payload));
    pkt.ttl     = 64;
    pkt.proto   = 17;
    pkt.src_ip[0] = 10; pkt.src_ip[1] = 0; pkt.src_ip[2] = 2; pkt.src_ip[3] = 15;
    pkt.dst_ip[0] = 10; pkt.dst_ip[1] = 0; pkt.dst_ip[2] = 2; pkt.dst_ip[3] = 2;
    pkt.ip_csum = net_checksum(&pkt.ver_ihl, 20);

    pkt.src_port = bswap16(12345);
    pkt.dst_port = bswap16(9999);
    pkt.udp_len  = bswap16(8 + sizeof(pkt.payload));
    memcpy(pkt.payload, "I'm going to touch you", sizeof(pkt.payload));

    int rc = net_send(&pkt, sizeof(pkt));
    printf("net_test_udp: sent rc=%d\n", rc);
    sprintf("net_test_udp: sent rc=%d\n", rc);
    return rc;
}

void test_networking(void) {
    sleep_ms(500);
    uint8_t gw_mac[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};
    net_test_arp(gw_mac);
    net_test_ping(gw_mac);
    net_test_udp(gw_mac);
}
