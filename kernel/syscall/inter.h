#ifndef INTER_H
#define INTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef PAGE_SIZE
#define PAGE_SIZE 4096ULL
#endif

#define MSR_IA32_EFER            0xC0000080U
#define MSR_IA32_STAR            0xC0000081U
#define MSR_IA32_LSTAR           0xC0000082U
#define MSR_IA32_FMASK           0xC0000084U
#define MSR_IA32_KERNEL_GS_BASE  0xC0000102U

#define EFER_SCE                 (1ULL << 0)
#define EFER_NXE                 (1ULL << 11)

#define RFLAGS_TF                (1ULL << 8)
#define RFLAGS_IF                (1ULL << 9)
#define RFLAGS_DF                (1ULL << 10)

#define SYS_EXIT                 60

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
#define RDRAND_MAX_RETRIES       10U
#define IPC_MSG_MAX              256U

#ifndef DOGE_GET_CPU_NAME
#define DOGE_GET_CPU_NAME        9
#endif
#ifndef DOGE_GET_RAM
#define DOGE_GET_RAM             10
#endif

#ifndef ERR_UNKNOWN_SYSCALL
#define ERR_UNKNOWN_SYSCALL      ((uint64_t)-1)
#endif
#ifndef ERR_UNKNOWN_OPCODE
#define ERR_UNKNOWN_OPCODE       ((uint64_t)-2)
#endif
#ifndef ERR_BAD_PTR
#define ERR_BAD_PTR              ((uint64_t)-3)
#endif
#ifndef ERR_INVAL
#define ERR_INVAL                ((uint64_t)-4)
#endif

extern volatile struct limine_memmap_request memmap_request;

typedef struct {
    uint64_t size;
} doge_fs_stat_t;

typedef struct {
    uint64_t rax;
    uint64_t rbx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t r11;
    uint64_t rcx;
} __attribute__((packed)) registers_t;

typedef struct {
    uint64_t kernel_rsp;
    uint64_t user_rsp_scratch;
} __attribute__((packed)) per_cpu_data_t;

typedef struct {
    bool has_msg;
    uint64_t sender_tag;
    size_t len;
    uint8_t data[IPC_MSG_MAX];
} ipc_slot_t;

extern uint64_t heap_pointer;
extern mount_t exfat_vol;
extern uint64_t kernel_program_launcher_rsp;
extern uint64_t kernel_program_launcher_rflags;
extern uint8_t syscall_stack[SYSCALL_STACK_SIZE];
extern per_cpu_data_t bsp_cpu_data;
extern bool cpu_supports_nx;
extern bool cpu_supports_rdrand;
extern int last_exit_code;
extern ipc_slot_t g_ipc_slot;

__attribute__((noreturn)) extern void syscall_exit_to_launcher(void);
extern void syscall_entry(void);
extern void sti(void);
extern void halt(void);

static inline uint64_t current_rsp_u64(void) {
    uint64_t sp = 0;
    __asm__ volatile ("mov %%rsp, %0" : "=r"(sp));
    return sp;
}

static inline void refresh_kernel_gs_base(void) {
    uint64_t gs_base = (uint64_t)&bsp_cpu_data;
    __asm__ volatile ("" ::: "memory");
    wrmsr(MSR_IA32_KERNEL_GS_BASE, gs_base);
}

static inline bool is_valid_user_ptr(const void *ptr, size_t len) {
    uintptr_t addr = (uintptr_t)ptr;
    if (addr == 0 || addr >= USER_LIMIT) {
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
    if (!dst || !user_src || !is_valid_user_ptr(user_src, len)) {
        return false;
    }
    memcpy(dst, user_src, len);
    return true;
}

static inline bool copy_to_user(void *user_dst, const void *src, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!user_dst || !src || !is_valid_user_ptr(user_dst, len)) {
        return false;
    }
    memcpy(user_dst, src, len);
    return true;
}

