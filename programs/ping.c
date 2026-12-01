#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"

#define PING_DEFAULT_COUNT 4
#define PING_MAX_COUNT 10
#define PING_TIMEOUT_MS 1000

static bool parse_ipv4(const char *text, uint8_t address[4]) {
    if (!text || !address) {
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

        address[octet] = (uint8_t)value;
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

static bool parse_count(const char *text, uint32_t *count) {
    if (!text || !count || *text == '\0') {
        return false;
    }

    uint32_t value = 0;
    while (*text) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(*text - '0');
        if (value > (PING_MAX_COUNT - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        text++;
    }

    if (value == 0 || value > PING_MAX_COUNT) {
        return false;
    }
    *count = value;
    return true;
}

static void print_usage(void) {
    puts("Usage: ping <IPv4 address> [count 1-10]");
}

void _start(int argc, char **argv) {
    uint8_t address[4];
    uint32_t count = PING_DEFAULT_COUNT;
    if (argc < 2 || argc > 3 || argv == NULL) {
        print_usage();
        doge_exit();
        return;
    }

    if (!parse_ipv4(argv[1], address)) {
        printf("ping: invalid IPv4 address '%s'\n",
               argv[1] ? argv[1] : "(missing)");
        print_usage();
        doge_exit();
        return;
    }

    if (argc == 3 && !parse_count(argv[2], &count)) {
        printf("ping: count must be between 1 and 10: '%s'\n",
               argv[2] ? argv[2] : "(missing)");
        print_usage();
        doge_exit();
        return;
    }

    printf("PING %u.%u.%u.%u: %u request(s)\n",
           (unsigned int)address[0], (unsigned int)address[1],
           (unsigned int)address[2], (unsigned int)address[3],
           (unsigned int)count);

    uint32_t received = 0;
    for (uint32_t sequence = 1; sequence <= count; sequence++) {
        int elapsed = net_ping_ipv4(address, PING_TIMEOUT_MS);
        if (elapsed < 0) {
            printf("Request timeout for seq=%u\n", (unsigned int)sequence);
        } else {
            printf("Reply from %u.%u.%u.%u: seq=%u time=%dms\n",
                   (unsigned int)address[0], (unsigned int)address[1],
                   (unsigned int)address[2], (unsigned int)address[3],
                   (unsigned int)sequence, elapsed);
            received++;
        }

        if (sequence < count) {
            wait(1000);
        }
    }

    printf("%u packets transmitted, %u received, %u lost\n",
           (unsigned int)count, (unsigned int)received,
           (unsigned int)(count - received));
    doge_exit();
}
