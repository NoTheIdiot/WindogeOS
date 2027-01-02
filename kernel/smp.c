#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <limine.h>
#include <io.h>
#include <dogeio.h>

// i think there is a better idea for doing these...
// but i dont know them
#if !defined(LIMINE_MP_REQUEST) && !defined(LIMINE_SMP_REQUEST)
#define LIMINE_SMP_REQUEST { 0xc7b1dd30df4c8b88ULL, 0x0a82e883a194f07bULL, 0x95a67b819a1b857eULL, 0xa0b61b723b6a73e0ULL }

struct limine_smp_info {
    uint32_t processor_id;
    uint32_t lapic_id;
    uint64_t reserved;
    void (*goto_address)(struct limine_smp_info *info);
    uint64_t extra_argument;
};

struct limine_smp_response {
    uint64_t revision;
    uint32_t flags;
    uint32_t bsp_lapic_id;
    uint64_t cpu_count;
    struct limine_smp_info **cpus;
};

struct limine_smp_request {
    uint64_t id[4];
    uint64_t revision;
    struct limine_smp_response *response;
    uint64_t flags;
};
#endif

#ifndef MAX_CPUS
#define MAX_CPUS 256
#endif

// apic addresses and ids so smp can switch with it
#define LAPIC_DEFAULT_PHYS 0xFEE00000ULL
#define LAPIC_REG_ID       0x020U
#define LAPIC_REG_ICR_LO   0x300U
#define LAPIC_REG_ICR_HI   0x310U

#define ICR_DELIVERY_FIXED 0x00000000U
#define ICR_DEST_PHYSICAL  0x00000000U
#define ICR_LEVEL_ASSERT   0x00004000U
#define ICR_TRIG_EDGE      0x00000000U
#define ICR_STATUS_PENDING (1U << 12)

// define the smp information if it isn't defined
#if defined(LIMINE_MP_REQUEST)
typedef struct limine_mp_info smp_info_t;
typedef struct limine_mp_response smp_resp_t;
typedef struct limine_mp_request smp_req_t;
#define SMP_REQ_ID LIMINE_MP_REQUEST
#else
typedef struct limine_smp_info smp_info_t;
typedef struct limine_smp_response smp_resp_t;
typedef struct limine_smp_request smp_req_t;
#define SMP_REQ_ID LIMINE_SMP_REQUEST
#endif

// i wonder if i can support more cpus above 256
// is it risky? yeah. Is it worth it? probably not
static cpu_local_t  g_cpus[MAX_CPUS];
static uint32_t     g_cpu_count = 1;
static uint32_t     g_bsp_cpu_index = 0;
static bool         g_smp_initialized = false;
static spinlock_t   g_log_lock = { 0 };
static volatile uint8_t *g_lapic_mmio = NULL;

// i wonder if this should be moved to main
__attribute__((used, section(".limine_requests")))
static volatile smp_req_t g_smp_request = {
    .id = SMP_REQ_ID,
    .revision = 0,
    .response = NULL,
    .flags = 0
};

// sleepy cpus....
static inline void cpu_relax(void) {
    __asm__ volatile("pause" ::: "memory");
}

// PANIC PANIC PANIC
static inline void cpu_halt_forever(void) {
    for (;;) {
        __asm__ volatile("cli; hlt" ::: "memory");
    }
}

// lock the core from doing anything
void spin_lock(spinlock_t *lock) {
    for (;;) {
        while (__atomic_load_n(&lock->locked, __ATOMIC_RELAXED) != 0) {
            cpu_relax();
        }
        if (__atomic_exchange_n(&lock->locked, 1U, __ATOMIC_ACQUIRE) == 0U) {
            return;
        }
    }
}

// unlock it
void spin_unlock(spinlock_t *lock) {
    __atomic_store_n(&lock->locked, 0U, __ATOMIC_RELEASE);
}

// use this function to pray that apic mmio is mapped
static volatile uint8_t *ensure_lapic_mmio(void) {
    if (!g_lapic_mmio) {
        void *mapped = page_map_mmio(LAPIC_DEFAULT_PHYS, PAGE_SIZE);
        if (mapped) {
            g_lapic_mmio = (volatile uint8_t *)mapped;
        } else {
            page_map(LAPIC_DEFAULT_PHYS, LAPIC_DEFAULT_PHYS,
                     PAGE_PRESENT | PAGE_WRITABLE | PAGE_CACHE_DISABLE);
            g_lapic_mmio = (volatile uint8_t *)(uintptr_t)LAPIC_DEFAULT_PHYS;
        }
    }
    return g_lapic_mmio;
}

void smp_map_lapic_to_pml4(uintptr_t pml4_phys) {
    if (!pml4_phys) {
        return;
    }
    uintptr_t target = pml4_phys & PAGE_ADDRESS_MASK;
    uintptr_t prev = read_cr3();
    if (target != prev) {
        write_cr3(target);
    }
    page_map(LAPIC_DEFAULT_PHYS, LAPIC_DEFAULT_PHYS,
             PAGE_PRESENT | PAGE_WRITABLE | PAGE_CACHE_DISABLE);
    if (target != prev) {
        write_cr3(prev);
    }
}

