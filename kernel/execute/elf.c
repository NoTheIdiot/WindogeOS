#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <bool.h>
#include <io.h>

extern void to_userland_ring3(uint64_t entry, uint64_t stack_top, int argc, uint64_t argv_user);

extern void apic_record_tick(void);
extern void gdt_set_kernel_stack(uint64_t stack_top);

extern void     irq0_timer_stub(void);
extern uint64_t elf_read_cr3(void);
extern void     elf_write_cr3(uint64_t phys_pml4);
extern void     elf_invlpg(uint64_t vaddr);
extern void     elf_cli(void);
extern void     elf_sti(void);
extern void     elf_hlt(void);
extern void     elf_trigger_timer_irq(void);

#define ELF_SCRATCH_VBASE    0xFFFF900000000000ULL
#define KSTACK_SCRATCH_VBASE 0xFFFFA00000000000ULL
#define MAX_ARGS             64
#define MAX_TASKS            64
#define MAX_VM_MAPS          64
#define MAX_VM_REGIONS       16
#define KERNEL_STACK_PAGES   4
#define DEFAULT_QUANTUM      5

#ifndef USER_ADDR_MAX
#define USER_ADDR_MAX        0x0000800000000000ULL
#endif

#define PF_ERR_P             (1ULL << 0)
#define PF_ERR_WR            (1ULL << 1)
#define PF_ERR_US            (1ULL << 2)
#define PF_ERR_RSVD          (1ULL << 3)
#define PF_ERR_ID            (1ULL << 4)

#ifndef PF_X
#define PF_X                 0x1
#endif
#ifndef PF_W
#define PF_W                 0x2
#endif
#ifndef PF_R
#define PF_R                 0x4
#endif

#define USER_CS_SEL          0x23ULL
#define USER_DS_SEL          0x1BULL
#define RFLAGS_IF            0x200ULL

typedef enum {
    TASK_UNUSED = 0,
    TASK_READY,
    TASK_RUNNING,
    TASK_ZOMBIE
} task_state_t;

typedef enum {
    VMA_NONE = 0,
    VMA_ELF_SEGMENT,
    VMA_STACK
} vma_kind_t;

typedef struct {
    bool          active;
    vma_kind_t    kind;
    uint64_t      start;
    uint64_t      end;
    uint32_t      elf_flags;
    uint64_t      vaddr_orig;
    uint64_t      file_offset;
    uint64_t      file_size;
    uint64_t      mem_size;
} vm_region_t;

typedef struct {
    bool           in_use;
    uint64_t       cr3;
    const uint8_t* elf_buf;
    size_t         elf_size;
    char           filename[128];
    bool           has_file;
    uint64_t       stack_bottom;
    uint64_t       stack_top;
    uint32_t       region_count;
    vm_region_t    regions[MAX_VM_REGIONS];
} proc_vm_map_t;

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;
} __attribute__((packed)) trap_frame_t;

typedef struct {
    uint32_t      pid;
    task_state_t  state;
    uint64_t      cr3;
    uint64_t      parent_cr3;
    uint64_t      rsp;
    uint64_t      kstack_base;
    uint64_t      kstack_top;
    uint32_t      quantum;
    uint64_t      ticks;
    elf_process_t proc;
} task_t;

static task_t g_tasks[MAX_TASKS];
static proc_vm_map_t g_vm_maps[MAX_VM_MAPS];
static int g_current_task = -1;
static uint32_t g_next_pid = 1;
static uint32_t g_kstack_slot = 0;
static uint64_t g_prev_cr3 = 0;

const char *elf_error_messages[] = {
    "ELF_OK",
    "ELF_INVALID_MAGIC",
    "ELF_UNSUPPORTED_CLASS",
    "ELF_UNSUPPORTED_DATA_ENCODING",
    "ELF_UNSUPPORTED_VERSION",
    "ELF_UNSUPPORTED_TYPE",
    "ELF_UNSUPPORTED_MACHINE",
    "ELF_INVALID_PROGRAM_HEADER_OFFSET",
    "ELF_INVALID_SECTION_HEADER_OFFSET",
    "ELF_INVALID_PROGRAM_HEADER_SIZE",
    "ELF_INVALID_SECTION_HEADER_SIZE",
    "ELF_INVALID_PROGRAM_HEADER_COUNT",
    "ELF_INVALID_SECTION_HEADER_COUNT",
    "ELF_INVALID_SECTION_NAME_STRING_TABLE_INDEX",
    "ELF_UNSUPPORTED_OSABI"
};

static void zero_mem(void* dst, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    for (size_t i = 0; i < n; i++) d[i] = 0;
}

