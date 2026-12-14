#ifndef MEM_H
#define MEM_H

#include <stdint.h>
#include <stddef.h>
#include <bool.h>
#include "inter.h"
#include <dogeio.h>
#include <syscalls.h>

static inline uint64_t handle_mem(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case MEM_SBRK: {
            int64_t increment = (int64_t)regs->rsi;
            uint64_t old_brk = heap_pointer;

            if (increment == 0) {
                return old_brk;
            }

            if (increment < 0) {
                uint64_t dec = (uint64_t)(-(increment + 1)) + 1;
                if (heap_pointer < USER_START || dec > heap_pointer - USER_START) {
                    return ERR_INVAL;
                }
                heap_pointer -= dec;
                return old_brk;
            }

            uint64_t inc = (uint64_t)increment;
            if (inc > USER_LIMIT - heap_pointer) {
                return ERR_INVAL;
            }

            uint64_t new_brk = heap_pointer + inc;
            uint64_t page_start = ALIGN_DOWN(old_brk, PAGE_SIZE);
            uint64_t page_end = ALIGN_UP(new_brk, PAGE_SIZE);
            uint64_t flags = PAGE_USER_FLAGS | (cpu_supports_nx ? PAGE_NO_EXECUTE : 0);

            for (uint64_t va = page_start; va < page_end; va += PAGE_SIZE) {
                uint64_t phys = alloc_page();
                if (!phys) {
                    unmap_and_free_range(page_start, va);
                    return ERR_INVAL;
                }
                if (!map_page((uintptr_t)va, (uintptr_t)phys, flags)) {
                    free_page((uintptr_t)phys);
                    unmap_and_free_range(page_start, va);
                    return ERR_INVAL;
                }
                memset((void *)(uintptr_t)va, 0, PAGE_SIZE);
            }

            heap_pointer = new_brk;
            return old_brk;
        }

        case MEM_MAP: {
            uint64_t virt = regs->rsi;
            uint64_t size = regs->rdx;
            uint64_t user_flags = regs->r10;

            if (size == 0 || size > (16ULL * 1024 * 1024)) {
                return ERR_INVAL;
            }

            size_t aligned_size = (size_t)ALIGN_UP(size, PAGE_SIZE);
            if (virt == 0) {
                uint64_t base = ALIGN_UP(heap_pointer, PAGE_SIZE);
                if (aligned_size > USER_LIMIT - base) {
                    return ERR_INVAL;
                }
                virt = base;
                heap_pointer = base + aligned_size;
            } else {
                if ((virt % PAGE_SIZE) != 0 || !is_valid_user_ptr((const void *)(uintptr_t)virt, aligned_size)) {
                    return ERR_BAD_PTR;
                }
            }

            uint64_t pte_flags = PAGE_PRESENT | PAGE_USER;
            if (user_flags & PF_W) {
                pte_flags |= PAGE_WRITABLE;
            }
            if (!(user_flags & PF_X) && cpu_supports_nx) {
                pte_flags |= PAGE_NO_EXECUTE;
            }

            for (size_t off = 0; off < aligned_size; off += PAGE_SIZE) {
                uint64_t phys = alloc_page();
                if (!phys) {
                    unmap_and_free_range(virt, virt + off);
                    return ERR_INVAL;
                }
                if (!map_page((uintptr_t)(virt + off), (uintptr_t)phys, pte_flags)) {
                    free_page((uintptr_t)phys);
                    unmap_and_free_range(virt, virt + off);
                    return ERR_INVAL;
                }
                memset((void *)(uintptr_t)(virt + off), 0, PAGE_SIZE);
            }

            return virt;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

#endif