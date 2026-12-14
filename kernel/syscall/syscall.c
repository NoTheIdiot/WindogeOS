#include <dogeio.h>
#include <string.h>
#include <stdint.h>
#include <syscalls.h>
#include <bool.h>
#include <io.h>
#include <limine.h>
#include "inter.h"

#include "text.h"
#include "doge.h"
#include "ipc.h"
#include "proc.h"
#include "mem.h"
#include "net.h"
#include "fs.h"

extern volatile struct limine_memmap_request memmap_request;

uint64_t heap_pointer = USER_START;

extern mount_t exfat_vol;
extern uint64_t kernel_program_launcher_rsp;
extern uint64_t kernel_program_launcher_rflags;
__attribute__((noreturn)) extern void syscall_exit_to_launcher(void);
extern void syscall_entry(void);

uint8_t syscall_stack[65536] __attribute__((aligned(16)));
per_cpu_data_t bsp_cpu_data;
bool cpu_supports_nx;
bool cpu_supports_rdrand;

ipc_slot_t g_ipc_slot = {0};
int last_exit_code = 0;

uint64_t syscall_handler(registers_t *regs) {
    sprintf("[SYSCALL] rax=%llu rdi=%llu rsi=%llu\n", regs->rax, regs->rdi, regs->rsi);
    switch (regs->rax) {
        case TEXT: {
            return handle_text(regs);
        }

        case DOGE: {
            return handle_doge(regs);
        }

        case FS: {
            return handle_fs(regs);
        }

        case MEM: {
            return handle_mem(regs);
        }

        case IPC: {
            return handle_ipc(regs);
        }

        case PROC: {
            return handle_proc(regs);
        }

        case NET: {
            return handle_net(regs);
        }

        default: {
            printf("Unknown syscall attempted to execute: %llu\n", regs->rax);
            return ERR_UNKNOWN_SYSCALL;
        }
    }
}

void init_syscalls(void) {
    uint32_t max_basic_leaf;
    uint32_t cpuid_ebx;
    uint32_t cpuid_ecx;
    uint32_t cpuid_edx;
    __asm__ volatile (
        "cpuid"
        : "=a"(max_basic_leaf), "=b"(cpuid_ebx),
          "=c"(cpuid_ecx), "=d"(cpuid_edx)
        : "a"(0), "c"(0)
    );
    (void)cpuid_ebx;
    (void)cpuid_edx;
    if (max_basic_leaf >= 1) {
        uint32_t basic_features;
        __asm__ volatile (
            "cpuid"
            : "=a"(basic_features), "=b"(cpuid_ebx),
              "=c"(cpuid_ecx), "=d"(cpuid_edx)
            : "a"(1), "c"(0)
        );
        (void)basic_features;
        cpu_supports_rdrand = (cpuid_ecx & (1U << 30)) != 0;
    }

    uint32_t max_extended_leaf;
    __asm__ volatile (
        "cpuid"
        : "=a"(max_extended_leaf), "=b"(cpuid_ebx),
          "=c"(cpuid_ecx), "=d"(cpuid_edx)
        : "a"(0x80000000U), "c"(0)
    );
    (void)cpuid_ebx;
    (void)cpuid_ecx;
    if (max_extended_leaf >= 0x80000001U) {
        uint32_t extended_features;
        __asm__ volatile (
            "cpuid"
            : "=a"(extended_features), "=b"(cpuid_ebx),
              "=c"(cpuid_ecx), "=d"(cpuid_edx)
            : "a"(0x80000001U), "c"(0)
        );
        (void)extended_features;
        cpu_supports_nx = (cpuid_edx & (1U << 20)) != 0;
    }

    uint64_t efer = rdmsr(MSR_IA32_EFER) | EFER_SCE;
    if (cpu_supports_nx) {
        efer |= EFER_NXE;
    }
    wrmsr(MSR_IA32_EFER, efer);

    uint64_t kernel_cs = 0x08;
    uint64_t user_base = 0x10;

    uint64_t star = (kernel_cs << 32) | (user_base << 48);
    wrmsr(MSR_IA32_STAR, star);

    wrmsr(MSR_IA32_LSTAR, (uint64_t)syscall_entry);
    wrmsr(MSR_IA32_FMASK, RFLAGS_IF | RFLAGS_TF | RFLAGS_DF);

    bsp_cpu_data.kernel_rsp = (uint64_t)&syscall_stack[sizeof(syscall_stack)];
    bsp_cpu_data.user_rsp_scratch = 0;

    refresh_kernel_gs_base();

    uint64_t gs_base = (uint64_t)&bsp_cpu_data;
    uint64_t readback_gs = rdmsr(MSR_IA32_KERNEL_GS_BASE);
    sprintf("[SYSCALL] init: lstar=0x%llx kernel_rsp=0x%llx gs_base=0x%llx readback=0x%llx nx=%d rdrand=%d\n",
            (uint64_t)syscall_entry,
            bsp_cpu_data.kernel_rsp,
            gs_base,
            readback_gs,
            cpu_supports_nx ? 1 : 0,
            cpu_supports_rdrand ? 1 : 0);
}