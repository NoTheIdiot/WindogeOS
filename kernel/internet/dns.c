#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

extern void sleep_ms(uint64_t ms);

#define DNS_FRAME_SIZE 600
#define DNS_QUERY_SIZE 512
#define DNS_TIMEOUT_MAX 120000

typedef struct __attribute__((packed)) {
    uint8_t dst[6];
    uint8_t src[6];
    uint16_t ethertype;
    uint8_t version_ihl;
    uint8_t tos;
    uint16_t total_length;
    uint16_t id;
    uint16_t fragment;
    uint8_t ttl;
    uint8_t protocol;
    uint16_t checksum;
    uint8_t src_ip[4];
    uint8_t dst_ip[4];
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t udp_length;
    uint16_t udp_checksum;
    uint8_t payload[];
} dns_udp_packet_t;

static uint16_t dns_bswap16(uint16_t value) {
    return (uint16_t)((value << 8) | (value >> 8));
}

static uint16_t dns_read_u16(const uint8_t *data) {
    return (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
}

static uint16_t dns_checksum(const void *data, size_t length) {
    const uint16_t *words = (const uint16_t *)data;
    uint32_t sum = 0;
    while (length > 1) {
        sum += *words++;
        length -= 2;
    }
    if (length != 0) {
        sum += *(const uint8_t *)words;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static bool dns_name_length(const char *hostname, size_t *length) {
    if (!hostname || !*hostname || !length) {
        return false;
    }

    size_t total = 0;
    size_t label = 0;
    for (const char *p = hostname; ; p++) {
        char ch = *p;
        if (ch == '.' || ch == '\0') {
            if (label == 0 || label > 63 || hostname[p - hostname - label] == '-' ||
                p[-1] == '-') {
                return false;
            }
            total += label + 1;
            label = 0;
            if (ch == '\0') {
                break;
            }
            continue;
        }
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-')) {
            return false;
        }
        label++;
    }

    if (total > 254) {
        return false;
    }
    *length = total + 1 + 4;
    return true;
}

static bool dns_append_name(uint8_t *query, size_t capacity, size_t *offset,
                            const char *hostname) {
    const char *label = hostname;
    const char *p = hostname;
    while (true) {
        if (*p == '.' || *p == '\0') {
            size_t label_length = (size_t)(p - label);
            if (*offset + label_length + 1 > capacity) {
                return false;
            }
            query[(*offset)++] = (uint8_t)label_length;
            memcpy(query + *offset, label, label_length);
            *offset += label_length;
            if (*p == '\0') {
                break;
            }
            label = p + 1;
        }
        p++;
    }

    if (*offset + 5 > capacity) {
        return false;
    }
    query[(*offset)++] = 0;
    query[(*offset)++] = 0;
    query[(*offset)++] = 1;
    query[(*offset)++] = 0;
    query[(*offset)++] = 1;
    return true;
}

static bool dns_skip_name(const uint8_t *message, size_t length, size_t *offset) {
    while (*offset < length) {
        uint8_t size = message[(*offset)++];
        if (size == 0) {
            return true;
        }
        if ((size & 0xC0) == 0xC0) {
            if (*offset >= length) {
                return false;
            }
            (*offset)++;
            return true;
        }
        if ((size & 0xC0) != 0 || size > 63 || size > length - *offset) {
            return false;
        }
        *offset += size;
    }
    return false;
}

static bool dns_parse_answer(const uint8_t *message, size_t length,
                             uint16_t transaction_id, uint8_t address[4]) {
    if (length < 12 || dns_read_u16(message) != transaction_id ||
        (message[2] & 0x80) == 0 || (message[2] & 0x78) != 0 ||
        (message[3] & 0x0F) != 0 || dns_read_u16(message + 4) != 1) {
        return false;
    }

    uint16_t answer_count = dns_read_u16(message + 6);
    size_t offset = 12;
    if (!dns_skip_name(message, length, &offset) || offset + 4 > length) {
        return false;
    }
    offset += 4;

    for (uint16_t i = 0; i < answer_count; i++) {
        if (!dns_skip_name(message, length, &offset) || offset + 10 > length) {
            return false;
        }
        uint16_t type = dns_read_u16(message + offset);
        uint16_t record_class = dns_read_u16(message + offset + 2);
        uint16_t record_length = dns_read_u16(message + offset + 8);
        offset += 10;
        if (record_length > length - offset) {
            return false;
        }
        if (type == 1 && record_class == 1 && record_length == 4) {
            memcpy(address, message + offset, 4);
            return true;
        }
        offset += record_length;
    }
    return false;
}

int net_resolve_ipv4(const char *hostname, uint8_t address[4],
                     uint32_t timeout_ms) {
    static const uint8_t gateway_mac[6] = {
        0x52, 0x55, 0x0A, 0x00, 0x02, 0x02
    };
    static const uint8_t dns_ip[4] = { 10, 0, 2, 3 };
    static uint16_t next_id = 1;
    static uint16_t next_port = 53000;

    size_t encoded_name_length;
    if (!address || timeout_ms == 0 || timeout_ms > DNS_TIMEOUT_MAX ||
        !dns_name_length(hostname, &encoded_name_length)) {
        return -1;
    }

    uint8_t query[DNS_QUERY_SIZE];
    memset(query, 0, sizeof(query));
    uint16_t transaction_id = next_id++;
    query[0] = (uint8_t)(transaction_id >> 8);
    query[1] = (uint8_t)transaction_id;
    query[2] = 1;
    query[5] = 1;
    size_t query_length = 12;
    if (!dns_append_name(query, sizeof(query), &query_length, hostname) ||
        query_length > encoded_name_length + 12) {
        return -1;
    }

    uint8_t frame[DNS_FRAME_SIZE];
    size_t frame_length = sizeof(dns_udp_packet_t) + query_length;
    if (frame_length > sizeof(frame)) {
        return -1;
    }
    memset(frame, 0, frame_length);

    dns_udp_packet_t *packet = (dns_udp_packet_t *)frame;
    memcpy(packet->dst, gateway_mac, sizeof(packet->dst));
    memcpy(packet->src, net_mac, sizeof(packet->src));
    packet->ethertype = dns_bswap16(0x0800);
    packet->version_ihl = 0x45;
    packet->total_length = dns_bswap16((uint16_t)(20 + 8 + query_length));
    packet->ttl = 64;
    packet->protocol = 17;
    packet->src_ip[0] = 10;
    packet->src_ip[1] = 0;
    packet->src_ip[2] = 2;
    packet->src_ip[3] = 15;
    memcpy(packet->dst_ip, dns_ip, sizeof(packet->dst_ip));
    packet->checksum = dns_checksum(&packet->version_ihl, 20);
    uint16_t source_port = next_port++;
    packet->src_port = dns_bswap16(source_port);
    packet->dst_port = dns_bswap16(53);
    packet->udp_length = dns_bswap16((uint16_t)(8 + query_length));
    memcpy(packet->payload, query, query_length);

    if (net_send(frame, (uint16_t)frame_length) < 0) {
        return -1;
    }

    for (uint32_t elapsed = 0; elapsed < timeout_ms; elapsed++) {
        uint8_t response[DNS_FRAME_SIZE];
        int length = net_recv(response, sizeof(response));
        if (length < 0) {
            return -1;
        }
        if (length >= (int)sizeof(dns_udp_packet_t)) {
            const dns_udp_packet_t *reply = (const dns_udp_packet_t *)response;
            uint16_t ip_length = dns_bswap16(reply->total_length);
            uint16_t udp_length = dns_bswap16(reply->udp_length);
            if (dns_bswap16(reply->ethertype) == 0x0800 &&
                reply->version_ihl == 0x45 && reply->protocol == 17 &&
                memcmp(reply->src_ip, dns_ip, sizeof(dns_ip)) == 0 &&
                reply->dst_ip[0] == 10 && reply->dst_ip[1] == 0 &&
                reply->dst_ip[2] == 2 && reply->dst_ip[3] == 15 &&
                dns_bswap16(reply->src_port) == 53 &&
                dns_bswap16(reply->dst_port) == source_port &&
                ip_length >= 28 && ip_length <= (uint16_t)(length - 14) &&
                udp_length >= 8 && udp_length <= ip_length - 20 &&
                dns_checksum(&reply->version_ihl, 20) == 0) {
                size_t message_length = udp_length - 8;
                if (dns_parse_answer(reply->payload, message_length,
                                     transaction_id, address)) {
                    return 0;
                }
            }
        }
        sleep_ms(1);
    }
    return -1;
}
