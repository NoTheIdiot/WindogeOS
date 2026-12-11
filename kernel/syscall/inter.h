#ifndef INTER_H
#define INTER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifndef INTER_TRACE_BYTES
#define INTER_TRACE_BYTES 0
#endif

#ifndef PAGE_SIZE
#define PAGE_SIZE 4096ULL
#endif

#define ANSI_RESET               "\033[0m"
#define ANSI_BOLD                "\033[1m"
#define ANSI_RED                 "\033[31m"
#define ANSI_GREEN               "\033[32m"
#define ANSI_YELLOW              "\033[33m"
#define ANSI_BLUE                "\033[34m"
#define ANSI_MAGENTA             "\033[35m"
#define ANSI_CYAN                "\033[36m"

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
#define SYSCALL_STACK_MIN_HEADROOM 4096ULL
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

static inline uint64_t syscall_stack_base_u64(void) {
    return (uint64_t)(uintptr_t)&syscall_stack[0];
}

static inline uint64_t syscall_stack_top_u64(void) {
    return (uint64_t)(uintptr_t)&syscall_stack[SYSCALL_STACK_SIZE];
}

static inline void check_and_log_kernel_rsp(const char *ctx) {
    const char *label = (ctx && ctx[0] != '\0') ? ctx : "check";
    uint64_t ksp = bsp_cpu_data.kernel_rsp;
    uint64_t base = syscall_stack_base_u64();
    uint64_t top = syscall_stack_top_u64();

    if (ksp < base || ksp > top) {
        sprintf(ANSI_BOLD ANSI_RED "[inter:kstack]" ANSI_RESET " [%s] OUT OF BOUNDS kernel_rsp=0x%016llx stack=[0x%016llx..0x%016llx]\n",
                label,
                (unsigned long long)ksp,
                (unsigned long long)base,
                (unsigned long long)top);
        return;
    }

    uint64_t headroom = ksp - base;
    uint64_t used = top - ksp;
    if (headroom < SYSCALL_STACK_MIN_HEADROOM) {
        sprintf(ANSI_BOLD ANSI_YELLOW "[inter:kstack]" ANSI_RESET " [%s] LOW HEADROOM kernel_rsp=0x%016llx used=%llu headroom=%llu (<%llu)\n",
                label,
                (unsigned long long)ksp,
                (unsigned long long)used,
                (unsigned long long)headroom,
                (unsigned long long)SYSCALL_STACK_MIN_HEADROOM);
    } else {
        sprintf(ANSI_CYAN "[inter:kstack]" ANSI_RESET " [%s] kernel_rsp=0x%016llx used=%llu headroom=%llu\n",
                label,
                (unsigned long long)ksp,
                (unsigned long long)used,
                (unsigned long long)headroom);
    }
}

static inline uint64_t current_rsp_u64(void) {
    uint64_t sp = 0;
    __asm__ volatile ("mov %%rsp, %0" : "=r"(sp));
    uint64_t base = syscall_stack_base_u64();
    uint64_t top = syscall_stack_top_u64();
    if (sp < base || sp > top) {
        sprintf(ANSI_YELLOW "[inter:rsp]" ANSI_RESET " RSP=0x%016llx outside syscall_stack [0x%016llx..0x%016llx)\n",
                (unsigned long long)sp,
                (unsigned long long)base,
                (unsigned long long)top);
    } else {
        sprintf(ANSI_CYAN "[inter:rsp]" ANSI_RESET " RSP=0x%016llx (stack used=%llu bytes, headroom=%llu)\n",
                (unsigned long long)sp,
                (unsigned long long)(top - sp),
                (unsigned long long)(sp - base));
    }
    return sp;
}

