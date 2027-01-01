#include "../library/dogeio.h"

void _start(void) {
    printf("task child pid=%d\n", proccess.getpid());
    proccess.yield();
    proccess.exit();
}
