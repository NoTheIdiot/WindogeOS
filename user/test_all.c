#include "../library/dogeio.h"

int main(int argc, char **argv) {
    printf("\033[96m[TEST] main argc=%d pid=%d\033[0m\n",
           argc, proccess.getpid());

    for (int i = 0; i < argc; i++) {
        printf("[TEST] argv[%d]=%s\n", i, argv[i] ? argv[i] : "(null)");
    }

    int child = proccess.create("/programs/multitask_child.elf", 0, 0, NULL);
    printf("\033[96m[TEST] create child pid=%d\033[0m\n", child);

    for (int i = 1; i <= 3; i++) {
        printf("\033[93m[TEST] yield step=%d pid=%d\033[0m\n",
               i, proccess.getpid());
        proccess.yield();
    }

    uint8_t ip[4];
    int dns_rc = network.dns("10.0.2.2", ip);
    printf("[TEST] dns rc=%d ip=%d.%d.%d.%d\033[0m\n",
           dns_rc, ip[0], ip[1], ip[2], ip[3]);

    return 0;
}
