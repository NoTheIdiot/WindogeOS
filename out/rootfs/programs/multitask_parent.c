#include "../library/dogeio.h"

void _start(void) {
    printf("task parent pid=%d\n", proccess.getpid());
    int pid = proccess.create("/programs/multitask_child.elf", 0, 0, NULL);
    printf("created pid=%d\n", pid);
    proccess.yield();
    proccess.exit();
}
