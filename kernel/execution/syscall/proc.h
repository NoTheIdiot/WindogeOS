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
extern int create_task(char* filename, size_t size, int argc, char** argv);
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
            char storage[32][256];
            char* argv[32] = {0};
            argv[0] = kpath;
            int argc = (int)regs->r10;
            char** user_argv = (char**)regs->r8;
            if (argc < 0) argc = 0;
            if (argc > 32) argc = 32;
            for (int i = 1; i < argc; i++) {
                char* arg = NULL;
                if (!copy_from_user(&arg, &user_argv[i], sizeof(arg)) ||
                    !copy_str_from_user(storage[i], arg, sizeof(storage[i]))) {
                    return (uint64_t)-1;
                }
                argv[i] = storage[i];
            }
            int rc = run(kpath, PROC_RUN_MAX_ELF_BYTES, argc, argv);
            return (uint64_t)(int64_t)rc;
        }

        case PROC_CREATE: {
            const char* user_path = (const char*)regs->rsi;
            char kpath[256];
            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return (uint64_t)-1;
            }
            char storage[32][256];
            char* argv[32] = {0};
            argv[0] = kpath;
            int argc = (int)regs->r10;
            char** user_argv = (char**)regs->r8;
            if (argc < 0) argc = 0;
            if (argc > 32) argc = 32;
            for (int i = 1; i < argc; i++) {
                char* arg = NULL;
                if (!copy_from_user(&arg, &user_argv[i], sizeof(arg)) ||
                    !copy_str_from_user(storage[i], arg, sizeof(storage[i]))) {
                    return (uint64_t)-1;
                }
                argv[i] = storage[i];
            }
            int rc = create_task(kpath, PROC_RUN_MAX_ELF_BYTES, argc, argv);
            sprintf("\033[96m[MULTITAK] proc.create pid=%d path=%s rc=%d\033[0m\n",
                    scheduler_getpid(), kpath, rc);
            return (uint64_t)(int64_t)rc;
        }

        case PROC_GETPID: {
            return (uint64_t)scheduler_getpid();
        }

        case PROC_YIELD: {
            if (scheduler_is_suspended()) {
                sprintf("\033[93m[MULTITASK] direct proc.yield pid=%d\033[0m\n",
                        scheduler_getpid());
                return 0;
            }
            if (current_proc) {
                scheduler_frame_t* frame = &current_proc->frame;
                frame->r15 = regs->r15;
                frame->r14 = regs->r14;
                frame->r13 = regs->r13;
                frame->r12 = regs->r12;
                frame->r11 = regs->r11;
                frame->r10 = regs->r10;
                frame->r9 = regs->r9;
                frame->r8 = regs->r8;
                frame->rbp = regs->rbp;
                frame->rdi = regs->rdi;
                frame->rsi = regs->rsi;
                frame->rdx = regs->rdx;
                frame->rcx = regs->rcx;
                frame->rbx = regs->rbx;
                frame->rax = regs->rax;
                frame->rip = regs->rcx;
                frame->cs = 0x23;
                frame->rflags = regs->r11 | 0x202ULL;
                frame->rsp = regs->rsp;
                frame->ss = 0x1b;

                sprintf("\033[93m[MULTITASK] proc.yield pid=%d\033[0m\n",
                        scheduler_getpid());
                process_t* next = scheduler_yield_to_next();
                if (next) {
                    set_cr3(next->pml4);
                    isr_resume_frame(&next->frame);
                }
            }
            return 0;
        }

        case PROC_EXIT: {
            int exit_code = 0;
            sprintf("\033[92m[MULTITASK] proc.exit pid=%d code=%d\033[0m\n",
                    scheduler_getpid(), exit_code);
            if (!scheduler_is_suspended()) {
                process_t* next = scheduler_exit_current(exit_code);
                if (next) {
                    set_cr3(next->pml4);
                    isr_resume_frame(&next->frame);
                }
            }
            syscall_exit_to_launcher();
            __builtin_unreachable();
        }

        default:
            return (uint64_t)-1;
    }
}

#endif
