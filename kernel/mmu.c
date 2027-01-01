#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <limine.h>
#include <dogeio.h>

#define ASSERT(COND) do { \
    if (!(COND)) { \
        sprintf("\033[91m[ASSERT FAIL]\033[0m %s:%d: %s\n", __FILE__, __LINE__, #COND); \
        __asm__ volatile("cli"); \
        for (;;) { __asm__ volatile("hlt"); } \
    } \
} while (0)

#ifndef ALIGN_UP
#define ALIGN_UP(x, align)   (((x) + ((align) - 1)) & ~((align) - 1))
#endif
#ifndef ALIGN_DOWN
#define ALIGN_DOWN(x, align) ((x) & ~((align) - 1))
#endif

extern volatile struct limine_hhdm_request hhdm_request;
extern volatile struct limine_memmap_request memmap_request;

typedef struct free_node {
    struct free_node *next;
} free_t;

static free_t *free_head = NULL;
uintptr_t hhdm_offset = 0;
uintptr_t kernel_pml4_phys = 0;
uintptr_t current_pml4_phys = 0;
static bool pmm_initialized = false;

// check if the hhdm even exists
static inline uint64_t active_hhdm(void) {
    if (hhdm_offset) return hhdm_offset;
    if (hhdm_request.response) return hhdm_request.response->offset;
    return 0;
}

static void mem_zero(void *dst, size_t n) {
    uint8_t *p = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) {
        p[i] = 0;
    }
}

static void mem_copy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) {
        d[i] = s[i];
    }
}

uintptr_t get_cr3(void) {
    uintptr_t cr3 = 0;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    return cr3 & PAGE_ADDRESS_MASK;
}

void set_cr3(uintptr_t pml4_phys) {
    if (!pml4_phys) {
        sprintf("\033[91m[VMM]\033[0m set_cr3 called with NULL pml4_phys\n");
        return;
    }
    uintptr_t aligned = pml4_phys & PAGE_ADDRESS_MASK;
    current_pml4_phys = aligned;
    __asm__ volatile("mov %0, %%cr3" : : "r"(aligned) : "memory");
}

void *phys_to_virt(uintptr_t phys) {
    uint64_t hhdm = active_hhdm();
    return (void *)(uintptr_t)((phys & PAGE_ADDRESS_MASK) + hhdm);
}

void page_zero(uint8_t *virt) {
    if (!virt) return;
    mem_zero(virt, PAGE_SIZE);
}

// pop a page from the free page stack
uint64_t page_allocate(void) {
    uint64_t hhdm = active_hhdm();
    if (!hhdm) return 0;

    // is there a free node
    if (free_head) {
        free_t *node = free_head;
        free_head = node->next;
        node->next = NULL;

        uint64_t phys = ((uint64_t)(uintptr_t)node - hhdm) & PAGE_ADDRESS_MASK;
        page_zero((uint8_t *)(uintptr_t)(phys + hhdm));
        return phys;
    }

    // yep, page allocated
    if (pmm_initialized) return 0;

    // nope, use limine instead for now
    static bool warned = false;
    if (!warned) {
        sprintf("\033[93m[PMM]\033[0m not inited yet, using limine bump fallback\n");
        warned = true;
    }

    static size_t entry_idx = 0;
    static uint64_t offset = 0;

    struct limine_memmap_response *mmap = memmap_request.response;
    if (!mmap) return 0;

    while (entry_idx < mmap->entry_count) {
        struct limine_memmap_entry *e = mmap->entries[entry_idx];
        if (e && e->type == LIMINE_MEMMAP_USABLE) {
            if (e->base + offset < 0x100000ULL) {
                if (e->base + e->length <= 0x100000ULL) {
                    entry_idx++;
                    offset = 0;
                    continue;
                }
                offset = 0x100000ULL - e->base;
            }

            if (offset + PAGE_SIZE <= e->length) {
                uint64_t phys = e->base + offset;
                offset += PAGE_SIZE;
                page_zero((uint8_t *)(uintptr_t)(phys + hhdm));
                return phys;
            }
        }
        entry_idx++;
        offset = 0;
    }
    return 0;
}