static inline void refresh_kernel_gs_base(void) {
    uint64_t gs_base = (uint64_t)&bsp_cpu_data;
    if (bsp_cpu_data.kernel_rsp == 0) {
        bsp_cpu_data.kernel_rsp = syscall_stack_top_u64();
        sprintf(ANSI_YELLOW "[inter:gs]" ANSI_RESET " kernel_rsp was 0; restored to 0x%016llx\n",
                (unsigned long long)bsp_cpu_data.kernel_rsp);
    }
    check_and_log_kernel_rsp("refresh_gs");
    sprintf(ANSI_BLUE "[inter:gs]" ANSI_RESET " setting KERNEL_GS_BASE (MSR 0x%x) -> 0x%016llx (kernel_rsp=0x%016llx, scratch=0x%016llx)\n",
            MSR_IA32_KERNEL_GS_BASE,
            (unsigned long long)gs_base,
            (unsigned long long)bsp_cpu_data.kernel_rsp,
            (unsigned long long)bsp_cpu_data.user_rsp_scratch);
    __asm__ volatile ("" ::: "memory");
    wrmsr(MSR_IA32_KERNEL_GS_BASE, gs_base);
    sprintf(ANSI_GREEN "[inter:gs]" ANSI_RESET " KERNEL_GS_BASE updated\n");
}

static inline bool is_valid_user_ptr(const void *ptr, size_t len) {
    uintptr_t addr = (uintptr_t)ptr;
    if (addr == 0) {
        sprintf(ANSI_RED "[inter:uptr]" ANSI_RESET " FAIL: null user pointer (len=%llu)\n",
                (unsigned long long)len);
        return false;
    }
    if (addr >= USER_LIMIT) {
        sprintf(ANSI_RED "[inter:uptr]" ANSI_RESET " FAIL: addr=0x%016llx >= USER_LIMIT=0x%016llx (len=%llu)\n",
                (unsigned long long)addr,
                (unsigned long long)USER_LIMIT,
                (unsigned long long)len);
        return false;
    }
    if (len > (size_t)(USER_LIMIT - addr)) {
        sprintf(ANSI_RED "[inter:uptr]" ANSI_RESET " FAIL: addr=0x%016llx len=%llu wraps USER_LIMIT=0x%016llx\n",
                (unsigned long long)addr,
                (unsigned long long)len,
                (unsigned long long)USER_LIMIT);
        return false;
    }
    if (addr < USER_CODE_BASE) {
        sprintf(ANSI_YELLOW "[inter:uptr]" ANSI_RESET " WARN: low user addr=0x%016llx < USER_CODE_BASE=0x%016llx (len=%llu)\n",
                (unsigned long long)addr,
                (unsigned long long)USER_CODE_BASE,
                (unsigned long long)len);
    }
    return true;
}

static inline bool copy_str_from_user(char *dst, const char *user_src, size_t max_len) {
    if (!dst || max_len == 0) {
        sprintf(ANSI_RED "[inter:copy_str]" ANSI_RESET " FAIL: invalid dst=%p or max_len=%llu\n",
                (void *)dst, (unsigned long long)max_len);
        return false;
    }
    dst[0] = '\0';
    if (!user_src) {
        sprintf(ANSI_RED "[inter:copy_str]" ANSI_RESET " FAIL: user_src is NULL (dst=%p)\n",
                (void *)dst);
        return false;
    }

    for (size_t i = 0; i < max_len; i++) {
        if (!is_valid_user_ptr(&user_src[i], 1)) {
            sprintf(ANSI_RED "[inter:copy_str]" ANSI_RESET " FAIL: invalid user byte at i=%llu user_src=%p\n",
                    (unsigned long long)i, (const void *)user_src);
            dst[0] = '\0';
            return false;
        }
        char c = user_src[i];
        dst[i] = c;
#if INTER_TRACE_BYTES
        sprintf(ANSI_CYAN "[inter:copy_str:byte]" ANSI_RESET " [%llu] = 0x%02x ('%c')\n",
                (unsigned long long)i,
                (unsigned char)c,
                (c >= 32 && c < 127) ? c : '.');
#endif
        if (c == '\0') {
            sprintf(ANSI_GREEN "[inter:copy_str]" ANSI_RESET " OK: len=%llu dst=%p str=\"%s\"\n",
                    (unsigned long long)i, (void *)dst, dst);
            return true;
        }
    }

    dst[max_len - 1] = '\0';
    sprintf(ANSI_YELLOW "[inter:copy_str]" ANSI_RESET " FAIL: missing NUL within max_len=%llu; truncated to \"%s\"\n",
            (unsigned long long)max_len, dst);
    return false;
}

