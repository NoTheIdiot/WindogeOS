#ifndef UTIL_SYSCALL_H
#define UTIL_SYSCALL_H

#include <dogeio.h>
#include <stdint.h>
#include <syscalls.h>
#include "syscallc.h"

static inline uint64_t syscall_util(syscall_regs_t* regs) {
    int opcode = (int)regs->rdi;

    switch (opcode) {
        case UTIL_SLEEPMS: {
            uint64_t ms = regs->rsi;
            sleep_ms(ms);
            return 0;
        }

        case UTIL_REBOOT: {
            acpi.reboot();
            return 0;
        }

        case UTIL_SHUTDOWN: {
            acpi.shutdown();
            return 0;
        }

        case UTIL_GETDATE: {
            rtc_t* time = (rtc_t*)regs->rsi;
            if (!is_valid_user_ptr(time, sizeof(time))) {
                sprintf("\033[91m[sc] util_gettime: user ptr invalid\033[0m\n");
                return -1;
            }
            rtc.get_time(time);
            return 0;
        }

        default: {
            return -1;
        }
    }

    return 0xFA;
}

#endif