void page_reset_pool(void) {
    struct limine_memmap_response *memmap = memmap_request.response;
    uint64_t hhdm = active_hhdm();
    if (!memmap || !hhdm) {
        sprintf("\033[91m[PMM]\033[0m missing memmap or hhdm\n");
        return;
    }
    hhdm_offset = hhdm;

    free_head = NULL;
    pmm_initialized = false;
    uint64_t total_pages = 0;

    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE) continue;

        uint64_t start = ALIGN_UP(entry->base, PAGE_SIZE);
        if (start < 0x100000ULL) start = 0x100000ULL;
        uint64_t end = ALIGN_DOWN(entry->base + entry->length, PAGE_SIZE);

        for (uint64_t addr = start; addr < end; addr += PAGE_SIZE) {
            free_t *page = (free_t *)phys_to_virt((uintptr_t)addr);
            page->next = free_head;
            free_head = page;
            total_pages++;
        }
    }
    pmm_initialized = true;
    sprintf("\033[32m[PMM]\033[0m page pool initialized with %llu usable 4K pages\n",
            (unsigned long long)total_pages);
}

static uint64_t *get_or_alloc_table(uint64_t *table, size_t idx, uint64_t parent_flags) {
    uint64_t hhdm = active_hhdm();
    if (!hhdm) return NULL;

    if ((table[idx] & PAGE_PRESENT) && (table[idx] & PAGE_HUGE)) {
        return NULL;
    }

    if (!(table[idx] & PAGE_PRESENT)) {
        uint64_t new_phys = page_allocate();
        if (!new_phys) return NULL;
        table[idx] = (new_phys & PAGE_ADDRESS_MASK) | PAGE_PRESENT | PAGE_WRITABLE | (parent_flags & PAGE_USER);
    } else if (parent_flags & PAGE_USER) {
        table[idx] |= PAGE_USER;
    }

    return (uint64_t *)(uintptr_t)((table[idx] & PAGE_ADDRESS_MASK) + hhdm);
}

// map a page on a set pml4 (page table)
bool page_map_pml4(uintptr_t pml4_phys, uintptr_t virt, uintptr_t phys, uint64_t flags) {
    uint64_t hhdm = active_hhdm();
    if (!pml4_phys || !hhdm) return false;

    uint64_t *pml4 = (uint64_t *)(uintptr_t)((pml4_phys & PAGE_ADDRESS_MASK) + hhdm);

    size_t i4 = (virt >> 39) & 0x1FF;
    size_t i3 = (virt >> 30) & 0x1FF;
    size_t i2 = (virt >> 21) & 0x1FF;
    size_t i1 = (virt >> 12) & 0x1FF;

    uint64_t *pdpt = get_or_alloc_table(pml4, i4, flags);
    if (!pdpt) return false;
    uint64_t *pd = get_or_alloc_table(pdpt, i3, flags);
    if (!pd) return false;
    uint64_t *pt = get_or_alloc_table(pd, i2, flags);
    if (!pt) return false;

    pt[i1] = (phys & PAGE_ADDRESS_MASK) | (flags & ~PAGE_ADDRESS_MASK) | PAGE_PRESENT;

    uintptr_t active_cr3 = get_cr3();
    if ((pml4_phys & PAGE_ADDRESS_MASK) == active_cr3) {
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    }
    return true;
}

// map a page in the current pml4
bool page_map(uintptr_t virt, uintptr_t phys, uint64_t flags) {
    uintptr_t target = kernel_pml4_phys ? kernel_pml4_phys : get_cr3();
    return page_map_pml4(target, virt, phys, flags);
}

// map a mmio page 
void *page_map_mmio(uint64_t phys_addr, size_t size) {
    uint64_t hhdm = active_hhdm();
    if (!hhdm || size == 0) return NULL;

    // get the target pml4, start and end into 4096 blocks
    uintptr_t target_pml4 = kernel_pml4_phys ? kernel_pml4_phys : get_cr3();
    uint64_t start = ALIGN_DOWN(phys_addr, PAGE_SIZE);
    uint64_t end = ALIGN_UP(phys_addr + size, PAGE_SIZE);

    // map them until you are done
    for (uint64_t p = start; p < end; p += PAGE_SIZE) {
        uint64_t v = p + hhdm;
        if (!page_map_pml4(target_pml4, v, p, PAGE_PRESENT | PAGE_WRITABLE | PAGE_PWT | PAGE_PCD)) {
            return NULL;
        }
    }

    return (void *)(uintptr_t)(phys_addr + hhdm);
}

