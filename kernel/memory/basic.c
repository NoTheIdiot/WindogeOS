#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <limine.h>
#include <io.h>
#include <bool.h>

extern volatile struct limine_memmap_request memmap_request;
extern volatile struct limine_hhdm_request hhdm_request;

typedef struct free_page_node {
    struct free_page_node *next;
} free_page_node_t;

free_page_node_t *free_head = NULL;
uintptr_t hhdm_offset = 0;
uintptr_t kernel_pml4_phys = 0;
uintptr_t current_pml4_phys = 0;

static inline uintptr_t get_cr3(void) {
    uintptr_t cr3 = 0;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    return cr3 & PAGE_ADDRESS_MASK;
}

static inline void set_cr3(uintptr_t pml4_phys) {
    if (!pml4_phys) return;
    uintptr_t aligned = pml4_phys & PAGE_ADDRESS_MASK;
    current_pml4_phys = aligned;
    __asm__ volatile("mov %0, %%cr3" : : "r"(aligned) : "memory");
}

static inline void *phys_to_virt(uintptr_t phys) {
    return (void *)((phys & PAGE_ADDRESS_MASK) + hhdm_offset);
}

void zero_page_4k(void *virt_addr) {
    if (!virt_addr) return;
    uint64_t *p = (uint64_t *)virt_addr;
    for (size_t i = 0; i < 512; i++) {
        p[i] = 0;
    }
}

uint64_t virt_to_phys(void *virt_addr) {
    uint64_t vaddr = (uint64_t)virt_addr;

    if (hhdm_offset != 0 && vaddr >= hhdm_offset && vaddr < 0xFFFFFFFF80000000ULL) {
        return vaddr - hhdm_offset;
    }

    uint64_t pml4_idx = (vaddr >> 39) & 0x1FF;
    uint64_t pdpt_idx = (vaddr >> 30) & 0x1FF;
    uint64_t pd_idx   = (vaddr >> 21) & 0x1FF;
    uint64_t pt_idx   = (vaddr >> 12) & 0x1FF;
    uint64_t page_off = vaddr & 0xFFF;

    uint64_t *pml4 = (uint64_t *)phys_to_virt(read_cr3() & 0x000FFFFFFFFFF000ULL);
    if (!(pml4[pml4_idx] & 1)) return 0; // Not present

    uint64_t *pdpt = (uint64_t *)phys_to_virt(pml4[pml4_idx] & 0x000FFFFFFFFFF000ULL);
    if (!(pdpt[pdpt_idx] & 1)) return 0;
    if (pdpt[pdpt_idx] & (1ULL << 7)) { 
        return (pdpt[pdpt_idx] & 0x000FFFFFC0000000ULL) | (vaddr & 0x3FFFFFFFULL);
    }

    uint64_t *pd = (uint64_t *)phys_to_virt(pdpt[pdpt_idx] & 0x000FFFFFFFFFF000ULL);
    if (!(pd[pd_idx] & 1)) return 0;
    if (pd[pd_idx] & (1ULL << 7)) { 
        return (pd[pd_idx] & 0x000FFFFFFFE00000ULL) | (vaddr & 0x1FFFFFULL);
    }

    uint64_t *pt = (uint64_t *)phys_to_virt(pd[pd_idx] & 0x000FFFFFFFFFF000ULL);
    if (!(pt[pt_idx] & 1)) return 0;

    return (pt[pt_idx] & 0x000FFFFFFFFFF000ULL) | page_off;
}

static bool is_page_on_freelist(const free_page_node_t *target) {
    const free_page_node_t *cur = free_head;
    while (cur) {
        if (cur == target) return true;
        cur = cur->next;
    }
    return false;
}

void free_page(uintptr_t phys_addr) {
    if (!phys_addr || !hhdm_offset) return;

    uintptr_t aligned_phys = phys_addr & PAGE_ADDRESS_MASK;
    free_page_node_t *page = (free_page_node_t *)phys_to_virt(aligned_phys);

    /* Guard against accidental double-free of an already-queued frame */
    if (is_page_on_freelist(page)) {
        return;
    }

    page->next = free_head;
    free_head = page;
}