static void copy_mem(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static size_t str_len(const char* s) {
    size_t len = 0;
    if (!s) return 0;
    while (s[len] != '\0') len++;
    return len;
}

static void copy_str_bounded(char* dst, const char* src, size_t cap) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static inline void flush_tlb_page(uint64_t vaddr) {
    elf_invlpg(vaddr);
}

static int add_overflow_u64(uint64_t a, uint64_t b, uint64_t* out) {
    if (UINT64_MAX - a < b) {
        return 1;
    }
    *out = a + b;
    return 0;
}

static uint64_t u64_max(uint64_t a, uint64_t b) {
    return (a > b) ? a : b;
}

static uint64_t u64_min(uint64_t a, uint64_t b) {
    return (a < b) ? a : b;
}

static proc_vm_map_t* vm_map_find(uint64_t cr3) {
    if (cr3 == 0) return NULL;
    for (int i = 0; i < MAX_VM_MAPS; i++) {
        if (g_vm_maps[i].in_use && g_vm_maps[i].cr3 == cr3) {
            return &g_vm_maps[i];
        }
    }
    return NULL;
}

static proc_vm_map_t* vm_map_alloc(uint64_t cr3) {
    proc_vm_map_t* existing = vm_map_find(cr3);
    if (existing) {
        zero_mem(existing, sizeof(proc_vm_map_t));
        existing->in_use = true;
        existing->cr3 = cr3;
        return existing;
    }
    for (int i = 0; i < MAX_VM_MAPS; i++) {
        if (!g_vm_maps[i].in_use) {
            zero_mem(&g_vm_maps[i], sizeof(proc_vm_map_t));
            g_vm_maps[i].in_use = true;
            g_vm_maps[i].cr3 = cr3;
            return &g_vm_maps[i];
        }
    }
    return NULL;
}

static void vm_map_release(uint64_t cr3) {
    proc_vm_map_t* map = vm_map_find(cr3);
    if (map) {
        zero_mem(map, sizeof(proc_vm_map_t));
    }
}

static int vm_map_add_region(proc_vm_map_t* map, const vm_region_t* reg) {
    if (!map || !reg || map->region_count >= MAX_VM_REGIONS) {
        return -1;
    }
    map->regions[map->region_count] = *reg;
    map->regions[map->region_count].active = true;
    map->region_count++;
    return 0;
}

static const vm_region_t* vm_map_lookup(const proc_vm_map_t* map, uint64_t vaddr) {
    if (!map) return NULL;
    for (uint32_t i = 0; i < map->region_count; i++) {
        const vm_region_t* r = &map->regions[i];
        if (r->active && vaddr >= r->start && vaddr < r->end) {
            return r;
        }
    }
    return NULL;
}

static uint64_t region_to_pte_flags(const vm_region_t* r) {
    uint64_t flags = PAGE_PRESENT | PAGE_USER;
    if (r->kind == VMA_STACK) {
        flags |= PAGE_WRITABLE | PTE_NX;
        return flags;
    }
    if (r->elf_flags & PF_W) {
        flags |= PAGE_WRITABLE;
    }
    if (!(r->elf_flags & PF_X)) {
        flags |= PTE_NX;
    }
    return flags;
}

static int populate_demand_page(proc_vm_map_t* map, const vm_region_t* r, uint64_t page_va) {
    uint64_t phys = alloc_page();
    if (!phys) {
        sprintf("\033[91m[PF ERR]\033[0m alloc_page failed for va=0x%llx\n",
                (unsigned long long)page_va);
        return -1;
    }

    uint64_t tmp_flags = PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
    if (!map_page((uintptr_t)page_va, (uintptr_t)phys, tmp_flags)) {
        sprintf("\033[91m[PF ERR]\033[0m map_page failed for va=0x%llx\n",
                (unsigned long long)page_va);
        free_page((uintptr_t)phys);
        return -1;
    }
    flush_tlb_page(page_va);

    zero_mem((void*)(uintptr_t)page_va, PAGE_SIZE);

    if (r->kind == VMA_ELF_SEGMENT && r->file_size > 0) {
        uint64_t seg_file_start = r->vaddr_orig;
        uint64_t seg_file_end   = r->vaddr_orig + r->file_size;
        uint64_t page_end       = page_va + PAGE_SIZE;

        uint64_t copy_start = u64_max(page_va, seg_file_start);
        uint64_t copy_end   = u64_min(page_end, seg_file_end);

        if (copy_end > copy_start) {
            uint64_t dst_off = copy_start - page_va;
            uint64_t src_off = r->file_offset + (copy_start - seg_file_start);
            size_t   nbytes  = (size_t)(copy_end - copy_start);

            if (map->elf_buf && (src_off + nbytes) <= map->elf_size) {
                copy_mem((void*)(uintptr_t)(page_va + dst_off),
                         map->elf_buf + src_off,
                         nbytes);
            } else if (map->has_file && fs_exists(map->filename)) {
                uint64_t scratch_phys = alloc_page();
                if (!scratch_phys) {
                    unmap_page((uintptr_t)page_va);
                    flush_tlb_page(page_va);
                    free_page((uintptr_t)phys);
                    return -1;
                }
                if (!map_page((uintptr_t)ELF_SCRATCH_VBASE, (uintptr_t)scratch_phys,
                              PAGE_PRESENT | PAGE_WRITABLE)) {
                    free_page((uintptr_t)scratch_phys);
                    unmap_page((uintptr_t)page_va);
                    flush_tlb_page(page_va);
                    free_page((uintptr_t)phys);
                    return -1;
                }
                flush_tlb_page(ELF_SCRATCH_VBASE);

                size_t total_needed = (size_t)(src_off + nbytes);
                size_t scratch_pages = ALIGN_UP(total_needed, PAGE_SIZE) / PAGE_SIZE;
                bool read_ok = true;

                if (scratch_pages == 1) {
                    if (fs_read_raw(map->filename, (uint8_t*)ELF_SCRATCH_VBASE, total_needed) < 0) {
                        read_ok = false;
                    } else {
                        copy_mem((void*)(uintptr_t)(page_va + dst_off),
                                 (const uint8_t*)ELF_SCRATCH_VBASE + src_off,
                                 nbytes);
                    }
                } else {
                    for (size_t p = 1; p < scratch_pages; p++) {
                        uint64_t sp = alloc_page();
                        uint64_t sva = ELF_SCRATCH_VBASE + (p * PAGE_SIZE);
                        if (!sp || !map_page((uintptr_t)sva, (uintptr_t)sp,
                                             PAGE_PRESENT | PAGE_WRITABLE)) {
                            if (sp) free_page((uintptr_t)sp);
                            for (size_t k = 1; k < p; k++) {
                                uintptr_t rp = unmap_page((uintptr_t)(ELF_SCRATCH_VBASE + k * PAGE_SIZE));
                                flush_tlb_page(ELF_SCRATCH_VBASE + k * PAGE_SIZE);
                                if (rp) free_page(rp);
                            }
                            read_ok = false;
                            break;
                        }
                        flush_tlb_page(sva);
                    }
                    if (read_ok) {
                        if (fs_read_raw(map->filename, (uint8_t*)ELF_SCRATCH_VBASE, total_needed) < 0) {
                            read_ok = false;
                        } else {
                            copy_mem((void*)(uintptr_t)(page_va + dst_off),
                                     (const uint8_t*)ELF_SCRATCH_VBASE + src_off,
                                     nbytes);
                        }
                        for (size_t p = 1; p < scratch_pages; p++) {
                            uint64_t sva = ELF_SCRATCH_VBASE + (p * PAGE_SIZE);
                            uintptr_t rp = unmap_page((uintptr_t)sva);
                            flush_tlb_page(sva);
                            if (rp) free_page(rp);
                        }
                    }
                }

                uintptr_t p0 = unmap_page((uintptr_t)ELF_SCRATCH_VBASE);
                flush_tlb_page(ELF_SCRATCH_VBASE);
                if (p0) free_page(p0);

                if (!read_ok) {
                    unmap_page((uintptr_t)page_va);
                    flush_tlb_page(page_va);
                    free_page((uintptr_t)phys);
                    return -1;
                }
            }
        }
    }

    uint64_t final_flags = region_to_pte_flags(r);
    if (final_flags != tmp_flags) {
        uintptr_t mapped_phys = unmap_page((uintptr_t)page_va);
        flush_tlb_page(page_va);
        if (!mapped_phys || !map_page((uintptr_t)page_va, mapped_phys, final_flags)) {
            if (mapped_phys) free_page(mapped_phys);
            return -1;
        }
        flush_tlb_page(page_va);
    }

    return 0;
}

int demand_page_fault_handler(uint64_t cr2, uint64_t err_code) {
    uint64_t active_cr3 = elf_read_cr3();
    proc_vm_map_t* map = vm_map_find(active_cr3);

    if (err_code & PF_ERR_RSVD) {
        sprintf("\033[91m[PF ERR]\033[0m reserved bit set cr2=0x%llx err=0x%llx cr3=0x%llx\n",
                (unsigned long long)cr2, (unsigned long long)err_code,
                (unsigned long long)active_cr3);
        return -1;
    }

    if (err_code & PF_ERR_P) {
        sprintf("\033[91m[PF ERR]\033[0m protection fault cr2=0x%llx err=0x%llx cr3=0x%llx\n",
                (unsigned long long)cr2, (unsigned long long)err_code,
                (unsigned long long)active_cr3);
        return -1;
    }

    if (!map || cr2 >= USER_ADDR_MAX) {
        sprintf("\033[91m[PF ERR]\033[0m unmapped/non-canonical address cr2=0x%llx cr3=0x%llx\n",
                (unsigned long long)cr2, (unsigned long long)active_cr3);
        return -1;
    }

    const vm_region_t* r = vm_map_lookup(map, cr2);
    if (!r) {
        sprintf("\033[91m[PF ERR]\033[0m no VMA for cr2=0x%llx err=0x%llx cr3=0x%llx\n",
                (unsigned long long)cr2, (unsigned long long)err_code,
                (unsigned long long)active_cr3);
        return -1;
    }

    if (r->kind == VMA_ELF_SEGMENT) {
        if ((err_code & PF_ERR_WR) && !(r->elf_flags & PF_W)) {
            sprintf("\033[91m[PF ERR]\033[0m write to read-only segment at cr2=0x%llx\n",
                    (unsigned long long)cr2);
            return -1;
        }
        if ((err_code & PF_ERR_ID) && !(r->elf_flags & PF_X)) {
            sprintf("\033[91m[PF ERR]\033[0m execute in non-executable segment at cr2=0x%llx\n",
                    (unsigned long long)cr2);
            return -1;
        }
    } else if (r->kind == VMA_STACK) {
        if (err_code & PF_ERR_ID) {
            sprintf("\033[91m[PF ERR]\033[0m instruction fetch on stack at cr2=0x%llx\n",
                    (unsigned long long)cr2);
            return -1;
        }
    }

    uint64_t page_va = ALIGN_DOWN(cr2, PAGE_SIZE);
    if (populate_demand_page(map, r, page_va) != 0) {
        return -1;
    }

    sprintf("\033[36m[DEMAND PF]\033[0m mapped va=0x%llx (vma=[0x%llx, 0x%llx) kind=%d) cr3=0x%llx\n",
            (unsigned long long)page_va,
            (unsigned long long)r->start,
            (unsigned long long)r->end,
            (int)r->kind,
            (unsigned long long)active_cr3);
    return 0;
}

static void unmap_range(uint64_t start, uint64_t end, const char* tag) {
    size_t freed_count = 0;
    for (uint64_t vaddr = start; vaddr < end; vaddr += PAGE_SIZE) {
        uintptr_t phys = unmap_page(vaddr);
        flush_tlb_page(vaddr);
        if (phys) {
            free_page(phys);
            freed_count++;
        }
    }
    sprintf("\033[34m[UNLOAD]\033[0m %s range [0x%llx, 0x%llx) freed=%llu pages in CR3=0x%llx\n",
            tag ? tag : "range",
            (unsigned long long)start,
            (unsigned long long)end,
            (unsigned long long)freed_count,
            (unsigned long long)elf_read_cr3());
}

void program_unload(elf_process_t* proc) {
    if (!proc) {
        sprintf("\033[33m[UNLOAD WARN]\033[0m program_unload called with NULL proc\n");
        return;
    }

    uint64_t caller_cr3 = elf_read_cr3();
    uint64_t proc_cr3 = proc->cr3 ? proc->cr3 : caller_cr3;
    uint64_t restore_cr3 = (proc->parent_cr3 != 0) ? proc->parent_cr3 :
                           ((g_prev_cr3 != 0 && g_prev_cr3 != proc_cr3) ? g_prev_cr3 : caller_cr3);

    sprintf("\033[34m[UNLOAD]\033[0m begin proc entry=0x%llx range=[0x%llx, 0x%llx) cr3=0x%llx restore_cr3=0x%llx\n",
            (unsigned long long)proc->entry,
            (unsigned long long)proc->min_vaddr,
            (unsigned long long)proc->max_vaddr,
            (unsigned long long)proc_cr3,
            (unsigned long long)restore_cr3);

    if (proc_cr3 != 0 && elf_read_cr3() != proc_cr3) {
        elf_write_cr3(proc_cr3);
    }

    if (proc->max_vaddr > proc->min_vaddr) {
        unmap_range(proc->min_vaddr, proc->max_vaddr, "segments");
    }

    if (proc->stack_top != 0) {
        uint64_t stack_bottom = USER_STACK_TOP - (USER_STACK_PAGES * PAGE_SIZE);
        unmap_range(stack_bottom, USER_STACK_TOP, "stack");
    }

    vm_map_release(proc_cr3);

    if (restore_cr3 != 0 && elf_read_cr3() != restore_cr3) {
        elf_write_cr3(restore_cr3);
    }

    if (proc->owns_pml4 && proc->cr3 != 0 && proc->cr3 != restore_cr3) {
        destroy_pml4((uintptr_t)proc->cr3);
        sprintf("\033[32m[UNLOAD OK]\033[0m destroyed PML4 phys=0x%llx\n",
                (unsigned long long)proc->cr3);
    }

    zero_mem(proc, sizeof(elf_process_t));
    sprintf("\033[32m[UNLOAD OK]\033[0m completed, active CR3=0x%llx\n",
            (unsigned long long)elf_read_cr3());
}

static int setup_user_stack_args_demand(proc_vm_map_t* map,
                                        const vm_region_t* stack_vma,
                                        uint64_t stack_bottom,
                                        uint64_t stack_top,
                                        int argc,
                                        char** argv,
                                        uint64_t* out_sp,
                                        uint64_t* out_argv) {
    if (argc < 0 || argc > MAX_ARGS) {
        return -1;
    }
    if (argc > 0 && !argv) {
        return -1;
    }

    uint64_t sp = stack_top;
    uint64_t arg_ptrs[MAX_ARGS + 1];
    zero_mem(arg_ptrs, sizeof(arg_ptrs));

    if (sp < stack_bottom + 16) {
        return -1;
    }
    sp -= 16;

    for (int i = argc - 1; i >= 0; i--) {
        const char* s = argv[i] ? argv[i] : "";
        size_t len = str_len(s) + 1;

        if (sp < stack_bottom + len) {
            return -1;
        }
        sp -= len;

        uint64_t first_p = ALIGN_DOWN(sp, PAGE_SIZE);
        uint64_t last_p  = ALIGN_DOWN(sp + len - 1, PAGE_SIZE);
        for (uint64_t p = first_p; p <= last_p; p += PAGE_SIZE) {
            if (populate_demand_page(map, stack_vma, p) != 0) {
                return -1;
            }
        }

        copy_mem((void*)(uintptr_t)sp, s, len);
        arg_ptrs[i] = sp;
        sprintf("\033[34m[ELF]\033[0m   argv[%d] -> 0x%llx \"%s\"\n", i, (unsigned long long)sp, s);
    }

    sp &= ~0x7ULL;

    size_t ptr_count = (size_t)argc + 1;
    size_t ptr_bytes = ptr_count * sizeof(uint64_t);

    size_t total_frame_bytes = ptr_bytes + sizeof(uint64_t);
    if (sp < stack_bottom + total_frame_bytes + 16) {
        return -1;
    }

    uint64_t candidate_sp = (sp - total_frame_bytes) & ~0xFULL;
    if (candidate_sp < stack_bottom) {
        return -1;
    }
    sp = candidate_sp;

    uint64_t first_p = ALIGN_DOWN(sp, PAGE_SIZE);
    uint64_t last_p  = ALIGN_DOWN(sp + total_frame_bytes - 1, PAGE_SIZE);
    for (uint64_t p = first_p; p <= last_p; p += PAGE_SIZE) {
        if (populate_demand_page(map, stack_vma, p) != 0) {
            return -1;
        }
    }

    uint64_t* frame = (uint64_t*)(uintptr_t)sp;
    frame[0] = (uint64_t)argc;
    for (int i = 0; i < argc; i++) {
        frame[1 + i] = arg_ptrs[i];
    }
    frame[1 + argc] = 0;

    *out_sp = sp;
    *out_argv = sp + sizeof(uint64_t);
    return 0;
}

status validate(const uint8_t* file_buf, size_t file_size, uint8_t* out) {
    if (!file_buf || file_size < sizeof(Elf64_Ehdr)) {
        return ELF_INVALID_MAGIC;
    }

    const Elf64_Ehdr* ehdr = (const Elf64_Ehdr*)file_buf;

    if (ehdr->e_ident[0] != magic[0] ||
        ehdr->e_ident[1] != magic[1] ||
        ehdr->e_ident[2] != magic[2] ||
        ehdr->e_ident[3] != magic[3]) {
        return ELF_INVALID_MAGIC;
    }

    if (ehdr->e_ident[4] != CLASS64)     return ELF_UNSUPPORTED_CLASS;
    if (ehdr->e_ident[5] != ELFDATA2LSB) return ELF_UNSUPPORTED_DATA_ENCODING;
    if (ehdr->e_ident[6] != EV_CURRENT)  return ELF_UNSUPPORTED_VERSION;

    uint8_t osabi = ehdr->e_ident[7];
    if (osabi != WINDOGE_MARK && osabi != 0x00 && osabi != 0x03) {
        return ELF_UNSUPPORTED_OSABI;
    }
    if (out) {
        *out = osabi;
    }

    if (ehdr->e_type != ET_EXEC)      return ELF_UNSUPPORTED_TYPE;
    if (ehdr->e_machine != EM_X86_64) return ELF_UNSUPPORTED_MACHINE;

    if (ehdr->e_phoff == 0 || ehdr->e_phoff >= file_size) {
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }
    if (ehdr->e_phentsize != sizeof(Elf64_Phdr)) {
        return ELF_INVALID_PROGRAM_HEADER_SIZE;
    }

    uint64_t ph_table_bytes = (uint64_t)ehdr->e_phnum * sizeof(Elf64_Phdr);
    uint64_t ph_table_end = 0;
    if (ehdr->e_phnum == 0 ||
        add_overflow_u64(ehdr->e_phoff, ph_table_bytes, &ph_table_end) ||
        ph_table_end > file_size) {
        return ELF_INVALID_PROGRAM_HEADER_COUNT;
    }

    if (ehdr->e_entry == 0 || ehdr->e_entry >= USER_ADDR_MAX) {
        return ELF_UNSUPPORTED_TYPE;
    }

    return ELF_OK;
}

static status program_load_internal(const char* filename,
                                    const uint8_t* file_buf,
                                    size_t file_size,
                                    int argc,
                                    char** argv,
                                    elf_process_t* out_proc,
                                    uint64_t* out_argv_user,
                                    bool fresh_pml4) {
    if (!out_proc) return ELF_INVALID_MAGIC;
    zero_mem(out_proc, sizeof(elf_process_t));

    status st = validate(file_buf, file_size, &out_proc->osabi);
    if (st != ELF_OK) {
        sprintf("\033[91m[ELF ERR]\033[0m validate failed: %s\n", elf_error_messages[st]);
        return st;
    }

    uint64_t old_cr3 = elf_read_cr3();
    out_proc->parent_cr3 = old_cr3;

    uintptr_t new_pml4 = create_pml4();
    if (!new_pml4) {
        sprintf("\033[91m[ELF ERR]\033[0m create_pml4 failed\n");
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    out_proc->cr3 = (uint64_t)new_pml4;
    out_proc->owns_pml4 = true;
    g_prev_cr3 = old_cr3;

    proc_vm_map_t* vm_map = vm_map_alloc((uint64_t)new_pml4);
    if (!vm_map) {
        sprintf("\033[91m[ELF ERR]\033[0m vm_map_alloc failed\n");
        destroy_pml4(new_pml4);
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    vm_map->elf_buf = file_buf;
    vm_map->elf_size = file_size;
    if (filename && filename[0] != '\0') {
        copy_str_bounded(vm_map->filename, filename, sizeof(vm_map->filename));
        vm_map->has_file = true;
    }

    elf_write_cr3((uint64_t)new_pml4);
    sprintf("\033[34m[ELF]\033[0m demand-paging setup fresh_pml4=%d: CR3 0x%llx -> 0x%llx\n",
            fresh_pml4 ? 1 : 0,
            (unsigned long long)old_cr3,
            (unsigned long long)new_pml4);

    const Elf64_Ehdr* ehdr = (const Elf64_Ehdr*)file_buf;
    const Elf64_Phdr* phdrs = (const Elf64_Phdr*)(file_buf + ehdr->e_phoff);

    out_proc->entry = ehdr->e_entry;
    out_proc->min_vaddr = ~0ULL;
    out_proc->max_vaddr = 0;

    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        const Elf64_Phdr* phdr = &phdrs[i];

        if (phdr->p_type != PT_LOAD || phdr->p_memsz == 0) {
            continue;
        }

        uint64_t file_end = 0;
        uint64_t mem_end = 0;
        if (phdr->p_memsz < phdr->p_filesz ||
            add_overflow_u64(phdr->p_offset, phdr->p_filesz, &file_end) ||
            file_end > file_size ||
            add_overflow_u64(phdr->p_vaddr, phdr->p_memsz, &mem_end) ||
            mem_end >= USER_ADDR_MAX) {
            sprintf("\033[91m[ELF ERR]\033[0m seg[%u] bounds invalid\n", i);
            program_unload(out_proc);
            return ELF_INVALID_PROGRAM_HEADER_OFFSET;
        }

        uint64_t seg_start = ALIGN_DOWN(phdr->p_vaddr, PAGE_SIZE);
        uint64_t seg_end   = ALIGN_UP(mem_end, PAGE_SIZE);

        if (seg_start < out_proc->min_vaddr) out_proc->min_vaddr = seg_start;
        if (seg_end   > out_proc->max_vaddr) out_proc->max_vaddr = seg_end;

        vm_region_t reg;
        zero_mem(&reg, sizeof(reg));
        reg.kind        = VMA_ELF_SEGMENT;
        reg.start       = seg_start;
        reg.end         = seg_end;
        reg.elf_flags   = phdr->p_flags;
        reg.vaddr_orig  = phdr->p_vaddr;
        reg.file_offset = phdr->p_offset;
        reg.file_size   = phdr->p_filesz;
        reg.mem_size    = phdr->p_memsz;

        if (vm_map_add_region(vm_map, &reg) != 0) {
            sprintf("\033[91m[ELF ERR]\033[0m too many VM regions for seg[%u]\n", i);
            program_unload(out_proc);
            return ELF_INVALID_PROGRAM_HEADER_OFFSET;
        }

        sprintf("\033[34m[ELF]\033[0m demand seg[%u]: vaddr=0x%llx memsz=0x%llx vma=[0x%llx, 0x%llx) flags=0x%x (lazy)\n",
                i,
                (unsigned long long)phdr->p_vaddr,
                (unsigned long long)phdr->p_memsz,
                (unsigned long long)seg_start,
                (unsigned long long)seg_end,
                phdr->p_flags);
    }

    uint64_t stack_bottom = USER_STACK_TOP - (USER_STACK_PAGES * PAGE_SIZE);
    vm_region_t stack_reg;
    zero_mem(&stack_reg, sizeof(stack_reg));
    stack_reg.kind  = VMA_STACK;
    stack_reg.start = stack_bottom;
    stack_reg.end   = USER_STACK_TOP;

    if (vm_map_add_region(vm_map, &stack_reg) != 0) {
        sprintf("\033[91m[ELF ERR]\033[0m failed to register stack VMA\n");
        program_unload(out_proc);
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    const vm_region_t* stored_stack = &vm_map->regions[vm_map->region_count - 1];
    uint64_t adjusted_sp = USER_STACK_TOP;
    uint64_t user_argv_ptr = 0;

    if (setup_user_stack_args_demand(vm_map, stored_stack, stack_bottom, USER_STACK_TOP,
                                     argc, argv, &adjusted_sp, &user_argv_ptr) != 0) {
        sprintf("\033[91m[ELF ERR]\033[0m failed to place argc/argv on user stack\n");
        program_unload(out_proc);
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    out_proc->stack_top = adjusted_sp;
    if (out_argv_user) {
        *out_argv_user = user_argv_ptr;
    }

    sprintf("\033[32m[ELF OK]\033[0m Demand VMA ready: stack=[0x%llx, 0x%llx) sp=0x%llx cr3=0x%llx\n",
            (unsigned long long)stack_bottom,
            (unsigned long long)USER_STACK_TOP,
            (unsigned long long)adjusted_sp,
            (unsigned long long)out_proc->cr3);

    return ELF_OK;
}

status program_load(const uint8_t* file_buf,
                    size_t file_size,
                    int argc,
                    char** argv,
                    elf_process_t* out_proc,
                    uint64_t* out_argv_user) {
    return program_load_internal(NULL, file_buf, file_size, argc, argv,
                                 out_proc, out_argv_user, true);
}

static void free_scratch_buffer(uintptr_t vbase, size_t num_pages) {
    for (size_t i = 0; i < num_pages; i++) {
        uint64_t va = vbase + (i * PAGE_SIZE);
        uintptr_t phys = unmap_page((uintptr_t)va);
        flush_tlb_page(va);
        if (phys) {
            free_page(phys);
        }
    }
}

static status load_file_to_scratch(char* filename, size_t file_size, uint8_t** out_buf, size_t* out_pages) {
    if (!filename || file_size == 0) {
        sprintf("\033[91m[ELF ERR]\033[0m Invalid filename or zero file size\n");
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    if (!fs_exists(filename)) {
        sprintf("\033[91m[ELF ERR]\033[0m File not found: %s\n", filename);
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    size_t num_pages = ALIGN_UP(file_size, PAGE_SIZE) / PAGE_SIZE;

    for (size_t i = 0; i < num_pages; i++) {
        uint64_t phys = alloc_page();
        if (!phys) {
            sprintf("\033[91m[ELF ERR]\033[0m Out of physical pages for ELF buffer\n");
            free_scratch_buffer(ELF_SCRATCH_VBASE, i);
            return ELF_INVALID_PROGRAM_HEADER_OFFSET;
        }

        uint64_t va = ELF_SCRATCH_VBASE + (i * PAGE_SIZE);
        if (!map_page((uintptr_t)va, (uintptr_t)phys, PAGE_PRESENT | PAGE_WRITABLE)) {
            free_page((uintptr_t)phys);
            sprintf("\033[91m[ELF ERR]\033[0m Failed to map scratch page\n");
            free_scratch_buffer(ELF_SCRATCH_VBASE, i);
            return ELF_INVALID_PROGRAM_HEADER_OFFSET;
        }
        flush_tlb_page(va);
    }

    uint8_t* file_buf = (uint8_t*)ELF_SCRATCH_VBASE;
    if (fs_read_raw(filename, file_buf, file_size) < 0) {
        sprintf("\033[91m[ELF ERR]\033[0m Failed to read file: %s\n", filename);
        free_scratch_buffer(ELF_SCRATCH_VBASE, num_pages);
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    *out_buf = file_buf;
    *out_pages = num_pages;
    return ELF_OK;
}

static status spawn_internal(char* filename,
                             size_t file_size,
                             int argc,
                             char** argv,
                             elf_process_t* out_proc,
                             uint64_t* out_argv_user,
                             bool fresh_pml4) {
    if (!out_proc) {
        return ELF_INVALID_MAGIC;
    }

    uint8_t* file_buf = NULL;
    size_t num_pages = 0;
    status read_st = load_file_to_scratch(filename, file_size, &file_buf, &num_pages);
    if (read_st != ELF_OK) {
        return read_st;
    }

    status st = program_load_internal(filename, file_buf, file_size, argc, argv,
                                      out_proc, out_argv_user, fresh_pml4);

    proc_vm_map_t* map = vm_map_find(out_proc->cr3);
    if (map) {
        map->elf_buf = NULL;
    }
    free_scratch_buffer(ELF_SCRATCH_VBASE, num_pages);

    if (st != ELF_OK) {
        sprintf("\033[91m[ELF ERR]\033[0m Spawn failed for %s: %s\n", filename, elf_error_messages[st]);
        return st;
    }

    sprintf("\033[32m[ELF OK]\033[0m Spawned (demand) %s (entry=0x%llx, stack=0x%llx, cr3=0x%llx, argc=%d)\n",
            filename,
            (unsigned long long)out_proc->entry,
            (unsigned long long)out_proc->stack_top,
            (unsigned long long)out_proc->cr3,
            argc);

    return ELF_OK;
}

status spawn(char* filename,
             size_t file_size,
             int argc,
             char** argv,
             elf_process_t* out_proc,
             uint64_t* out_argv_user) {
    return spawn_internal(filename, file_size, argc, argv,
                          out_proc, out_argv_user, true);
}

static uint64_t alloc_task_kstack(uint64_t* out_base) {
    uint64_t slot = g_kstack_slot++;
    uint64_t base = KSTACK_SCRATCH_VBASE + (slot * KERNEL_STACK_PAGES * PAGE_SIZE);

    for (size_t i = 0; i < KERNEL_STACK_PAGES; i++) {
        uint64_t phys = alloc_page();
        if (!phys) {
            sprintf("\033[91m[SCHED ERR]\033[0m alloc_page failed for kstack page %llu\n",
                    (unsigned long long)i);
            for (size_t j = 0; j < i; j++) {
                uint64_t va = base + (j * PAGE_SIZE);
                uintptr_t p = unmap_page(va);
                flush_tlb_page(va);
                if (p) free_page(p);
            }
            return 0;
        }
        uint64_t va = base + (i * PAGE_SIZE);
        if (!map_page(va, phys, PAGE_PRESENT | PAGE_WRITABLE | PTE_NX)) {
            sprintf("\033[91m[SCHED ERR]\033[0m map_page failed for kstack at 0x%llx\n",
                    (unsigned long long)va);
            free_page(phys);
            for (size_t j = 0; j < i; j++) {
                uint64_t prev_va = base + (j * PAGE_SIZE);
                uintptr_t p = unmap_page(prev_va);
                flush_tlb_page(prev_va);
                if (p) free_page(p);
            }
            return 0;
        }
        zero_page_4k((void*)(uintptr_t)va);
        flush_tlb_page(va);
    }

    *out_base = base;
    return base + (KERNEL_STACK_PAGES * PAGE_SIZE);
}

static void free_task_kstack(uint64_t base) {
    if (!base) return;
    for (size_t i = 0; i < KERNEL_STACK_PAGES; i++) {
        uint64_t va = base + (i * PAGE_SIZE);
        uintptr_t phys = unmap_page(va);
        flush_tlb_page(va);
        if (phys) free_page(phys);
    }
}

static uint64_t build_user_trap_frame(uint64_t kstack_top,
                                      uint64_t entry,
                                      uint64_t user_sp,
                                      int argc,
                                      uint64_t argv_user) {
    uint64_t sp = kstack_top & ~0xFULL;
    sp -= sizeof(trap_frame_t);
    trap_frame_t* tf = (trap_frame_t*)(uintptr_t)sp;
    zero_mem(tf, sizeof(trap_frame_t));

    tf->rdi    = (uint64_t)argc;
    tf->rsi    = argv_user;
    tf->rip    = entry;
    tf->cs     = USER_CS_SEL;
    tf->rflags = RFLAGS_IF;
    tf->rsp    = user_sp & ~0xFULL;
    tf->ss     = USER_DS_SEL;
    return sp;
}

static void reap_zombies(void) {
    uint64_t active_cr3 = elf_read_cr3();
    for (int i = 0; i < MAX_TASKS; i++) {
        if (i == g_current_task) continue;
        if (g_tasks[i].state == TASK_ZOMBIE) {
            sprintf("\033[34m[SCHED]\033[0m reaping zombie slot=%d pid=%u cr3=0x%llx active_cr3=0x%llx\n",
                    i, g_tasks[i].pid,
                    (unsigned long long)g_tasks[i].cr3,
                    (unsigned long long)active_cr3);
            free_task_kstack(g_tasks[i].kstack_base);
            if (g_tasks[i].cr3 != 0 && g_tasks[i].cr3 != active_cr3) {
                vm_map_release(g_tasks[i].cr3);
                destroy_pml4((uintptr_t)g_tasks[i].cr3);
            } else if (g_tasks[i].cr3 == active_cr3) {
                sprintf("\033[33m[SCHED WARN]\033[0m skipping destroy_pml4 for active CR3=0x%llx\n",
                        (unsigned long long)active_cr3);
            }
            zero_mem(&g_tasks[i], sizeof(task_t));
            g_tasks[i].state = TASK_UNUSED;
        }
    }
}

void elf_sched_init(void) {
    zero_mem(g_tasks, sizeof(g_tasks));
    zero_mem(g_vm_maps, sizeof(g_vm_maps));
    g_tasks[0].pid = g_next_pid++;
    g_tasks[0].state = TASK_RUNNING;
    g_tasks[0].cr3 = elf_read_cr3();
    g_tasks[0].quantum = DEFAULT_QUANTUM;
    g_current_task = 0;
    sprintf("\033[32m[SCHED OK]\033[0m initialized task 0 (pid=%u, cr3=0x%llx)\n",
            g_tasks[0].pid, (unsigned long long)g_tasks[0].cr3);
}

uint64_t sched_on_timer_tick(uint64_t current_rsp) {
    apic_record_tick();

    if (g_current_task < 0) {
        sprintf("\033[33m[SCHED WARN]\033[0m timer tick before elf_sched_init\n");
        return current_rsp;
    }

    reap_zombies();

    task_t* curr = &g_tasks[g_current_task];
    curr->rsp = current_rsp;
    curr->ticks++;

    if (curr->state == TASK_RUNNING) {
        if (curr->quantum > 1) {
            curr->quantum--;
            return current_rsp;
        }
        curr->state = TASK_READY;
        curr->quantum = DEFAULT_QUANTUM;
    }

    int prev_idx = g_current_task;
    int next_idx = -1;
    for (int offset = 1; offset <= MAX_TASKS; offset++) {
        int idx = (g_current_task + offset) % MAX_TASKS;
        if (g_tasks[idx].state == TASK_READY) {
            next_idx = idx;
            break;
        }
    }

    if (next_idx < 0) {
        if (curr->state != TASK_ZOMBIE) {
            curr->state = TASK_RUNNING;
        } else {
            sprintf("\033[33m[SCHED WARN]\033[0m no TASK_READY found while curr slot=%d pid=%u is TASK_ZOMBIE\n",
                    prev_idx, curr->pid);
        }
        return current_rsp;
    }

    g_current_task = next_idx;
    task_t* next = &g_tasks[next_idx];
    next->state = TASK_RUNNING;
    next->quantum = DEFAULT_QUANTUM;

    trap_frame_t* next_tf = (trap_frame_t*)(uintptr_t)next->rsp;
    sprintf("\033[32m[SCHED]\033[0m switch slot %d (pid=%u, state=%d) -> slot %d (pid=%u) rip=0x%llx rsp=0x%llx cr3=0x%llx\n",
            prev_idx, g_tasks[prev_idx].pid, (int)g_tasks[prev_idx].state,
            next_idx, next->pid,
            (unsigned long long)next_tf->rip,
            (unsigned long long)next->rsp,
            (unsigned long long)next->cr3);

    if (next->kstack_top != 0) {
        gdt_set_kernel_stack(next->kstack_top);
    }
    if (next->cr3 != 0 && next->cr3 != elf_read_cr3()) {
        elf_write_cr3(next->cr3);
    }

    return next->rsp;
}

void sched_yield(void) {
    sprintf("\033[34m[SCHED]\033[0m yield from slot=%d\n", g_current_task);
    elf_cli();
    if (g_current_task >= 0) {
        g_tasks[g_current_task].quantum = 0;
    }
    elf_trigger_timer_irq();
}

void sched_exit(void) {
    if (g_current_task >= 0) {
        sprintf("\033[33m[SCHED]\033[0m task slot=%d pid=%u cr3=0x%llx entering TASK_ZOMBIE\n",
                g_current_task,
                g_tasks[g_current_task].pid,
                (unsigned long long)g_tasks[g_current_task].cr3);
    }
    elf_cli();
    if (g_current_task >= 0) {
        g_tasks[g_current_task].state = TASK_ZOMBIE;
    }
    elf_trigger_timer_irq();
    for (;;) {
        elf_hlt();
    }
}

int create(char* filename, size_t file_size, int argc, char** argv) {
    if (g_current_task < 0) {
        sprintf("\033[33m[SCHED WARN]\033[0m create() called before elf_sched_init(); initializing now\n");
        elf_sched_init();
    }

    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        if (g_tasks[i].state == TASK_UNUSED) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        sprintf("\033[91m[SCHED ERR]\033[0m task table full\n");
        return -1;
    }

    char* default_argv[1];
    if (argc == 0 && argv == NULL && filename != NULL) {
        default_argv[0] = filename;
        argc = 1;
        argv = default_argv;
    }

    task_t* t = &g_tasks[slot];
    zero_mem(t, sizeof(task_t));

    uint64_t caller_cr3 = elf_read_cr3();
    uint64_t user_argv_ptr = 0;

    status st = spawn_internal(filename, file_size, argc, argv,
                               &t->proc, &user_argv_ptr, true);

    uint64_t task_cr3 = t->proc.cr3;

    if (elf_read_cr3() != caller_cr3) {
        elf_write_cr3(caller_cr3);
    }

    if (st != ELF_OK || task_cr3 == 0) {
        sprintf("\033[91m[SCHED ERR]\033[0m spawn failed in create() for '%s': %s\n",
                filename ? filename : "<null>",
                st != ELF_OK ? elf_error_messages[st] : "missing PML4");
        vm_map_release(task_cr3);
        if (task_cr3 != 0 && task_cr3 != caller_cr3) {
            destroy_pml4((uintptr_t)task_cr3);
        }
        return -1;
    }

    uint64_t kbase = 0;
    uint64_t ktop = alloc_task_kstack(&kbase);
    if (!ktop) {
        sprintf("\033[91m[SCHED ERR]\033[0m alloc_task_kstack failed in create() for '%s'\n",
                filename ? filename : "<null>");
        elf_write_cr3(task_cr3);
        program_unload(&t->proc);
        if (elf_read_cr3() != caller_cr3) {
            elf_write_cr3(caller_cr3);
        }
        return -1;
    }

    t->pid = g_next_pid++;
    t->cr3 = task_cr3;
    t->parent_cr3 = caller_cr3;
    t->kstack_base = kbase;
    t->kstack_top = ktop;
    t->quantum = DEFAULT_QUANTUM;
    t->rsp = build_user_trap_frame(ktop,
                                   t->proc.entry,
                                   t->proc.stack_top & ~0xFULL,
                                   argc,
                                   user_argv_ptr);
    t->state = TASK_READY;

    sprintf("\033[32m[SCHED OK]\033[0m Created task slot=%d pid=%u (%s) cr3=0x%llx entry=0x%llx user_sp=0x%llx rsp0=0x%llx\n",
            slot,
            t->pid,
            filename,
            (unsigned long long)t->cr3,
            (unsigned long long)t->proc.entry,
            (unsigned long long)(t->proc.stack_top & ~0xFULL),
            (unsigned long long)t->kstack_top);

    return (int)t->pid;
}

int run(char* filename, size_t file_size, int argc, char** argv) {
    elf_process_t proc;
    uint64_t user_argv_ptr = 0;

    char* default_argv[1];
    if (argc == 0 && argv == NULL && filename != NULL) {
        default_argv[0] = filename;
        argc = 1;
        argv = default_argv;
    }

    status st = spawn(filename, file_size, argc, argv, &proc, &user_argv_ptr);
    if (st != ELF_OK) {
        return -1;
    }

    sprintf("\033[34m[ELF]\033[0m Running %s (entry=0x%llx, stack=0x%llx, argc=%d, argv=0x%llx, osabi=0x%x, cr3=0x%llx)\n",
            filename,
            (unsigned long long)proc.entry,
            (unsigned long long)proc.stack_top,
            argc,
            (unsigned long long)user_argv_ptr,
            proc.osabi,
            (unsigned long long)elf_read_cr3());

    to_userland_ring3(proc.entry, proc.stack_top & ~0xFULL, argc, user_argv_ptr);

    sprintf("\033[34m[ELF]\033[0m Returned from to_userland_ring3 for %s; unloading in CR3=0x%llx\n",
            filename,
            (unsigned long long)elf_read_cr3());
    program_unload(&proc);
    sprintf("\033[32m[ELF OK]\033[0m Process %s exited and unloaded\n", filename);
    return 0;
}