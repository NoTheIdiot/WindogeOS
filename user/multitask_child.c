#include "../library/dogeio.h"

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("\033[95m[MULTITASK] child started: pid=%d\033[0m\n", proccess.getpid());

    for (int i = 1; i <= 5; i++) {
        printf("\033[94m[MULTITASK] CHILD step %d\033[0m\n", i);
        volatile uint64_t spin = 0;
        while (spin++ < 100000ULL) {
            __asm__ volatile("pause");
        }
    }

    printf("\033[92m[MULTITASK] child finished\033[0m\n");
    return 0;
}
