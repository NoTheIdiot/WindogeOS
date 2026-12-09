#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#define TCP_FRAME_SIZE 2048
#define TCP_IP_HEADER_SIZE 20
#define TCP_HEADER_SIZE 20
#define TCP_MSS 1460
#define TCP_RECV_BUFFER_SIZE 4096

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10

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
    uint32_t sequence;
    uint32_t acknowledgment;
    uint8_t data_offset;
    uint8_t flags;
    uint16_t window;
    uint16_t tcp_checksum;
    uint16_t urgent;
    uint8_t payload[];
} tcp_packet_t;

typedef enum {
    TCP_CLOSED,
    TCP_SYN_SENT,
    TCP_ESTABLISHED,
    TCP_CLOSE_WAIT
} tcp_state_t;

static tcp_state_t tcp_state;
static uint8_t remote_mac[6];
static uint8_t remote_ip[4];
static uint16_t local_port;
static uint16_t next_local_port = 49152;
static uint16_t remote_port;
static uint32_t local_sequence;
static uint32_t remote_sequence;
static uint16_t ip_identification;
static uint8_t tcp_rx_buffer[TCP_RECV_BUFFER_SIZE];
static size_t tcp_rx_length;

static uint16_t byte_swap16(uint16_t value) {
    return (uint16_t)((value << 8) | (value >> 8));
}

static uint32_t byte_swap32(uint32_t value) {
    return ((value & 0x000000FFU) << 24) |
           ((value & 0x0000FF00U) << 8) |
           ((value & 0x00FF0000U) >> 8) |
           ((value & 0xFF000000U) >> 24);
}

static uint32_t checksum_add(uint32_t sum, const uint8_t *data, size_t length) {
    while (length >= 2) {
        sum += ((uint32_t)data[0] << 8) | data[1];
        data += 2;
        length -= 2;
    }
    if (length != 0) {
        sum += (uint32_t)data[0] << 8;
    }
    return sum;
}