static inline bool copy_from_user(void *dst, const void *user_src, size_t len) {
    if (len == 0) {
        sprintf(ANSI_CYAN "[inter:copy_from_u]" ANSI_RESET " OK: 0 bytes (dst=%p user_src=%p)\n",
                dst, user_src);
        return true;
    }
    if (!dst || !user_src) {
        sprintf(ANSI_RED "[inter:copy_from_u]" ANSI_RESET " FAIL: NULL pointer dst=%p user_src=%p len=%llu\n",
                dst, user_src, (unsigned long long)len);
        return false;
    }
    if (!is_valid_user_ptr(user_src, len)) {
        sprintf(ANSI_RED "[inter:copy_from_u]" ANSI_RESET " FAIL: bad user range user_src=%p len=%llu\n",
                user_src, (unsigned long long)len);
        return false;
    }
    memcpy(dst, user_src, len);
#if INTER_TRACE_BYTES
    sprintf(ANSI_GREEN "[inter:copy_from_u]" ANSI_RESET " OK: copied %llu bytes user_src=%p -> dst=%p\n",
            (unsigned long long)len, user_src, dst);
#endif
    return true;
}

static inline bool copy_to_user(void *user_dst, const void *src, size_t len) {
    if (len == 0) {
        sprintf(ANSI_CYAN "[inter:copy_to_u]" ANSI_RESET " OK: 0 bytes (user_dst=%p src=%p)\n",
                user_dst, src);
        return true;
    }
    if (!user_dst || !src) {
        sprintf(ANSI_RED "[inter:copy_to_u]" ANSI_RESET " FAIL: NULL pointer user_dst=%p src=%p len=%llu\n",
                user_dst, src, (unsigned long long)len);
        return false;
    }
    if (!is_valid_user_ptr(user_dst, len)) {
        sprintf(ANSI_RED "[inter:copy_to_u]" ANSI_RESET " FAIL: bad user range user_dst=%p len=%llu\n",
                user_dst, (unsigned long long)len);
        return false;
    }
    memcpy(user_dst, src, len);
    sprintf(ANSI_GREEN "[inter:copy_to_u]" ANSI_RESET " OK: copied %llu bytes src=%p -> user_dst=%p\n",
            (unsigned long long)len, src, user_dst);
    return true;
}

static inline void unmap_and_free_range(uint64_t start, uint64_t end) {
    if (start >= end) {
        sprintf(ANSI_YELLOW "[inter:unmap]" ANSI_RESET " SKIP: start=0x%016llx >= end=0x%016llx\n",
                (unsigned long long)start, (unsigned long long)end);
        return;
    }
    if (end > USER_LIMIT) {
        sprintf(ANSI_RED "[inter:unmap]" ANSI_RESET " FAIL: end=0x%016llx > USER_LIMIT=0x%016llx\n",
                (unsigned long long)end, (unsigned long long)USER_LIMIT);
        return;
    }

    uint64_t aligned_start = start & ~(PAGE_SIZE - 1ULL);
    uint64_t aligned_end = end;
    if (aligned_end > UINT64_MAX - (PAGE_SIZE - 1ULL)) {
        aligned_end = UINT64_MAX & ~(PAGE_SIZE - 1ULL);
    } else {
        aligned_end = (aligned_end + PAGE_SIZE - 1ULL) & ~(PAGE_SIZE - 1ULL);
    }

    uint64_t unmapped = 0;
    uint64_t freed = 0;

    sprintf(ANSI_BLUE "[inter:unmap]" ANSI_RESET " range [0x%016llx .. 0x%016llx) (req [0x%016llx .. 0x%016llx))\n",
            (unsigned long long)aligned_start,
            (unsigned long long)aligned_end,
            (unsigned long long)start,
            (unsigned long long)end);

    for (uint64_t va = aligned_start; va < aligned_end; va += PAGE_SIZE) {
        uintptr_t phys = unmap_page((uintptr_t)va);
        if (phys != 0) {
            unmapped++;
            free_page(phys);
            freed++;
#if INTER_TRACE_BYTES
            sprintf(ANSI_MAGENTA "[inter:unmap:page]" ANSI_RESET " va=0x%016llx phys=0x%016llx freed\n",
                    (unsigned long long)va, (unsigned long long)phys);
#endif
        }
        if (va > UINT64_MAX - PAGE_SIZE) {
            sprintf(ANSI_RED "[inter:unmap]" ANSI_RESET " WARN: VA overflow guard hit at 0x%016llx\n",
                    (unsigned long long)va);
            break;
        }
    }

    sprintf(ANSI_GREEN "[inter:unmap]" ANSI_RESET " DONE: unmapped=%llu freed=%llu pages\n",
            (unsigned long long)unmapped, (unsigned long long)freed);
}

