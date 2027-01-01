#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <syscalls.h>

#include "syscallc.h"
#include "proc.h"
#include "text.h"
#include "util.h"
#include "fs.h"
#include "net.h"

cpu_data_t bsp_cpu_data = {0};
uint8_t syscall_stack[65536] __attribute__((aligned(16)));
process_t* current_proc = NULL;

void init_syscalls(void) {
    uint32_t eax, ebx, ecx, edx;

    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000U), "c"(0));
    uint64_t nx_bit = 0;
    if (eax >= 0x80000001U) {
        __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001U), "c"(0));
        if (edx & (1U << 20)) {
            nx_bit = (1ULL << 11);
        }
    }

    uint64_t efer = rdmsr(MSR_IA32_EFER) | EFER_SCE | nx_bit;
    wrmsr(MSR_IA32_EFER, efer);

    // Bits 47:32 = Kernel CS (0x08 -> Kernel SS becomes 0x10)
    // Bits 63:48 = User Base CS (0x13 -> User SS becomes 0x1B, User 64-bit CS becomes 0x23)
    uint64_t star = ((uint64_t)0x13 << 48) | ((uint64_t)0x08 << 32);
    wrmsr(MSR_IA32_STAR, star);

    wrmsr(MSR_IA32_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    wrmsr(MSR_IA32_SFMASK, RFLAGS_IF | RFLAGS_DF);

    bsp_cpu_data.kernel_rsp = (uint64_t)(uintptr_t)(syscall_stack + sizeof(syscall_stack));
    bsp_cpu_data.user_rsp = 0;

    wrmsr(0xC0000101, (uint64_t)(uintptr_t)&bsp_cpu_data);
    wrmsr(MSR_IA32_KERNEL_GS_BASE, (uint64_t)(uintptr_t)&bsp_cpu_data);

    sprintf("\033[96mSyscalls initialized, much wow, ugheriug.\033[0m\n");
}

uint64_t syscall_handler(syscall_regs_t *regs) {
    switch (regs->rax) {
        case PROC:
            return syscall_proc(regs);
        case TEXT:
            return syscall_text(regs);
        case UTIL:
            return syscall_util(regs);
        case FS:
            return syscall_fs(regs);
        case NET:
            return syscall_net(regs);
        default:
            sprintf("[sc] handler: unknown section\n");
            return 0xFF;
    }
}
