#include <dogeio.h>
#include <stdint.h>

bool net_test_tcp_https(const uint8_t gw_mac[6]) {
    static const uint8_t https_ip[4] = { 1, 1, 1, 1 };
    if (!gw_mac) {
        return false;
    }

    sprintf("net_test_tcp: connecting to 1.1.1.1:443\n");
    if (tcp_connect(https_ip, gw_mac, 443, 8000) != 0) {
        sprintf("net_test_tcp: connection failed\n");
        return false;
    }

    sprintf("net_test_tcp: connected to 1.1.1.1:443\n");
    tcp_close();
    return true;
}