#include <dogeio.h>
#include <stdint.h>
#include <stddef.h>
#include <limine.h>

typedef struct __attribute__((packed)) {
    uint8_t dst[6];
    uint8_t src[6];
} arp_packet;