static inline uint32_t lapic_read(uint32_t reg) {
    volatile uint8_t *base = ensure_lapic_mmio();
    if (!base) {
        return 0;
    }
    volatile uint32_t *addr = (volatile uint32_t *)(uintptr_t)(base + reg);
    return *addr;
}

static inline void lapic_write(uint32_t reg, uint32_t val) {
    volatile uint8_t *base = ensure_lapic_mmio();
    if (!base) {
        return;
    }
    volatile uint32_t *addr = (volatile uint32_t *)(uintptr_t)(base + reg);
    *addr = val;
}

static uint32_t read_current_lapic_id(void) {
    if (g_lapic_mmio) {
        return lapic_read(LAPIC_REG_ID) >> 24;
    }
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(1U));
    return ebx >> 24;
}

// get the mount of cpus present
// i should make this a syscall and userland function
uint32_t smp_cpu_count(void) {
    return g_cpu_count;
}

uint32_t smp_current_cpu_index(void) {
    uint32_t id = read_current_lapic_id();
    for (uint32_t i = 0; i < g_cpu_count; i++) {
        if (g_cpus[i].lapic_id == id) {
            return i;
        }
    }
    return g_bsp_cpu_index;
}

// what core are we on
cpu_local_t *smp_current_cpu(void) {
    return &g_cpus[smp_current_cpu_index()];
}

void smp_send_ipi(uint32_t target_lapic_id, uint8_t vector) {
    ensure_lapic_mmio();
    while ((lapic_read(LAPIC_REG_ICR_LO) & ICR_STATUS_PENDING) != 0) {
        cpu_relax();
    }
    lapic_write(LAPIC_REG_ICR_HI, target_lapic_id << 24);
    lapic_write(LAPIC_REG_ICR_LO,
                ICR_DELIVERY_FIXED |
                ICR_DEST_PHYSICAL |
                ICR_LEVEL_ASSERT |
                ICR_TRIG_EDGE |
                (uint32_t)vector);
}

static void ap_entry(smp_info_t *info) {
    cpu_local_t *self = (cpu_local_t *)(uintptr_t)info->extra_argument;

    if (self) {
        __atomic_store_n(&self->online, 1U, __ATOMIC_RELEASE);
    }

    spin_lock(&g_log_lock);
    printf("[SMP] CPU %u (LAPIC %u) online\n",
           self ? self->cpu_index : 0U,
           info->lapic_id);
    spin_unlock(&g_log_lock);

    cpu_halt_forever();
}

// start multicore
void init_smp(void) {
    if (g_smp_initialized) {
        return;
    }
    g_smp_initialized = true;

    ensure_lapic_mmio();

    smp_resp_t *resp = g_smp_request.response;

    if (!resp || resp->cpu_count == 0 || !resp->cpus) {
        g_cpu_count = 1;
        g_cpus[0].cpu_index = 0;
        g_cpus[0].lapic_id = read_current_lapic_id();
        g_cpus[0].is_bsp = 1;
        g_cpus[0].online = 1;
        g_cpus[0].ticks = 0;
        g_cpus[0].stack_top = NULL;
        printf("[SMP] Single-core fallback\n");
        return;
    }

    uint64_t total = resp->cpu_count;
    if (total > MAX_CPUS) {
        total = MAX_CPUS;
    }
    g_cpu_count = (uint32_t)total;

    for (uint32_t i = 0; i < g_cpu_count; i++) {
        smp_info_t *info = resp->cpus[i];
        uint8_t is_bsp = (info->lapic_id == resp->bsp_lapic_id) ? 1U : 0U;
        if (is_bsp) {
            g_bsp_cpu_index = i;
        }
        g_cpus[i].cpu_index = i;
        g_cpus[i].lapic_id = info->lapic_id;
        g_cpus[i].is_bsp = is_bsp;
        g_cpus[i].online = is_bsp;
        g_cpus[i].ticks = 0;
        g_cpus[i].stack_top = NULL;
        info->extra_argument = (uint64_t)(uintptr_t)&g_cpus[i];
    }

    for (uint32_t i = 0; i < g_cpu_count; i++) {
        smp_info_t *info = resp->cpus[i];
        if (info->lapic_id == resp->bsp_lapic_id) {
            continue;
        }

        __atomic_store_n(&info->goto_address, ap_entry, __ATOMIC_RELEASE);

        while (__atomic_load_n(&g_cpus[i].online, __ATOMIC_ACQUIRE) == 0U) {
            cpu_relax();
        }
    }

    printf("[SMP] %u CPU(s) online (BSP LAPIC %u)\n",
           g_cpu_count, resp->bsp_lapic_id);
}
