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
#define KERNEL_STACK_PAGES   4
#define DEFAULT_QUANTUM      5

#ifndef USER_ADDR_MAX
#define USER_ADDR_MAX        0x0000800000000000ULL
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

static int setup_user_stack_args(uint64_t stack_bottom,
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

static status program_load_internal(const uint8_t* file_buf,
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

    elf_write_cr3((uint64_t)new_pml4);
    sprintf("\033[34m[ELF]\033[0m fresh_pml4=%d: switched CR3 0x%llx -> 0x%llx\n",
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

        sprintf("\033[34m[ELF]\033[0m seg[%u]: vaddr=0x%llx memsz=0x%llx mapped=[0x%llx, 0x%llx) flags=0x%x\n",
                i,
                (unsigned long long)phdr->p_vaddr,
                (unsigned long long)phdr->p_memsz,
                (unsigned long long)seg_start,
                (unsigned long long)seg_end,
                phdr->p_flags);

        for (uint64_t vaddr = seg_start; vaddr < seg_end; vaddr += PAGE_SIZE) {
            uint64_t phys = alloc_page();
            if (!phys) {
                sprintf("\033[91m[ELF ERR]\033[0m alloc_page failed for segment at 0x%llx\n",
                        (unsigned long long)vaddr);
                program_unload(out_proc);
                return ELF_INVALID_PROGRAM_HEADER_OFFSET;
            }

            if (!map_page((uintptr_t)vaddr, (uintptr_t)phys, PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER)) {
                sprintf("\033[91m[ELF ERR]\033[0m map_page failed for segment at 0x%llx\n",
                        (unsigned long long)vaddr);
                free_page((uintptr_t)phys);
                program_unload(out_proc);
                return ELF_INVALID_PROGRAM_HEADER_OFFSET;
            }
            flush_tlb_page(vaddr);
        }

        zero_mem((void*)(uintptr_t)seg_start, (size_t)(seg_end - seg_start));

        if (phdr->p_filesz > 0) {
            copy_mem((void*)(uintptr_t)phdr->p_vaddr, file_buf + phdr->p_offset, (size_t)phdr->p_filesz);
        }

        uint64_t final_flags = PAGE_PRESENT | PAGE_USER;
        if (phdr->p_flags & PF_W)  final_flags |= PAGE_WRITABLE;
        if (!(phdr->p_flags & PF_X)) final_flags |= PTE_NX;

        for (uint64_t vaddr = seg_start; vaddr < seg_end; vaddr += PAGE_SIZE) {
            uintptr_t phys = unmap_page((uintptr_t)vaddr);
            flush_tlb_page(vaddr);
            if (!phys || !map_page((uintptr_t)vaddr, phys, final_flags)) {
                sprintf("\033[91m[ELF ERR]\033[0m remap failed for segment at 0x%llx\n",
                        (unsigned long long)vaddr);
                if (phys) free_page(phys);
                program_unload(out_proc);
                return ELF_INVALID_PROGRAM_HEADER_OFFSET;
            }
            flush_tlb_page(vaddr);
        }
    }

    uint64_t stack_bottom = USER_STACK_TOP - (USER_STACK_PAGES * PAGE_SIZE);

    for (uint64_t vaddr = stack_bottom; vaddr < USER_STACK_TOP; vaddr += PAGE_SIZE) {
        uint64_t phys = alloc_page();
        if (!phys) {
            sprintf("\033[91m[ELF ERR]\033[0m alloc_page failed for stack at 0x%llx\n",
                    (unsigned long long)vaddr);
            program_unload(out_proc);
            return ELF_INVALID_PROGRAM_HEADER_OFFSET;
        }

        if (!map_page((uintptr_t)vaddr, (uintptr_t)phys, PAGE_USER_FLAGS | PTE_NX)) {
            sprintf("\033[91m[ELF ERR]\033[0m map_page failed for stack at 0x%llx\n",
                    (unsigned long long)vaddr);
            free_page((uintptr_t)phys);
            program_unload(out_proc);
            return ELF_INVALID_PROGRAM_HEADER_OFFSET;
        }
        flush_tlb_page(vaddr);
    }

    zero_mem((void*)(uintptr_t)stack_bottom, USER_STACK_PAGES * PAGE_SIZE);

    uint64_t adjusted_sp = USER_STACK_TOP;
    uint64_t user_argv_ptr = 0;

    if (setup_user_stack_args(stack_bottom, USER_STACK_TOP, argc, argv,
                              &adjusted_sp, &user_argv_ptr) != 0) {
        sprintf("\033[91m[ELF ERR]\033[0m failed to place argc/argv on user stack\n");
        program_unload(out_proc);
        return ELF_INVALID_PROGRAM_HEADER_OFFSET;
    }

    out_proc->stack_top = adjusted_sp;
    if (out_argv_user) {
        *out_argv_user = user_argv_ptr;
    }

    sprintf("\033[32m[ELF OK]\033[0m Stack mapped: [0x%llx, 0x%llx) (%d pages), sp=0x%llx, cr3=0x%llx\n",
            (unsigned long long)stack_bottom,
            (unsigned long long)USER_STACK_TOP,
            USER_STACK_PAGES,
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
    return program_load_internal(file_buf, file_size, argc, argv,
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

    status st = program_load_internal(file_buf, file_size, argc, argv,
                                      out_proc, out_argv_user, fresh_pml4);
    free_scratch_buffer(ELF_SCRATCH_VBASE, num_pages);

    if (st != ELF_OK) {
        sprintf("\033[91m[ELF ERR]\033[0m Spawn failed for %s: %s\n", filename, elf_error_messages[st]);
        return st;
    }

    sprintf("\033[32m[ELF OK]\033[0m Spawned %s (entry=0x%llx, stack=0x%llx, cr3=0x%llx, argc=%d)\n",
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