void reset_page_pool(void) {
    struct limine_memmap_response *memmap = memmap_request.response;
    if (!memmap || !hhdm_offset) return;

    free_head = NULL;
    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE) continue;

        uint64_t start = ALIGN_UP(entry->base, PAGE_SIZE);
        uint64_t end   = ALIGN_DOWN(entry->base + entry->length, PAGE_SIZE);
        for (uint64_t addr = start; addr < end; addr += PAGE_SIZE) {
            free_page((uintptr_t)addr);
        }
    }
}

static void free_user_table_level(uintptr_t table_phys, int level) {
    if (!table_phys || !hhdm_offset) return;

    uintptr_t aligned_table = table_phys & PAGE_ADDRESS_MASK;
    uint64_t *table = (uint64_t *)phys_to_virt(aligned_table);

    for (size_t i = 0; i < 512; i++) {
        uint64_t entry = table[i];
        if (!(entry & PAGE_PRESENT)) {
            continue;
        }

        uintptr_t child_phys = entry & PAGE_ADDRESS_MASK;

        if (level == 1) {
            if (child_phys != 0) {
                free_page(child_phys);
            }
        } else if (!(entry & PAGE_HUGE) && child_phys != 0) {
            free_user_table_level(child_phys, level - 1);
        }

        table[i] = 0;
    }

    free_page(aligned_table);
}

uintptr_t create_pml4(void) {
    if (!hhdm_offset || !kernel_pml4_phys) return 0;

    uintptr_t phys = alloc_page();
    if (!phys) return 0;

    uint64_t *new_pml4 = (uint64_t *)phys_to_virt(phys);
    uint64_t *kernel_pml4 = (uint64_t *)phys_to_virt(kernel_pml4_phys);

    zero_page_4k(new_pml4);

    /* Share higher-half kernel mappings (PML4 entries 256..511); keep lower half private */
    for (size_t i = 256; i < 512; i++) {
        new_pml4[i] = kernel_pml4[i];
    }

    return phys & PAGE_ADDRESS_MASK;
}

static uint64_t *get_next_level_for_pml4(
    uint64_t *table,
    size_t index,
    bool allocate,
    uint64_t flags)
{
    if (!table) return NULL;

    if (table[index] & PAGE_PRESENT) {
        if (table[index] & PAGE_HUGE) {
            return NULL;
        }

        if (allocate) {
            if ((flags & PAGE_USER) && !(table[index] & PAGE_USER)) {
                table[index] |= PAGE_USER;
            }
            if ((flags & PAGE_WRITABLE) && !(table[index] & PAGE_WRITABLE)) {
                table[index] |= PAGE_WRITABLE;
            }
        }

        uintptr_t next_phys = table[index] & PAGE_ADDRESS_MASK;
        return (uint64_t *)phys_to_virt(next_phys);
    }

    if (!allocate) {
        return NULL;
    }

    uintptr_t phys = alloc_page();
    if (!phys) {
        return NULL;
    }

    uintptr_t aligned_phys = phys & PAGE_ADDRESS_MASK;
    uint64_t *next = (uint64_t *)phys_to_virt(aligned_phys);
    zero_page_4k(next);

    table[index] = aligned_phys | PAGE_PRESENT | PAGE_WRITABLE | (flags & PAGE_USER);
    return next;
}

bool map_page_pml4(
    uintptr_t pml4_phys,
    uintptr_t virt_addr,
    uintptr_t phys_addr,
    uint64_t flags)
{
    if (!pml4_phys || !hhdm_offset) return false;

    uint64_t *pml4 = (uint64_t *)phys_to_virt(pml4_phys);

    size_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    size_t pdpt_idx = (virt_addr >> 30) & 0x1FF;
    size_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    size_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    uint64_t *pdpt = get_next_level_for_pml4(pml4, pml4_idx, true, flags);
    if (!pdpt) return false;

    uint64_t *pd = get_next_level_for_pml4(pdpt, pdpt_idx, true, flags);
    if (!pd) return false;

    uint64_t *pt = get_next_level_for_pml4(pd, pd_idx, true, flags);
    if (!pt) return false;

    pt[pt_idx] = (phys_addr & PAGE_ADDRESS_MASK) | flags | PAGE_PRESENT;

    if ((pml4_phys & PAGE_ADDRESS_MASK) == get_cr3()) {
        invlpg(virt_addr);
    }
    return true;
}

