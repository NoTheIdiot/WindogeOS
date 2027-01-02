#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <string.h>
#include <bool.h>
#include <io.h>
#include "scheduler.h"

// bunch of schedular functions that i do not know how they work until i check them
// which is never
extern void __attribute__((noreturn)) isr_resume_frame(void* frame);
extern void scheduler_snapshot(process_t **queue_out, process_t **current_out);
extern void scheduler_clear_for_direct_run(void);
extern void scheduler_restore(process_t *queue, process_t *current);

#define EI_MAG0     0
#define EI_MAG1     1
#define EI_MAG2     2
#define EI_MAG3     3
#define EI_CLASS    4
#define EI_DATA     5

#define ELFCLASS64  2
#define ELFDATA2LSB 1
#define ET_EXEC     2
#define EM_X86_64   0x3E

#define PT_LOAD     1
#define PF_X        0x1
#define PF_W        0x2
#define PF_R        0x4

#define PAGE_SIZE        4096ULL
#define PAGE_NX          (1ULL << 63)
#define USER_STACK_TOP   0x800000000000ULL
#define USER_STACK_PAGES 4
#define MAX_ELF_PAGES    1024
#define MAX_ARGC         64

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;     // x86_64
    uint32_t e_version;     // simply 1
    uint64_t e_entry;       // entry to the program
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phent_size;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) elf64_ehdr;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} __attribute__((packed)) elf64_phdr;

// safely add two 64-bit unsigned ints, returning non-zero if they wrap around
static int add_overflow_u64(uint64_t a, uint64_t b, uint64_t* out) {
    if (UINT64_MAX - a < b) {
        return 1;
    }
    *out = a + b;
    return 0;
}

// copy bytes from staged physical frames across page boundaries into dst
static void read_staged_bytes(const uint64_t* frames, size_t file_off, void* dst, size_t len) {
    uint8_t* out = (uint8_t*)dst;
    size_t copied = 0;

    while (copied < len) {
        size_t pos      = file_off + copied;
        size_t page_idx = pos / PAGE_SIZE;
        size_t page_off = pos % PAGE_SIZE;
        size_t chunk    = PAGE_SIZE - page_off;

        if (chunk > len - copied) {
            chunk = len - copied;
        }

        const uint8_t* page_ptr = (const uint8_t*)phys_to_virt(frames[page_idx]);
        for (size_t i = 0; i < chunk; i++) {
            out[copied + i] = page_ptr[page_off + i];
        }
        copied += chunk;
    }
}

// zero out and clear a list of physical frame entries before returning or reusing
static void cleanup_frames(uint64_t* frames, size_t num_pages) {
    for (size_t i = 0; i < num_pages; i++) {
        if (frames[i]) {
            page_zero((uint8_t*)phys_to_virt(frames[i]));
            frames[i] = 0;
        }
    }
}

static void unmap_scratch_pages(uintptr_t pml4, uintptr_t vbase, size_t num_pages) {
    for (size_t p = 0; p < num_pages; p++) {
        uintptr_t vaddr = vbase + (p * PAGE_SIZE);
        page_unmap_pml4(pml4, vaddr);
        __asm__ volatile ("invlpg (%0)" :: "r"(vaddr) : "memory");
    }
}

