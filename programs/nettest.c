#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"

void _start(void) {
    uint8_t address[4];
    if (dns_resolve_ipv4("github.com", address, 8000) != 0) {
        puts("NET_TEST_FAILED: DNS");
        doge_exit();
        return;
    }

    printf("DNS github.com -> %u.%u.%u.%u\n",
           (unsigned int)address[0], (unsigned int)address[1],
           (unsigned int)address[2], (unsigned int)address[3]);
    if (tcp_connect(address, 443, 8000) != 0) {
        puts("NET_TEST_FAILED: TCP");
        doge_exit();
        return;
    }

    tcp_close();
    puts("NET_TEST_OK");
    doge_exit();
}