static inline bool arch_rdrand64(uint64_t *out) {
    if (!out) {
        sprintf(ANSI_RED "[inter:rdrand]" ANSI_RESET " FAIL: out pointer is NULL\n");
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
            sprintf(ANSI_GREEN "[inter:rdrand]" ANSI_RESET " OK: val=0x%016llx (attempt %u/%u)\n",
                    (unsigned long long)val, attempt + 1, RDRAND_MAX_RETRIES);
            return true;
        }
        sprintf(ANSI_YELLOW "[inter:rdrand]" ANSI_RESET " retry %u/%u failed (CF=0)\n",
                attempt + 1, RDRAND_MAX_RETRIES);
    }
    sprintf(ANSI_RED "[inter:rdrand]" ANSI_RESET " FAIL: no entropy after %u attempts\n",
            RDRAND_MAX_RETRIES);
    return false;
}

static inline bool get_cpu_brand_string(char *out, size_t out_cap) {
    if (!out || out_cap == 0) {
        sprintf(ANSI_RED "[inter:cpuid]" ANSI_RESET " FAIL: invalid out=%p or out_cap=%llu\n",
                (void *)out, (unsigned long long)out_cap);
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
        const char *fallback = "Unknown x86_64 CPU";
        size_t len = strlen(fallback);
        if (len >= out_cap) {
            len = out_cap - 1;
        }
        memcpy(out, fallback, len);
        out[len] = '\0';
        sprintf(ANSI_YELLOW "[inter:cpuid]" ANSI_RESET " max_ext=0x%08x < 0x80000004; using \"%s\"\n",
                max_ext, out);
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
    sprintf(ANSI_GREEN "[inter:cpuid]" ANSI_RESET " brand=\"%s\" (max_ext=0x%08x)\n",
            out, max_ext);
    return true;
}

static inline uint64_t saturating_add_u64(uint64_t a, uint64_t b) {
    if (a > UINT64_MAX - b) {
        sprintf(ANSI_RED "[inter:sat_add]" ANSI_RESET " OVERFLOW SATURATED: 0x%016llx + 0x%016llx -> UINT64_MAX\n",
                (unsigned long long)a, (unsigned long long)b);
        return UINT64_MAX;
    }
    return a + b;
}

static inline bool query_limine_ram_bytes(uint64_t *out_total_bytes, uint64_t *out_usable_bytes) {
    struct limine_memmap_response *resp = memmap_request.response;
    if (!resp || resp->entries == NULL || resp->entry_count == 0) {
        sprintf(ANSI_RED "[inter:ram]" ANSI_RESET " FAIL: Limine memmap response unavailable (resp=%p)\n",
                (void *)resp);
        return false;
    }

    uint64_t total = 0;
    uint64_t usable = 0;

    for (uint64_t i = 0; i < resp->entry_count; i++) {
        struct limine_memmap_entry *entry = resp->entries[i];
        if (!entry) {
            sprintf(ANSI_YELLOW "[inter:ram]" ANSI_RESET " entry[%llu] is NULL; skipping\n",
                    (unsigned long long)i);
            continue;
        }

        switch (entry->type) {
            case LIMINE_MEMMAP_USABLE:
                usable = saturating_add_u64(usable, entry->length);
                total = saturating_add_u64(total, entry->length);
                sprintf(ANSI_GREEN "[inter:ram]" ANSI_RESET " [%llu] USABLE base=0x%016llx len=%llu\n",
                        (unsigned long long)i,
                        (unsigned long long)entry->base,
                        (unsigned long long)entry->length);
                break;
            case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
            case LIMINE_MEMMAP_FRAMEBUFFER:
            case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
            case LIMINE_MEMMAP_ACPI_NVS:
            case LIMINE_MEMMAP_RESERVED:
                total = saturating_add_u64(total, entry->length);
                sprintf(ANSI_BLUE "[inter:ram]" ANSI_RESET " [%llu] RESERVED/META (type=%llu) base=0x%016llx len=%llu\n",
                        (unsigned long long)i,
                        (unsigned long long)entry->type,
                        (unsigned long long)entry->base,
                        (unsigned long long)entry->length);
                break;
            case LIMINE_MEMMAP_BAD_MEMORY:
            default:
                sprintf(ANSI_YELLOW "[inter:ram]" ANSI_RESET " [%llu] SKIP type=%llu base=0x%016llx len=%llu\n",
                        (unsigned long long)i,
                        (unsigned long long)entry->type,
                        (unsigned long long)entry->base,
                        (unsigned long long)entry->length);
                break;
        }
    }

    if (out_total_bytes) {
        *out_total_bytes = total;
    }
    if (out_usable_bytes) {
        *out_usable_bytes = usable;
    }
    sprintf(ANSI_GREEN "[inter:ram]" ANSI_RESET " total=%llu bytes usable=%llu bytes\n",
            (unsigned long long)total, (unsigned long long)usable);
    return true;
}

static inline void reset_syscall_run_state(void) {
    uint64_t prev_heap = heap_pointer;
    bool had_ipc = g_ipc_slot.has_msg;
    size_t ipc_len = g_ipc_slot.len;

    heap_pointer = USER_START;
    bsp_cpu_data.kernel_rsp = syscall_stack_top_u64();
    bsp_cpu_data.user_rsp_scratch = 0;
    memset(&g_ipc_slot, 0, sizeof(g_ipc_slot));

    sprintf(ANSI_BLUE "[inter:reset]" ANSI_RESET " heap 0x%016llx -> 0x%016llx | kernel_rsp=0x%016llx | cleared_ipc=(has_msg=%d, len=%llu)\n",
            (unsigned long long)prev_heap,
            (unsigned long long)heap_pointer,
            (unsigned long long)bsp_cpu_data.kernel_rsp,
            (int)had_ipc,
            (unsigned long long)ipc_len);

    refresh_kernel_gs_base();
}

__attribute__((noreturn))
static inline void process_exit(uint64_t raw_status, const char *tag) {
    const char *safe_tag = (tag && tag[0] != '\0') ? tag : "process";
    int exit_code = (int)(int64_t)raw_status;
    last_exit_code = exit_code;

    sprintf(ANSI_BOLD ANSI_YELLOW "[%s]" ANSI_RESET " exiting with code %d (raw=0x%016llx, rsp=0x%016llx)\n",
            safe_tag,
            exit_code,
            (unsigned long long)raw_status,
            (unsigned long long)current_rsp_u64());

    if (kernel_program_launcher_rsp == 0) {
        sprintf(ANSI_BOLD ANSI_RED "[%s]" ANSI_RESET " FATAL: kernel_program_launcher_rsp is NULL; halting CPU\n",
                safe_tag);
        halt();
        __builtin_unreachable();
    }

    sprintf(ANSI_BLUE "[%s]" ANSI_RESET " cleaning up user pages...\n", safe_tag);
    cleanup_pages();
    sprintf(ANSI_GREEN "[%s]" ANSI_RESET " user pages cleaned up\n", safe_tag);

    reset_syscall_run_state();

    sprintf(ANSI_GREEN "[%s]" ANSI_RESET " returning to launcher (launcher_rsp=0x%016llx)\n",
            safe_tag, (unsigned long long)kernel_program_launcher_rsp);
    __asm__ volatile ("" ::: "memory");
    syscall_exit_to_launcher();
    __builtin_unreachable();
}

#endif /* INTER_H */