static uint16_t checksum_finish(uint32_t sum) {
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static uint16_t tcp_checksum(const uint8_t src_ip[4], const uint8_t dst_ip[4],
                             const uint8_t *segment, size_t segment_length) {
    uint8_t pseudo_header[12];
    memcpy(pseudo_header, src_ip, 4);
    memcpy(pseudo_header + 4, dst_ip, 4);
    pseudo_header[8] = 0;
    pseudo_header[9] = 6;
    pseudo_header[10] = (uint8_t)(segment_length >> 8);
    pseudo_header[11] = (uint8_t)segment_length;

    uint32_t sum = checksum_add(0, pseudo_header, sizeof(pseudo_header));
    sum = checksum_add(sum, segment, segment_length);
    return checksum_finish(sum);
}

static int send_segment(uint8_t flags, const void *payload, uint16_t payload_length,
                        bool include_mss) {
    uint8_t frame[TCP_FRAME_SIZE];
    const uint16_t tcp_header_length = include_mss ? 24 : TCP_HEADER_SIZE;
    const uint16_t ip_length = TCP_IP_HEADER_SIZE + tcp_header_length + payload_length;
    const uint16_t frame_length = (uint16_t)(14 + ip_length);
    if (frame_length > sizeof(frame)) {
        return -1;
    }

    memset(frame, 0, frame_length);
    tcp_packet_t *packet = (tcp_packet_t *)frame;
    memcpy(packet->dst, remote_mac, 6);
    memcpy(packet->src, net_mac, 6);
    packet->ethertype = byte_swap16(0x0800);
    packet->version_ihl = 0x45;
    packet->total_length = byte_swap16(ip_length);
    packet->id = byte_swap16(ip_identification++);
    packet->ttl = 64;
    packet->protocol = 6;
    packet->src_ip[0] = 10;
    packet->src_ip[1] = 0;
    packet->src_ip[2] = 2;
    packet->src_ip[3] = 15;
    memcpy(packet->dst_ip, remote_ip, sizeof(remote_ip));
    packet->checksum = byte_swap16(checksum_finish(
        checksum_add(0, &packet->version_ihl, TCP_IP_HEADER_SIZE)));

    packet->src_port = byte_swap16(local_port);
    packet->dst_port = byte_swap16(remote_port);
    packet->sequence = byte_swap32(local_sequence);
    packet->acknowledgment = byte_swap32(remote_sequence);
    packet->data_offset = (uint8_t)((tcp_header_length / 4) << 4);
    packet->flags = flags;
    packet->window = byte_swap16(TCP_RECV_BUFFER_SIZE);

    if (include_mss) {
        packet->payload[0] = 2;
        packet->payload[1] = 4;
        packet->payload[2] = (uint8_t)(TCP_MSS >> 8);
        packet->payload[3] = (uint8_t)TCP_MSS;
    }
    if (payload_length != 0) {
        memcpy((uint8_t *)packet + 14 + TCP_IP_HEADER_SIZE + tcp_header_length,
               payload, payload_length);
    }
    packet->tcp_checksum = byte_swap16(tcp_checksum(
        packet->src_ip, packet->dst_ip, (uint8_t *)packet + 14 + TCP_IP_HEADER_SIZE,
        tcp_header_length + payload_length));

    return net_send(frame, frame_length);
}

static bool packet_matches_connection(const uint8_t *frame, int length,
                                      tcp_packet_t **out_packet,
                                      uint16_t *out_tcp_length) {
    if (length < 14 + TCP_IP_HEADER_SIZE + TCP_HEADER_SIZE) {
        return false;
    }

    tcp_packet_t *packet = (tcp_packet_t *)frame;
    if (byte_swap16(packet->ethertype) != 0x0800 ||
        packet->protocol != 6 ||
        memcmp(packet->src_ip, remote_ip, sizeof(remote_ip)) != 0 ||
        packet->dst_ip[0] != 10 || packet->dst_ip[1] != 0 ||
        packet->dst_ip[2] != 2 || packet->dst_ip[3] != 15) {
        return false;
    }

    const uint8_t ip_header_length = (uint8_t)((packet->version_ihl & 0x0F) * 4);
    const uint16_t ip_total_length = byte_swap16(packet->total_length);
    if (ip_header_length != TCP_IP_HEADER_SIZE ||
        ip_total_length < ip_header_length + TCP_HEADER_SIZE ||
        length < 14 + ip_total_length) {
        return false;
    }

    const uint8_t *tcp = frame + 14 + ip_header_length;
    const uint8_t tcp_header_length = (uint8_t)((tcp[12] >> 4) * 4);
    if (tcp_header_length < TCP_HEADER_SIZE ||
        tcp_header_length > ip_total_length - ip_header_length) {
        return false;
    }

    const uint16_t tcp_length = (uint16_t)(ip_total_length - ip_header_length);
    if (byte_swap16(packet->src_port) != remote_port ||
        byte_swap16(packet->dst_port) != local_port ||
        tcp_checksum(packet->src_ip, packet->dst_ip, tcp, tcp_length) != 0) {
        return false;
    }

    *out_packet = packet;
    *out_tcp_length = tcp_length;
    return true;
}

static bool poll_connection(void) {
    uint8_t frame[TCP_FRAME_SIZE];
    int length = net_recv(frame, sizeof(frame));
    if (length <= 0) {
        return false;
    }

    tcp_packet_t *packet;
    uint16_t tcp_length;
    if (!packet_matches_connection(frame, length, &packet, &tcp_length)) {
        return false;
    }

    const uint8_t *tcp = frame + 14 + TCP_IP_HEADER_SIZE;
    const uint8_t flags = tcp[13];
    const uint32_t sequence = byte_swap32(packet->sequence);
    const uint32_t acknowledgment = byte_swap32(packet->acknowledgment);
    const uint8_t tcp_header_length = (uint8_t)((tcp[12] >> 4) * 4);
    const uint16_t payload_length = (uint16_t)(tcp_length - tcp_header_length);

    memcpy(remote_mac, packet->src, sizeof(remote_mac));
    if (flags & TCP_RST) {
        tcp_state = TCP_CLOSED;
        return true;
    }

    if (tcp_state == TCP_SYN_SENT) {
        if ((flags & (TCP_SYN | TCP_ACK)) != (TCP_SYN | TCP_ACK) ||
            acknowledgment != local_sequence + 1) {
            return true;
        }
        remote_sequence = sequence + 1;
        local_sequence++;
        tcp_state = TCP_ESTABLISHED;
        send_segment(TCP_ACK, NULL, 0, false);
        return true;
    }

    if (tcp_state != TCP_ESTABLISHED && tcp_state != TCP_CLOSE_WAIT) {
        return true;
    }
    if (!(flags & TCP_ACK) || acknowledgment < local_sequence ||
        acknowledgment > local_sequence + TCP_MSS) {
        return true;
    }
    if (acknowledgment > local_sequence) {
        local_sequence = acknowledgment;
    }

    bool need_ack = false;
    if (payload_length != 0) {
        if (sequence == remote_sequence &&
            payload_length <= sizeof(tcp_rx_buffer) - tcp_rx_length) {
            memcpy(tcp_rx_buffer + tcp_rx_length, tcp + tcp_header_length, payload_length);
            tcp_rx_length += payload_length;
            remote_sequence += payload_length;
        }
        need_ack = true;
    }
    if (flags & TCP_FIN) {
        if (sequence + payload_length == remote_sequence) {
            remote_sequence++;
        }
        tcp_state = TCP_CLOSE_WAIT;
        need_ack = true;
    }
    if (need_ack) {
        send_segment(TCP_ACK, NULL, 0, false);
    }
    return true;
}

int tcp_connect(const uint8_t dst_ip[4], const uint8_t dst_mac[6],
                uint16_t dst_port, uint32_t timeout_ms) {
    if (!dst_ip || !dst_mac || dst_port == 0 || timeout_ms == 0 ||
        tcp_state != TCP_CLOSED) {
        return -1;
    }

    memcpy(remote_ip, dst_ip, sizeof(remote_ip));
    memcpy(remote_mac, dst_mac, sizeof(remote_mac));
    remote_port = dst_port;
    local_port = next_local_port++;
    if (next_local_port < 49152) {
        next_local_port = 49152;
    }
    local_sequence = 0x57494E44U + ip_identification++;
    remote_sequence = 0;
    tcp_rx_length = 0;
    tcp_state = TCP_SYN_SENT;

    uint32_t elapsed = 0;
    uint32_t retry_at = 0;
    while (elapsed < timeout_ms && tcp_state == TCP_SYN_SENT) {
        if (elapsed >= retry_at) {
            if (send_segment(TCP_SYN, NULL, 0, true) < 0) {
                tcp_state = TCP_CLOSED;
                return -1;
            }
            retry_at = elapsed + 1000;
        }
        poll_connection();
        sleep_ms(1);
        elapsed++;
    }

    if (tcp_state != TCP_ESTABLISHED) {
        tcp_state = TCP_CLOSED;
        return -1;
    }
    return 0;
}

int tcp_send(const void *data, uint16_t length) {
    if (tcp_state != TCP_ESTABLISHED || (!data && length != 0)) {
        return -1;
    }

    const uint8_t *bytes = (const uint8_t *)data;
    uint16_t sent = 0;
    while (sent < length) {
        uint16_t chunk = (uint16_t)(length - sent);
        if (chunk > TCP_MSS) {
            chunk = TCP_MSS;
        }
        uint32_t end_sequence = local_sequence + chunk;
        if (send_segment(TCP_ACK | TCP_PSH, bytes + sent, chunk, false) < 0) {
            return sent ? sent : -1;
        }

        bool acknowledged = false;
        for (uint32_t elapsed = 0; elapsed < 3000 && !acknowledged; elapsed++) {
            poll_connection();
            if (tcp_state == TCP_CLOSED) {
                return sent ? sent : -1;
            }
            acknowledged = local_sequence == end_sequence;
            if (!acknowledged) {
                sleep_ms(1);
            }
        }
        if (!acknowledged) {
            return sent ? sent : -1;
        }
        sent = (uint16_t)(sent + chunk);
    }
    return sent;
}

int tcp_recv(void *buffer, uint16_t capacity, uint32_t timeout_ms) {
    if ((!buffer && capacity != 0) || timeout_ms == 0 ||
        (tcp_state != TCP_ESTABLISHED && tcp_state != TCP_CLOSE_WAIT)) {
        return -1;
    }

    uint32_t elapsed = 0;
    while (tcp_rx_length == 0 && elapsed < timeout_ms &&
           tcp_state != TCP_CLOSE_WAIT && tcp_state != TCP_CLOSED) {
        poll_connection();
        if (tcp_rx_length == 0) {
            sleep_ms(1);
            elapsed++;
        }
    }

    if (tcp_rx_length == 0) {
        if (tcp_state == TCP_CLOSE_WAIT) {
            return 0;
        }
        if (tcp_state == TCP_CLOSED) {
            return -1;
        }
        return 0;
    }

    uint16_t count = (uint16_t)tcp_rx_length;
    if (count > capacity) {
        count = capacity;
    }
    memcpy(buffer, tcp_rx_buffer, count);
    tcp_rx_length -= count;
    if (tcp_rx_length != 0) {
        memmove(tcp_rx_buffer, tcp_rx_buffer + count, tcp_rx_length);
    }
    return count;
}

void tcp_close(void) {
    if (tcp_state == TCP_ESTABLISHED || tcp_state == TCP_CLOSE_WAIT) {
        send_segment(TCP_FIN | TCP_ACK, NULL, 0, false);
        local_sequence++;
    }
    tcp_state = TCP_CLOSED;
    tcp_rx_length = 0;
}