void init_vmm(void) {
    uintptr_t old_cr3 = get_cr3();
    kernel_pml4_phys = page_allocate();
    ASSERT(kernel_pml4_phys != 0);

    // reset pml4
    uint64_t *new_pml4 = (uint64_t *)phys_to_virt(kernel_pml4_phys);
    uint64_t *old_pml4 = (uint64_t *)phys_to_virt(old_cr3);

    page_zero((uint8_t *)new_pml4);
    mem_copy(&new_pml4[256], &old_pml4[256], 256 * sizeof(uint64_t));

    set_cr3(kernel_pml4_phys);
    sprintf("\033[92m[VMM]\033[0m New VMM active on PML4 phys=0x%llx\n",
            (unsigned long long)(kernel_pml4_phys & PAGE_ADDRESS_MASK));
}

// create a bew pml4 (page table)
uintptr_t page_create_table(void) {
    uintptr_t pml4_phys = page_allocate();
    if (!pml4_phys) return 0;

    uint64_t *new_pml4  = (uint64_t *)phys_to_virt(pml4_phys);
    uint64_t *kern_pml4 = (uint64_t *)phys_to_virt(kernel_pml4_phys);

    mem_copy(&new_pml4[256], &kern_pml4[256], 256 * sizeof(uint64_t));
    // return the address of the new pml4
    return pml4_phys;
}

// init both pmm and vmm
void init_memory(void) {
    struct limine_memmap_response *memmap = memmap_request.response;
    struct limine_hhdm_response *hhdm = hhdm_request.response;

    // throw an error if memmap or hhdm doesnt exist
    ASSERT(memmap != NULL && hhdm != NULL);

    hhdm_offset = hhdm->offset;
    sprintf("\033[34m[VMM]\033[0m hhdm_offset=0x%llx\n", (unsigned long long)hhdm_offset);
    page_reset_pool();
    init_vmm();
}

bool page_unmap_pml4(uintptr_t pml4_phys, uintptr_t virt) {
    uint64_t hhdm = active_hhdm();
    if (!pml4_phys || !hhdm) return false;

    uint64_t *pml4 = (uint64_t *)(uintptr_t)((pml4_phys & PAGE_ADDRESS_MASK) + hhdm);

    size_t i4 = (virt >> 39) & 0x1FF;
    if (!(pml4[i4] & PAGE_PRESENT) || (pml4[i4] & PAGE_HUGE)) return false;

    uint64_t *pdpt = (uint64_t *)(uintptr_t)((pml4[i4] & PAGE_ADDRESS_MASK) + hhdm);
    size_t i3 = (virt >> 30) & 0x1FF;
    if (!(pdpt[i3] & PAGE_PRESENT) || (pdpt[i3] & PAGE_HUGE)) return false;

    uint64_t *pd = (uint64_t *)(uintptr_t)((pdpt[i3] & PAGE_ADDRESS_MASK) + hhdm);
    size_t i2 = (virt >> 21) & 0x1FF;
    if (!(pd[i2] & PAGE_PRESENT) || (pd[i2] & PAGE_HUGE)) return false;

    uint64_t *pt = (uint64_t *)(uintptr_t)((pd[i2] & PAGE_ADDRESS_MASK) + hhdm);
    size_t i1 = (virt >> 12) & 0x1FF;
    if (!(pt[i1] & PAGE_PRESENT)) return false;

    pt[i1] = 0;

    uintptr_t active_cr3 = get_cr3();
    if ((pml4_phys & PAGE_ADDRESS_MASK) == active_cr3) {
        __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory");
    }
    return true;
}

bool page_unmap(uintptr_t virt) {
    uintptr_t target = kernel_pml4_phys ? kernel_pml4_phys : get_cr3();
    return page_unmap_pml4(target, virt);
}