uint64_t load_and_verify(char* filename, size_t size, uintptr_t* pml4_out,
                         int* argc_inout, char** argv,
                         uint64_t* stack_out, uint64_t* argv_user_out) {
    sprintf("[elf] load_and_verify: file='%s' max_size=%zu\n", filename ? filename : "(null)", size);

    if (!filename || filename[0] == '\0') {
        sprintf("[elf] ERR: null or empty filename\n");
        printf("\033[91m[exe] verify: invalid filename\033[0m\n");
        return 0;
    }

    bool exists = fs.exists(filename);
    sprintf("[elf] fs.exists('%s') -> %d\n", filename, exists ? 1 : 0);
    if (!exists) {
        printf("\033[91m[exe] verify: invalid filename\033[0m\n");
        return 0;
    }

    if (size < sizeof(elf64_ehdr)) {
        sprintf("[elf] ERR: size (%zu) < sizeof(elf64_ehdr) (%zu)\n", size, sizeof(elf64_ehdr));
        printf("\033[91m[exe] verify: file too small\033[0m\n");
        return 0;
    }

    // allocate and zero the first staging page so we can read and inspect the ELF header
    uint64_t staged_frames[MAX_ELF_PAGES] = {0};
    staged_frames[0] = (uint64_t)page_allocate();
    if (!staged_frames[0]) {
        sprintf("[elf] ERR: page_allocate failed for page 0\n");
        return 0;
    }
    page_zero((uint8_t*)phys_to_virt(staged_frames[0]));

    size_t initial_read = (size < PAGE_SIZE) ? size : PAGE_SIZE;
    int actual_read = fs.read(filename, phys_to_virt(staged_frames[0]), initial_read);
    sprintf("[elf] initial fs.read('%s', %zu) -> %d\n", filename, initial_read, actual_read);

    if (actual_read < (int)sizeof(elf64_ehdr)) {
        sprintf("[elf] ERR: actual_read (%d) < ehdr (%zu)\n", actual_read, sizeof(elf64_ehdr));
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    const elf64_ehdr* ehdr = (const elf64_ehdr*)phys_to_virt(staged_frames[0]);
    sprintf("[elf] ident=%02x %c%c%c class=%u data=%u type=%u machine=0x%x entry=0x%llx phoff=0x%llx phent=%u phnum=%u\n",
            ehdr->e_ident[EI_MAG0],
            ehdr->e_ident[EI_MAG1],
            ehdr->e_ident[EI_MAG2],
            ehdr->e_ident[EI_MAG3],
            ehdr->e_ident[EI_CLASS],
            ehdr->e_ident[EI_DATA],
            ehdr->e_type,
            ehdr->e_machine,
            (unsigned long long)ehdr->e_entry,
            (unsigned long long)ehdr->e_phoff,
            ehdr->e_phent_size,
            ehdr->e_phnum);

    // start verifying the ELF header before actually loading anything
    if (ehdr->e_ident[EI_MAG0] != 0x7F ||
        ehdr->e_ident[EI_MAG1] != 'E'  ||
        ehdr->e_ident[EI_MAG2] != 'L'  ||
        ehdr->e_ident[EI_MAG3] != 'F') {
        sprintf("[elf] ERR: bad ELF magic\n");
        printf("\033[91m[exe] verify: not an ELF file\033[0m\n");
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    if (ehdr->e_ident[EI_CLASS] != ELFCLASS64 || ehdr->e_ident[EI_DATA] != ELFDATA2LSB) {
        sprintf("[elf] ERR: bad class/endianness (class=%u data=%u)\n",
                ehdr->e_ident[EI_CLASS], ehdr->e_ident[EI_DATA]);
        printf("\033[91m[exe] verify: unsupported ELF class or endianness\033[0m\n");
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    if (ehdr->e_type != ET_EXEC || ehdr->e_machine != EM_X86_64) {
        sprintf("[elf] ERR: bad type/machine (type=%u machine=0x%x)\n",
                ehdr->e_type, ehdr->e_machine);
        printf("\033[91m[exe] verify: unsupported ELF type or machine\033[0m\n");
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    if (ehdr->e_phent_size < sizeof(elf64_phdr) || ehdr->e_phnum == 0) {
        sprintf("[elf] ERR: bad phdr table (phent_size=%u < %zu or phnum=%u)\n",
                ehdr->e_phent_size, sizeof(elf64_phdr), ehdr->e_phnum);
        printf("\033[91m[exe] verify: invalid program header table\033[0m\n");
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    // make sure program header table offset and size don't overflow or exceed the buffer/file limit
    uint64_t ph_table_bytes = 0;
    uint64_t ph_end = 0;
    if (add_overflow_u64((uint64_t)ehdr->e_phnum * (uint64_t)ehdr->e_phent_size, 0, &ph_table_bytes) ||
        add_overflow_u64(ehdr->e_phoff, ph_table_bytes, &ph_end)) {
        sprintf("[elf] ERR: phdr offset overflow (phoff=%llu bytes=%llu)\n",
                (unsigned long long)ehdr->e_phoff, (unsigned long long)ph_table_bytes);
        printf("\033[91m[exe] verify: program header offset overflow\033[0m\n");
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    if (ph_end > size) {
        sprintf("[elf] ERR: ph_end (%llu) > size (%zu)\n",
                (unsigned long long)ph_end, size);
        printf("\033[91m[exe] verify: program headers exceed size\033[0m\n");
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    // track the highest file byte needed by headers or loadable file segments, clamped by `size`
    uint64_t required_file_size = ph_end;
    const uint8_t* first_page = (const uint8_t*)phys_to_virt(staged_frames[0]);

    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        elf64_phdr ph;
        size_t entry_off = (size_t)(ehdr->e_phoff + (uint64_t)i * ehdr->e_phent_size);
        if (entry_off + sizeof(elf64_phdr) <= (size_t)actual_read) {
            memcpy(&ph, first_page + entry_off, sizeof(elf64_phdr));
            sprintf("[elf] ph[%u]: type=%u flags=0x%x off=0x%llx vaddr=0x%llx filesz=%llu memsz=%llu\n",
                    i, ph.p_type, ph.p_flags,
                    (unsigned long long)ph.p_offset,
                    (unsigned long long)ph.p_vaddr,
                    (unsigned long long)ph.p_filesz,
                    (unsigned long long)ph.p_memsz);

            if (ph.p_type == PT_LOAD && ph.p_filesz > 0) {
                uint64_t seg_file_end = 0;
                if (add_overflow_u64(ph.p_offset, ph.p_filesz, &seg_file_end) || seg_file_end > size) {
                    sprintf("[elf] ERR: ph[%u] seg_file_end (%llu) > size (%zu)\n",
                            i, (unsigned long long)seg_file_end, size);
                    printf("\033[91m[exe] verify: segment exceeds size limit\033[0m\n");
                    cleanup_frames(staged_frames, 1);
                    return 0;
                }
                if (seg_file_end > required_file_size) {
                    required_file_size = seg_file_end;
                }
            }
        }
    }

    // calculate how many staging pages are needed for all required file bytes
    size_t num_pages = (size_t)((required_file_size + PAGE_SIZE - 1) / PAGE_SIZE);
    sprintf("[elf] required_file_size=%llu num_pages=%zu\n",
            (unsigned long long)required_file_size, num_pages);

    if (num_pages == 0 || num_pages > MAX_ELF_PAGES) {
        sprintf("[elf] ERR: invalid num_pages=%zu\n", num_pages);
        printf("\033[91m[exe] verify: invalid page count (%zu)\033[0m\n", num_pages);
        cleanup_frames(staged_frames, 1);
        return 0;
    }

    // allocate and zero the remaining staging pages
    for (size_t p = 1; p < num_pages; p++) {
        staged_frames[p] = (uint64_t)page_allocate();
        if (!staged_frames[p]) {
            sprintf("[elf] ERR: page_allocate failed at staging page %zu\n", p);
            cleanup_frames(staged_frames, p);
            return 0;
        }
        page_zero((uint8_t*)phys_to_virt(staged_frames[p]));
    }

    // if the needed file data spans more than 1 page, map all staging frames into a scratch range
    if (num_pages > 1) {
        uintptr_t scratch_vbase = 0xffffffff90000000ULL;
        uintptr_t cur_pml4 = get_cr3();
        for (size_t p = 0; p < num_pages; p++) {
            page_map_pml4(cur_pml4, scratch_vbase + p * PAGE_SIZE, staged_frames[p],
                          PAGE_PRESENT | PAGE_WRITABLE);
            __asm__ volatile ("invlpg (%0)" :: "r"(scratch_vbase + p * PAGE_SIZE) : "memory");
        }
        int total = fs.read(filename, (void*)scratch_vbase, (size_t)required_file_size);
        sprintf("[elf] full fs.read(%zu) -> %d\n", (size_t)required_file_size, total);
        unmap_scratch_pages(cur_pml4, scratch_vbase, num_pages);

        if (total < (int)required_file_size) {
            sprintf("[elf] ERR: short read total=%d < required=%llu\n",
                    total, (unsigned long long)required_file_size);
            cleanup_frames(staged_frames, num_pages);
            return 0;
        }
    }

    // Re-check all program headers across staged pages (in case phdrs extended past page 0)
    required_file_size = ph_end;
    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        uint64_t ph_offset = ehdr->e_phoff + ((uint64_t)i * ehdr->e_phent_size);
        elf64_phdr ph;
        read_staged_bytes(staged_frames, (size_t)ph_offset, &ph, sizeof(elf64_phdr));
        if (ph.p_type == PT_LOAD && ph.p_filesz > 0) {
            uint64_t seg_file_end = 0;
            if (add_overflow_u64(ph.p_offset, ph.p_filesz, &seg_file_end) || seg_file_end > size) {
                sprintf("[elf] ERR: ph[%u] exceeds size (%llu > %zu)\n",
                        i, (unsigned long long)seg_file_end, size);
                cleanup_frames(staged_frames, num_pages);
                return 0;
            }
            if (seg_file_end > required_file_size) {
                required_file_size = seg_file_end;
            }
        }
    }

    // create the child process page table once before mapping segments
    uintptr_t next_table = page_create_table();
    if (!next_table) {
        sprintf("[elf] ERR: page_create_table failed\n");
        cleanup_frames(staged_frames, num_pages);
        return 0;
    }

    ehdr = (const elf64_ehdr*)phys_to_virt(staged_frames[0]);
    uint64_t entry_point = ehdr->e_entry;

    // walk program headers and map each loadable segment into the child address space
    for (uint16_t i = 0; i < ehdr->e_phnum; i++) {
        uint64_t ph_offset = ehdr->e_phoff + ((uint64_t)i * ehdr->e_phent_size);
        elf64_phdr phdr;
        read_staged_bytes(staged_frames, (size_t)ph_offset, &phdr, sizeof(elf64_phdr));

        if (phdr.p_type != PT_LOAD || phdr.p_memsz == 0) {
            continue;
        }

        if (phdr.p_filesz > phdr.p_memsz) {
            sprintf("[elf] ERR: ph[%u] p_filesz (%llu) > p_memsz (%llu)\n",
                    i, (unsigned long long)phdr.p_filesz, (unsigned long long)phdr.p_memsz);
            printf("\033[91m[exe] load: p_filesz larger than p_memsz\033[0m\n");
            cleanup_frames(staged_frames, num_pages);
            return 0;
        }

        uint64_t seg_file_end = 0;
        if (phdr.p_filesz > 0) {
            if (add_overflow_u64(phdr.p_offset, phdr.p_filesz, &seg_file_end) ||
                seg_file_end > required_file_size ||
                seg_file_end > size) {
                sprintf("[elf] ERR: ph[%u] out of bounds end=%llu req=%llu size=%zu\n",
                        i, (unsigned long long)seg_file_end,
                        (unsigned long long)required_file_size, size);
                printf("\033[91m[exe] load: offset + filesz out of bounds (end=%llu, req=%llu, size=%zu)\033[0m\n",
                       (unsigned long long)seg_file_end,
                       (unsigned long long)required_file_size,
                       size);
                cleanup_frames(staged_frames, num_pages);
                return 0;
            }
        }

        uint64_t seg_mem_end = 0;
        if (add_overflow_u64(phdr.p_vaddr, phdr.p_memsz, &seg_mem_end)) {
            sprintf("[elf] ERR: ph[%u] vaddr overflow\n", i);
            printf("\033[91m[exe] load: virtual address overflow\033[0m\n");
            cleanup_frames(staged_frames, num_pages);
            return 0;
        }

        uint64_t virt_start = phdr.p_vaddr & ~(PAGE_SIZE - 1);
        uint64_t virt_end   = (seg_mem_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

        uint64_t page_flags = PAGE_PRESENT | PAGE_USER;
        if (phdr.p_flags & PF_W)    page_flags |= PAGE_WRITABLE;
        if (!(phdr.p_flags & PF_X)) page_flags |= PAGE_NX;

        for (uint64_t vaddr = virt_start; vaddr < virt_end; vaddr += PAGE_SIZE) {
            uint64_t frame = (uint64_t)page_allocate();
            if (!frame) {
                sprintf("[elf] ERR: page_allocate failed mapping vaddr=0x%llx\n",
                        (unsigned long long)vaddr);
                cleanup_frames(staged_frames, num_pages);
                return 0;
            }

            page_map_pml4(next_table, vaddr, frame, page_flags);

            uint8_t* dest = (uint8_t*)phys_to_virt(frame);
            page_zero(dest);

            if (phdr.p_filesz > 0) {
                uint64_t seg_start = phdr.p_vaddr;
                uint64_t seg_end   = phdr.p_vaddr + phdr.p_filesz;

                uint64_t copy_start = (vaddr > seg_start) ? vaddr : seg_start;
                uint64_t copy_end   = (vaddr + PAGE_SIZE < seg_end) ? (vaddr + PAGE_SIZE) : seg_end;

                if (copy_start < copy_end) {
                    size_t page_off = (size_t)(copy_start - vaddr);
                    size_t file_off = (size_t)(phdr.p_offset + (copy_start - seg_start));
                    size_t len      = (size_t)(copy_end - copy_start);

                    read_staged_bytes(staged_frames, file_off, dest + page_off, len);
                }
            }
        }
    }

    cleanup_frames(staged_frames, num_pages);

    // allocate and map the user stack (16KB)
    uint64_t stack_flags = PAGE_PRESENT | PAGE_USER | PAGE_WRITABLE | PAGE_NX;
    uint64_t stack_frames[USER_STACK_PAGES] = {0};

    for (size_t p = 0; p < USER_STACK_PAGES; p++) {
        uint64_t vaddr = USER_STACK_TOP - ((USER_STACK_PAGES - p) * PAGE_SIZE);
        uint64_t frame = (uint64_t)page_allocate();
        if (!frame) {
            sprintf("[elf] ERR: page_allocate failed for stack page %zu\n", p);
            cleanup_frames(stack_frames, p);
            return 0;
        }

        stack_frames[p] = frame;
        page_map_pml4(next_table, vaddr, frame, stack_flags);
        page_zero((uint8_t*)phys_to_virt(frame));
    }

    // pack argv strings and pointer array onto the top page of the user stack
    uint64_t top_stack_frame = stack_frames[USER_STACK_PAGES - 1];
    uint64_t top_page_vaddr  = USER_STACK_TOP - PAGE_SIZE;
    uint8_t* stack_page      = (uint8_t*)phys_to_virt(top_stack_frame);
    size_t sp_off            = PAGE_SIZE;

    int safe_argc = (argc_inout) ? *argc_inout : 0;
    if (safe_argc < 0) safe_argc = 0;
    if (safe_argc > MAX_ARGC) safe_argc = MAX_ARGC;
    if (argc_inout) *argc_inout = safe_argc;

    uint64_t user_arg_ptrs[MAX_ARGC] = {0};

    for (int i = safe_argc - 1; i >= 0; i--) {
        const char* src = (argv && argv[i]) ? argv[i] : "";
        size_t len = strlen(src) + 1;

        if (sp_off < len + 512) {
            sprintf("[elf] ERR: argv string overflow at i=%d\n", i);
            cleanup_frames(stack_frames, USER_STACK_PAGES);
            return 0;
        }
        sp_off -= len;
        memcpy(stack_page + sp_off, src, len);
        user_arg_ptrs[i] = top_page_vaddr + sp_off;
    }

    // align to 8 bytes and push NULL terminator plus user virtual pointers for argv[0..argc-1]
    sp_off &= ~7ULL;
    if (sp_off < sizeof(uint64_t) * ((size_t)safe_argc + 1) + 32) {
        sprintf("[elf] ERR: argv pointer table overflow\n");
        cleanup_frames(stack_frames, USER_STACK_PAGES);
        return 0;
    }

    sp_off -= sizeof(uint64_t);
    *(uint64_t*)(stack_page + sp_off) = 0;

    for (int i = safe_argc - 1; i >= 0; i--) {
        sp_off -= sizeof(uint64_t);
        *(uint64_t*)(stack_page + sp_off) = user_arg_ptrs[i];
    }

    uint64_t argv_user = (safe_argc > 0) ? (top_page_vaddr + sp_off) : 0;

    // System V x86-64 ABI: align to 16 bytes, then push a dummy 0 return address
    // so _start enters with RSP % 16 == 8 (matching a standard `call` entry)
    sp_off &= ~15ULL;
    sp_off -= sizeof(uint64_t);
    *(uint64_t*)(stack_page + sp_off) = 0;

    if (pml4_out)      *pml4_out      = next_table;
    if (stack_out)     *stack_out     = top_page_vaddr + sp_off;
    if (argv_user_out) *argv_user_out = argv_user;

    sprintf("[elf] OK: entry=0x%llx pml4=0x%llx rsp=0x%llx argc=%d\n",
            (unsigned long long)entry_point,
            (unsigned long long)next_table,
            (unsigned long long)(top_page_vaddr + sp_off),
            safe_argc);

    return entry_point;
}

extern void to_userland_ring3_args(uint64_t entry, uint64_t stack_top, uint64_t argc, uint64_t argv_user);

int run(char* filename, size_t size, int argc, char** argv) {
    sprintf("[elf] run('%s', size=%zu, argc=%d)\n", filename ? filename : "(null)", size, argc);

    uintptr_t child_pml4 = 0;
    uint64_t user_rsp    = 0;
    uint64_t argv_user   = 0;
    int safe_argc        = argc;

    uint64_t entry = load_and_verify(filename, size, &child_pml4, &safe_argc, argv, &user_rsp, &argv_user);
    if (!entry || !child_pml4) {
        sprintf("[elf] run aborted: entry=0x%llx pml4=0x%llx\n",
                (unsigned long long)entry, (unsigned long long)child_pml4);
        printf("\033[91m[exe] failed to load %s\033[0m\n", filename ? filename : "(null)");
        return -1;
    }

    uintptr_t prev_pml4 = get_cr3();
    sprintf("[elf] switching CR3 0x%llx -> 0x%llx and jumping to entry=0x%llx\n",
            (unsigned long long)prev_pml4,
            (unsigned long long)child_pml4,
            (unsigned long long)entry);

    process_t* old_queue = NULL;
    process_t* old_current = NULL;
    scheduler_snapshot(&old_queue, &old_current);
    scheduler_clear_for_direct_run();

    process_t* task = scheduler_add(child_pml4, entry, user_rsp,
                                    (uint64_t)safe_argc, argv_user);
    if (!task) {
        set_cr3(prev_pml4);
        scheduler_restore(old_queue, old_current);
        return -1;
    }
    current_proc = task;
    set_cr3(child_pml4);
    to_userland_ring3_args(entry, user_rsp, (uint64_t)safe_argc, argv_user);
    set_cr3(prev_pml4);
    scheduler_restore(old_queue, old_current);
    sprintf("[elf] returned from direct run, restored CR3=0x%llx\n", (unsigned long long)prev_pml4);
    return 0;
}

int create_task(char* filename, size_t size, int argc, char** argv) {
    uintptr_t child_pml4 = 0;
    uint64_t user_rsp = 0;
    uint64_t argv_user = 0;
    int safe_argc = argc;

    uint64_t entry = load_and_verify(filename, size, &child_pml4, &safe_argc,
                                     argv, &user_rsp, &argv_user);
    if (!entry || !child_pml4) return -1;

    process_t* task = scheduler_add(child_pml4, entry, user_rsp,
                                    (uint64_t)safe_argc, argv_user);
    if (!task) return -1;
    if (!current_proc) {
        current_proc = task;
    }
    sprintf("[elf] created background task pid=%d\n", task->pid);
    return task->pid;
}
