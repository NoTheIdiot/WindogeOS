#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"
#include "../dogec/stdint.h"
#include "../dogec/root.h"

__attribute__((noreturn, used)) void _start(int argc, char **argv) {
    (void)argc;
    (void)argv;

    for (int i = 0; i < 20; i++) {
        putchar('A');
        for (volatile uint64_t delay = 0; delay < 200000ULL; delay++) {
        }
    }

    root_proc(PROC_EXIT);
    doge_exit();
    for (;;) {
        __asm__ volatile ("hlt");
    }
}