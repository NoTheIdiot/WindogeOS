#ifndef PROC_SYSCALL_H
#define PROC_SYSCALL_H

#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include "syscallc.h"
#include <syscalls.h>

#ifndef PROC_RUN_MAX_ELF_BYTES
#define PROC_RUN_MAX_ELF_BYTES (4u * 1024u * 1024u)
#endif

typedef struct page_node {
    uint64_t frame;
    struct page_node* next;
} page_node_t;

typedef struct process {
    uintptr_t pml4;
    int       exit_code;
    page_node_t* owned_pages;
    struct process* parent;
} process_t;

extern process_t* current_proc;
extern exfat_vol boot_drive;
extern void __attribute__((noreturn)) syscall_exit_to_launcher(void);
extern int run(char* filename, size_t size, int argc, char** argv);

static inline uint64_t syscall_proc(syscall_regs_t* regs) {
    int opcode = (int)regs->rdi;

    switch (opcode) {
        case PROC_RUN: {
            const char* user_path = (const char*)regs->rsi;
            if (!user_path || user_path[0] == '\0') {
                return (uint64_t)-1;
            }

            char kpath[256];
            size_t len = 0;
            while (len < sizeof(kpath) - 1 && user_path[len] != '\0') {
                kpath[len] = user_path[len];
                len++;
            }
            kpath[len] = '\0';
            if (len == 0) {
                return (uint64_t)-1;
            }

            char* argv[2] = { kpath, NULL };
            int rc = run(kpath, PROC_RUN_MAX_ELF_BYTES, 1, argv);
            return (uint64_t)(int64_t)rc;
        }

        case PROC_EXIT: {
            if (current_proc) {
                current_proc->exit_code = (int)regs->rsi;
            }
            syscall_exit_to_launcher();
            __builtin_unreachable();
        }

        default:
            return (uint64_t)-1;
    }
}

#endif
