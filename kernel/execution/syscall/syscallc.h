#ifndef INTERNAH_H
#define INTERNAH_H

#include <string.h>

extern void syscall_entry(void);
extern void syscall_exit_to_launcher(void);

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    uint32_t low = (uint32_t)val;
    uint32_t high = (uint32_t)(val >> 32);
    __asm__ volatile("wrmsr" : : "a"(low), "d"(high), "c"(msr));
}

#define MSR_IA32_EFER           0xC0000080
#define MSR_IA32_STAR           0xC0000081
#define MSR_IA32_LSTAR          0xC0000082
#define MSR_IA32_SFMASK         0xC0000084
#define MSR_IA32_KERNEL_GS_BASE 0xC0000102

#define EFER_SCE                (1ULL << 0)
#define RFLAGS_IF               (1ULL << 9)
#define RFLAGS_DF               (1ULL << 10)

#define USER_CODE_BASE           0x0000000000400000ULL
#define USER_STACK_BASE          0x00007FFFF0000000ULL
#define USER_ADDRESS_LIMIT       0x0000800000000000ULL
#define USER_LIMIT               0x0000800000000000ULL
#define USER_START               0x0000000010000000ULL

#define USER_IO_LIMIT            65536U
#define USER_STRING_LIMIT        4096U
#define USER_PATH_LIMIT          256U
#define USER_INPUT_LIMIT         256U
#define NET_IO_LIMIT             4096U
#define NET_TIMEOUT_LIMIT_MS     120000U
#define MAX_EXEC_ARGS            32U
#define MAX_ARG_LEN              256U
#define NESTED_SYSCALL_SLICE     16384ULL
#define SYSCALL_STACK_SIZE       65536U
#define SYSCALL_STACK_MIN_HEADROOM 4096ULL
#define RDRAND_MAX_RETRIES       10U
#define IPC_MSG_MAX              256U

typedef struct {
    uint64_t kernel_rsp;    // [gs:0]
    uint64_t user_rsp;      // [gs:8]
} __attribute__((packed)) cpu_data_t;

// Must match the exact reverse push order in syscall_entry
// why though? fuck the guy who did it
typedef struct {
    uint64_t rax, rbx, rdx, rsi, rdi, rbp;
    uint64_t r8, r9, r10, r12, r13, r14, r15;
    uint64_t r11, rcx, rsp;
} __attribute__((packed)) syscall_regs_t;

extern cpu_data_t bsp_cpu_dat;
extern uint8_t syscall_stack[65536] __attribute__((aligned(16)));

static inline bool is_valid_user_ptr(const void *ptr, size_t len) {
    uintptr_t addr = (uintptr_t)ptr;
    if (addr == 0) {
        return false;
    }
    if (addr >= USER_LIMIT) {
        return false;
    }
    if (len > (size_t)(USER_LIMIT - addr)) {
        return false;
    }
    return true;
}

static inline bool copy_str_from_user(char *dst, const char *user_src, size_t max_len) {
    if (!dst || max_len == 0) {
        return false;
    }
    dst[0] = '\0';
    if (!user_src) {
        return false;
    }

    for (size_t i = 0; i < max_len; i++) {
        if (!is_valid_user_ptr(&user_src[i], 1)) {
            dst[0] = '\0';
            return false;
        }
        char c = user_src[i];
        dst[i] = c;
        if (c == '\0') {
            return true;
        }
    }

    dst[max_len - 1] = '\0';
    return false;
}

static inline bool copy_from_user(void *dst, const void *user_src, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!dst || !user_src) {
        return false;
    }
    if (!is_valid_user_ptr(user_src, len)) {
        return false;
    }
    memcpy(dst, user_src, len);
    return true;
}

static inline bool copy_to_user(void *user_dst, const void *src, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!user_dst || !src) {
        return false;
    }
    if (!is_valid_user_ptr(user_dst, len)) {
        return false;
    }
    memcpy(user_dst, src, len);
    return true;
}


#endif