static inline void unmap_and_free_range(uint64_t start, uint64_t end) {
    if (start >= end || end > USER_LIMIT) {
        return;
    }

    uint64_t aligned_start = start & ~(PAGE_SIZE - 1ULL);
    uint64_t aligned_end = end;
    if (aligned_end > UINT64_MAX - (PAGE_SIZE - 1ULL)) {
        aligned_end = UINT64_MAX & ~(PAGE_SIZE - 1ULL);
    } else {
        aligned_end = (aligned_end + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    }

    for (uint64_t va = aligned_start; va < aligned_end; va += PAGE_SIZE) {
        uintptr_t phys = unmap_page((uintptr_t)va);
        if (phys != 0) {
            free_page(phys);
        }
        if (va > UINT64_MAX - PAGE_SIZE) {
            break;
        }
    }
}

static inline bool arch_rdrand64(uint64_t *out) {
    if (!out) {
        return false;
    }
    for (uint32_t attempt = 0; attempt < RDRAND_MAX_RETRIES; attempt++) {
        uint64_t val = 0;
        uint8_t ok = 0;
        __asm__ volatile (
            "rdrand %0; setc %1"
            : "=r"(val), "=qm"(ok)
            :
            : "cc"
        );
        if (ok) {
            *out = val;
            return true;
        }
    }
    return false;
}

static inline bool get_cpu_brand_string(char *out, size_t out_cap) {
    if (!out || out_cap == 0) {
        return false;
    }
    out[0] = '\0';

    uint32_t max_ext = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile (
        "cpuid"
        : "=a"(max_ext), "=b"(ebx), "=c"(ecx), "=d"(edx)
        : "a"(0x80000000U), "c"(0)
    );
    (void)ebx;
    (void)ecx;
    (void)edx;

    if (max_ext < 0x80000004U) {
        size_t fallback_len = strlen("Unknown x86_64 CPU");
        if (fallback_len >= out_cap) {
            fallback_len = out_cap - 1;
        }
        memcpy(out, "Unknown x86_64 CPU", fallback_len);
        out[fallback_len] = '\0';
        return true;
    }

    uint32_t raw[12] = {0};
    const uint32_t leaves[3] = { 0x80000002U, 0x80000003U, 0x80000004U };

    for (int i = 0; i < 3; i++) {
        uint32_t a = 0, b = 0, c = 0, d = 0;
        __asm__ volatile (
            "cpuid"
            : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
            : "a"(leaves[i]), "c"(0)
        );
        raw[i * 4 + 0] = a;
        raw[i * 4 + 1] = b;
        raw[i * 4 + 2] = c;
        raw[i * 4 + 3] = d;
    }

    char brand[49];
    memcpy(brand, raw, 48);
    brand[48] = '\0';

    const char *p = brand;
    while (*p == ' ') {
        p++;
    }

    size_t len = strlen(p);
    while (len > 0 && p[len - 1] == ' ') {
        len--;
    }

    if (len >= out_cap) {
        len = out_cap - 1;
    }
    memcpy(out, p, len);
    out[len] = '\0';
    return true;
}

static inline uint64_t saturating_add_u64(uint64_t a, uint64_t b) {
    return (a > UINT64_MAX - b) ? UINT64_MAX : (a + b);
}

static inline bool query_limine_ram_bytes(uint64_t *out_total_bytes, uint64_t *out_usable_bytes) {
    struct limine_memmap_response *resp = memmap_request.response;
    if (!resp || resp->entries == NULL || resp->entry_count == 0) {
        return false;
    }

    uint64_t total = 0;
    uint64_t usable = 0;

    for (uint64_t i = 0; i < resp->entry_count; i++) {
        struct limine_memmap_entry *entry = resp->entries[i];
        if (!entry) {
            continue;
        }

        switch (entry->type) {
            case LIMINE_MEMMAP_USABLE:
                usable = saturating_add_u64(usable, entry->length);
                total = saturating_add_u64(total, entry->length);
                break;
            case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
            case LIMINE_MEMMAP_FRAMEBUFFER:
            case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
            case LIMINE_MEMMAP_ACPI_NVS:
            case LIMINE_MEMMAP_RESERVED:
                total = saturating_add_u64(total, entry->length);
                break;
            case LIMINE_MEMMAP_BAD_MEMORY:
            default:
                break;
        }
    }

    if (out_total_bytes) {
        *out_total_bytes = total;
    }
    if (out_usable_bytes) {
        *out_usable_bytes = usable;
    }
    return true;
}

static inline void reset_syscall_run_state(void) {
    heap_pointer = USER_START;
    bsp_cpu_data.kernel_rsp = (uint64_t)&syscall_stack[sizeof(syscall_stack)];
    bsp_cpu_data.user_rsp_scratch = 0;
    memset(&g_ipc_slot, 0, sizeof(g_ipc_slot));
    refresh_kernel_gs_base();
}

__attribute__((noreturn))
static inline void process_exit(uint64_t raw_status, const char *tag) {
    const char *safe_tag = (tag && tag[0] != '\0') ? tag : "process";
    int exit_code = (int)(int64_t)raw_status;
    last_exit_code = exit_code;

    sprintf("[%s] exiting with code %d (0x%llx)\n",
            safe_tag, exit_code, (unsigned long long)raw_status);

    if (kernel_program_launcher_rsp == 0) {
        sprintf("[%s] ERROR: kernel_program_launcher_rsp is NULL, halting\n", safe_tag);
        halt();
        __builtin_unreachable();
    }

    cleanup_pages();
    reset_syscall_run_state();

    __asm__ volatile ("" ::: "memory");
    syscall_exit_to_launcher();
    __builtin_unreachable();
}

#endif /* SYSCALL_HEADER_H */