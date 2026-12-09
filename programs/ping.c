#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"

#define PING_DEFAULT_TIMEOUT_MS 5000U
#define PING_MAX_TIMEOUT_MS     30000U
#define PING_DEFAULT_COUNT      4U
#define PING_MAX_COUNT          100U

static bool parse_ipv4(const char *text, uint8_t out_ip[4]) {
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

static bool parse_u32_range(const char *text, uint32_t min_val, uint32_t max_val,
                            uint32_t *out_val) {
    if (!text || !*text || !out_val) {
        return false;
    }

    uint32_t value = 0;
    while (*text) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(*text - '0');
        if (value > (max_val - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        text++;
    }

    if (value < min_val || value > max_val) {
        return false;
    }
    *out_val = value;
    return true;
}

static void copy_trimmed(const char *src, char *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) {
        if (dst && dst_cap > 0) dst[0] = '\0';
        return;
    }

    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
        src++;
    }

    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' ||
                       src[len - 1] == '\r' || src[len - 1] == '\n')) {
        len--;
    }

    if (len >= dst_cap) {
        len = dst_cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void print_usage(void) {
    puts("Usage: ping <IPv4> [count 1-100] [timeout_ms 1-30000]");
}

void _start(int argc, char **argv) {
    if (argc < 2 || argc > 4 || argv == NULL || !argv[1] || !*argv[1]) {
        print_usage();
        doge_exit();
        return;
    }

    char ip_arg[64];
    copy_trimmed(argv[1], ip_arg, sizeof(ip_arg));
    uint8_t target_ip[4];
    if (!parse_ipv4(ip_arg, target_ip)) {
        printf("ping: invalid IPv4 address '%s'\n", ip_arg);
        print_usage();
        doge_exit();
        return;
    }

    if (target_ip[0] == 0 && target_ip[1] == 0 &&
        target_ip[2] == 0 && target_ip[3] == 0) {
        printf("ping: cannot ping 0.0.0.0\n");
        doge_exit();
        return;
    }

    uint32_t count = PING_DEFAULT_COUNT;
    if (argc >= 3) {
        char count_arg[32];
        copy_trimmed(argv[2], count_arg, sizeof(count_arg));
        if (!parse_u32_range(count_arg, 1U, PING_MAX_COUNT, &count)) {
            printf("ping: count must be between 1 and %u: '%s'\n",
                   (unsigned int)PING_MAX_COUNT, count_arg);
            print_usage();
            doge_exit();
            return;
        }
    }

    uint32_t timeout_ms = PING_DEFAULT_TIMEOUT_MS;
    if (argc >= 4) {
        char timeout_arg[32];
        copy_trimmed(argv[3], timeout_arg, sizeof(timeout_arg));
        if (!parse_u32_range(timeout_arg, 1U, PING_MAX_TIMEOUT_MS, &timeout_ms)) {
            printf("ping: timeout must be between 1 and %u ms: '%s'\n",
                   (unsigned int)PING_MAX_TIMEOUT_MS, timeout_arg);
            print_usage();
            doge_exit();
            return;
        }
    }

    printf("PING %u.%u.%u.%u (count=%u, timeout=%ums)\n",
           target_ip[0], target_ip[1], target_ip[2], target_ip[3],
           (unsigned int)count, (unsigned int)timeout_ms);

    uint32_t received = 0;
    for (uint32_t seq = 1; seq <= count; seq++) {
        int rc = net_ping_ipv4(target_ip, timeout_ms);
        if (rc >= 0) {
            received++;
            printf("Reply from %u.%u.%u.%u: seq=%u status=%d\n",
                   target_ip[0], target_ip[1], target_ip[2], target_ip[3],
                   (unsigned int)seq, rc);
        } else {
            printf("Request timeout for %u.%u.%u.%u: seq=%u (rc=%d)\n",
                   target_ip[0], target_ip[1], target_ip[2], target_ip[3],
                   (unsigned int)seq, rc);
        }
    }

    printf("--- %u.%u.%u.%u ping statistics ---\n",
           target_ip[0], target_ip[1], target_ip[2], target_ip[3]);
    printf("%u packets transmitted, %u received\n",
           (unsigned int)count, (unsigned int)received);

    doge_exit();
}