#include "../library/dogeio.h"

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("[net] status=%d\n", network.status());
    uint8_t ip[4];
    int dns_rc = network.dns("10.0.2.2", ip);
    printf("[net] dns rc=%d ip=%d.%d.%d.%d\n",
           dns_rc, ip[0], ip[1], ip[2], ip[3]);
    printf("[net] http usage network.http(host,path,out,out_size)\n");
    printf("[net] https usage network.https(host,path,out,out_size)\n");
    return 0;
}