uintptr_t unmap_page_pml4(
    uintptr_t pml4_phys,
    uintptr_t virt_addr)
{
    if (!pml4_phys || !hhdm_offset) return 0;

    uint64_t *pml4 = (uint64_t *)phys_to_virt(pml4_phys);

    size_t pml4_idx = (virt_addr >> 39) & 0x1FF;
    size_t pdpt_idx = (virt_addr >> 30) & 0x1FF;
    size_t pd_idx   = (virt_addr >> 21) & 0x1FF;
    size_t pt_idx   = (virt_addr >> 12) & 0x1FF;

    uint64_t *pdpt = get_next_level_for_pml4(pml4, pml4_idx, false, 0);
    if (!pdpt) return 0;

    uint64_t *pd = get_next_level_for_pml4(pdpt, pdpt_idx, false, 0);
    if (!pd) return 0;

    uint64_t *pt = get_next_level_for_pml4(pd, pd_idx, false, 0);
    if (!pt) return 0;

    if (!(pt[pt_idx] & PAGE_PRESENT)) {
        return 0;
    }

    uintptr_t phys = pt[pt_idx] & PAGE_ADDRESS_MASK;
    pt[pt_idx] = 0;

    if ((pml4_phys & PAGE_ADDRESS_MASK) == get_cr3()) {
        invlpg(virt_addr);
    }
    return phys;
}

void destroy_pml4(uintptr_t pml4_phys) {
    if (!pml4_phys || !hhdm_offset) return;

    uintptr_t aligned_pml4 = pml4_phys & PAGE_ADDRESS_MASK;
    if (aligned_pml4 == (kernel_pml4_phys & PAGE_ADDRESS_MASK)) {
        return; /* Never destroy the kernel root PML4 */
    }

    /* If we are currently running on the PML4 being destroyed, switch to kernel PML4 first */
    if (get_cr3() == aligned_pml4) {
        set_cr3(kernel_pml4_phys);
    }

    uint64_t *pml4 = (uint64_t *)phys_to_virt(aligned_pml4);

    for (size_t i = 0; i < 256; i++) {
        if (!(pml4[i] & PAGE_PRESENT)) {
            continue;
        }

        uintptr_t pdpt = pml4[i] & PAGE_ADDRESS_MASK;
        free_user_table_level(pdpt, 3);
        pml4[i] = 0;
    }

    free_page(aligned_pml4);
}

void cleanup_pages(void) {
    uintptr_t active = get_cr3();
    uintptr_t k_pml4 = kernel_pml4_phys & PAGE_ADDRESS_MASK;

    if (active != 0 && active != k_pml4) {
        destroy_pml4(active);
    }
    if (k_pml4 != 0) {
        set_cr3(k_pml4);
    }
}

bool map_page(uintptr_t virt_addr, uintptr_t phys_addr, uint64_t flags) {
    uintptr_t target = current_pml4_phys ? current_pml4_phys : get_cr3();
    if (!target) target = kernel_pml4_phys;
    return map_page_pml4(target, virt_addr, phys_addr, flags);
}

uintptr_t unmap_page(uintptr_t virt_addr) {
    uintptr_t target = current_pml4_phys ? current_pml4_phys : get_cr3();
    if (!target) target = kernel_pml4_phys;
    return unmap_page_pml4(target, virt_addr);
}

void init_vmm(void) {
    kernel_pml4_phys = alloc_page();
    if (!kernel_pml4_phys) {
        halt();
    }

    uint64_t *new_pml4 = (uint64_t *)phys_to_virt(kernel_pml4_phys);
    uint64_t *old_pml4 = (uint64_t *)phys_to_virt(get_cr3());

    zero_page_4k(new_pml4);

    for (size_t i = 256; i < 512; i++) {
        new_pml4[i] = old_pml4[i];
    }

    set_cr3(kernel_pml4_phys);
}

void init_memory(void) {
    struct limine_memmap_response *memmap = memmap_request.response;
    struct limine_hhdm_response *hhdm = hhdm_request.response;

    if (!memmap || !hhdm) {
        halt();
    }

    hhdm_offset = hhdm->offset;

    for (uint64_t i = 0; i < memmap->entry_count; i++) {
        struct limine_memmap_entry *entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE) continue;

        uint64_t start = ALIGN_UP(entry->base, PAGE_SIZE);
        uint64_t end   = ALIGN_DOWN(entry->base + entry->length, PAGE_SIZE);
        for (uint64_t addr = start; addr < end; addr += PAGE_SIZE) {
            free_page((uintptr_t)addr);
        }
    }

    init_vmm();
}