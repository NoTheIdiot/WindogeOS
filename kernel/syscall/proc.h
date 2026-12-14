#ifndef PROC_H
#define PROC_H

#include <stdint.h>
#include <bool.h>
#include <dogeio.h>
#include <syscalls.h>
#include "inter.h"

extern int run(char* filename, size_t file_size, int argc, char** argv);
extern int create(char* filename, size_t file_size, int argc, char** argv);

static inline uint64_t handle_proc(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case 1: {
            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, (const char *)regs->rsi, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            size_t file_size = (size_t)regs->rdx;
            /* x86_64 `syscall` clobbers RCX with return RIP; read argc from r10/r9 if passed there */
            int argc = (int)regs->r10;
            const char *const *user_argv = (const char *const *)regs->r8;

            static char kargv_storage[MAX_EXEC_ARGS][MAX_ARG_LEN];
            static char *kargv_ptrs[MAX_EXEC_ARGS + 1];

            if (argc < 0 || argc > MAX_EXEC_ARGS) {
                return ERR_INVAL;
            }

            if (argc > 0) {
                if (!user_argv || !is_valid_user_ptr(user_argv, (size_t)argc * sizeof(char *))) {
                    return ERR_BAD_PTR;
                }
                for (int i = 0; i < argc; i++) {
                    const char *uarg = NULL;
                    if (!copy_from_user(&uarg, &user_argv[i], sizeof(uarg))) {
                        return ERR_BAD_PTR;
                    }
                    if (!uarg) {
                        argc = i;
                        break;
                    }
                    if (!copy_str_from_user(kargv_storage[i], uarg, MAX_ARG_LEN)) {
                        return ERR_BAD_PTR;
                    }
                    kargv_ptrs[i] = kargv_storage[i];
                }
            }
            kargv_ptrs[argc] = NULL;

            sprintf("[SYSCALL] PROC spawn: file=%s size=%llu argc=%d argv=%p\n",
                    kfilename, (unsigned long long)file_size, argc, (void *)user_argv);

            uint64_t saved_kernel_rsp = bsp_cpu_data.kernel_rsp;
            uint64_t saved_user_scratch = bsp_cpu_data.user_rsp_scratch;
            uint64_t saved_heap = heap_pointer;

            uint64_t stack_bottom = (uint64_t)&syscall_stack[0];
            uint64_t sp_now = current_rsp_u64();
            uint64_t child_rsp = (sp_now - 256ULL) & ~0xFULL;

            if (child_rsp > stack_bottom + 4096ULL && child_rsp <= saved_kernel_rsp) {
                bsp_cpu_data.kernel_rsp = child_rsp;
            } else if (saved_kernel_rsp > stack_bottom + NESTED_SYSCALL_SLICE) {
                bsp_cpu_data.kernel_rsp = (saved_kernel_rsp - NESTED_SYSCALL_SLICE) & ~0xFULL;
            }

            heap_pointer = USER_START;
            refresh_kernel_gs_base();

            sprintf("[PROC] Before");
            int run_result = run(kfilename, file_size, argc,
                                 (argc > 0) ? kargv_ptrs : NULL);
            sprintf("[PROC] After");

            bsp_cpu_data.kernel_rsp = saved_kernel_rsp;
            bsp_cpu_data.user_rsp_scratch = saved_user_scratch;
            heap_pointer = saved_heap;

            sprintf("[PROC] restore:\n");
            sprintf("  saved_kernel_rsp=0x%llx\n", saved_kernel_rsp);
            sprintf("  current_kernel_rsp=0x%llx\n", bsp_cpu_data.kernel_rsp);
            sprintf("  saved_user_scratch=0x%llx\n", saved_user_scratch);
            sprintf("  current_user_scratch=0x%llx\n",
                    bsp_cpu_data.user_rsp_scratch);
            sprintf("  saved_heap=0x%llx\n", saved_heap);
            sprintf("  current_heap=0x%llx\n", heap_pointer);

            refresh_kernel_gs_base();
            return run_result == 0 ? 0 : ERR_INVAL;
        }

        case 3: {
            sprintf("[SYSCALL] PROC exit\n");
            cleanup_pages();
            reset_syscall_run_state();
            heap_pointer = USER_START;
            if (kernel_program_launcher_rsp == 0) {
                halt();
            }
            syscall_exit_to_launcher();
            return 0;
        }

        case 2: {
            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, (const char *)regs->rsi, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            size_t file_size = (size_t)regs->rdx;
            int argc = (int)regs->r10;
            const char *const *user_argv = (const char *const *)regs->r8;

            static char kargv_storage[MAX_EXEC_ARGS][MAX_ARG_LEN];
            static char *kargv_ptrs[MAX_EXEC_ARGS + 1];

            if (argc < 0 || argc > MAX_EXEC_ARGS) {
                return ERR_INVAL;
            }

            if (argc > 0) {
                if (!user_argv || !is_valid_user_ptr(user_argv, (size_t)argc * sizeof(char *))) {
                    return ERR_BAD_PTR;
                }
                for (int i = 0; i < argc; i++) {
                    const char *uarg = NULL;
                    if (!copy_from_user(&uarg, &user_argv[i], sizeof(uarg))) {
                        return ERR_BAD_PTR;
                    }
                    if (!uarg) {
                        argc = i;
                        break;
                    }
                    if (!copy_str_from_user(kargv_storage[i], uarg, MAX_ARG_LEN)) {
                        return ERR_BAD_PTR;
                    }
                    kargv_ptrs[i] = kargv_storage[i];
                }
            }
            kargv_ptrs[argc] = NULL;

            sprintf("[SYSCALL] PROC create: file=%s size=%llu argc=%d argv=%p\n",
                    kfilename, (unsigned long long)file_size, argc, (void *)user_argv);

            int pid = create(kfilename, file_size, argc,
                             (argc > 0) ? kargv_ptrs : NULL);
            return (pid >= 0) ? (uint64_t)pid : ERR_INVAL;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}
#endif