#include "../library/dogeio.h"

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("\033[96m[MULTITASK] parent started: pid=%d\033[0m\n", proccess.getpid());
    int pid = proccess.create("/programs/multitask_child.elf", 0, 0, NULL);
    printf("\033[96m[MULTITASK] parent created child pid=%d\033[0m\n", pid);

    for (int i = 1; i <= 5; i++) {
        printf("\033[93m[MULTITASK] PARENT step %d\033[0m\n", i);
        volatile uint64_t spin = 0;
        while (spin++ < 100000ULL) {
            __asm__ volatile("pause");
        }
    }

    printf("\033[92m[MULTITASK] parent finished\033[0m\n");
    return 0;
}
