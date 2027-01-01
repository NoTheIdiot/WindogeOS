#ifndef PROC_SYSCALL_H
#define PROC_SYSCALL_H

#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include "syscallc.h"
#include <syscalls.h>
#include "../scheduler.h"

#ifndef PROC_RUN_MAX_ELF_BYTES
#define PROC_RUN_MAX_ELF_BYTES (4u * 1024u * 1024u)
#endif

extern void __attribute__((noreturn)) syscall_exit_to_launcher(void);
extern int run(char* filename, size_t size, int argc, char** argv);
extern void __attribute__((noreturn)) isr_resume_frame(void* frame);
extern void set_cr3(uintptr_t pml4);

static inline uint64_t syscall_proc(syscall_regs_t* regs) {
    int opcode = (int)regs->rdi;

    switch (opcode) {
        case PROC_RUN: {
            const char* user_path = (const char*)regs->rsi;
            char kpath[256];
            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return (uint64_t)-1;
            }

            char* argv[2] = { kpath, NULL };
            int rc = run(kpath, PROC_RUN_MAX_ELF_BYTES, 1, argv);
            return (uint64_t)(int64_t)rc;
        }

        case PROC_CREATE: {
            const char* user_path = (const char*)regs->rsi;
            char kpath[256];
            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return (uint64_t)-1;
            }

            char* argv[2] = { kpath, NULL };
            int rc = run(kpath, PROC_RUN_MAX_ELF_BYTES, 1, argv);
            return (uint64_t)(int64_t)rc;
        }

        case PROC_GETPID: {
            return (uint64_t)scheduler_getpid();
        }

        case PROC_YIELD: {
            scheduler_yield();
            return 0;
        }

        case PROC_EXIT: {
            int exit_code = (int)regs->rsi;
            process_t* next = scheduler_exit_current(exit_code);
            if (next) {
                set_cr3(next->pml4);
                isr_resume_frame(&next->frame);
            }
            syscall_exit_to_launcher();
            __builtin_unreachable();
        }

        default:
            return (uint64_t)-1;
    }
}

#endif
