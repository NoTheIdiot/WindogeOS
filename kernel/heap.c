#include <stdint.h>
#include <stddef.h>
#include <bool.h>
#include <dogeio.h>

extern void* phys_to_virt(uintptr_t phys);

#define PAGE_SIZE 4096ULL
#define ALIGN16(x) (((x) + 15ULL) & ~15ULL)

// a block of memory in the heap, aligned 16 because stupid cpu
typedef struct heap_block {
    size_t size;
    bool is_free;
    struct heap_block* next;
    struct heap_block* prev;
} __attribute__((aligned(16))) heap_block_t;

static heap_block_t* heap_head = NULL;

static heap_block_t* heap_expand(size_t min_bytes) {
    if (min_bytes > SIZE_MAX - sizeof(heap_block_t) - 15ULL - (PAGE_SIZE - 1ULL)) {
        return NULL;
    }

    size_t total_needed = ALIGN16(min_bytes + sizeof(heap_block_t));
    size_t pages = (total_needed + PAGE_SIZE - 1ULL) / PAGE_SIZE;
    if (pages == 0) return NULL;

    uint8_t* region = NULL;
    for (size_t i = 0; i < pages; i++) {
        uint64_t frame = page_allocate();
        if (!frame) return NULL;

        uint8_t* virt = (uint8_t*)phys_to_virt(frame);
        if (!virt) return NULL;
        if (i == 0) {
            region = virt;
        }
    }

    if (!region) return NULL;

    size_t total_bytes = pages * PAGE_SIZE;
    if (total_bytes <= sizeof(heap_block_t)) return NULL;

    heap_block_t* block = (heap_block_t*)region;
    block->size = total_bytes - sizeof(heap_block_t);
    block->is_free = true;
    block->next = NULL;
    block->prev = NULL;

    if (!heap_head) {
        heap_head = block;
    } else {
        heap_block_t* tail = heap_head;
        while (tail->next) tail = tail->next;
        tail->next = block;
        block->prev = tail;
    }

    return block;
}

void* kmalloc(size_t size) {
    if (size == 0) return NULL;
    size = ALIGN16(size);

    heap_block_t* curr = heap_head;
    while (curr) {
        if (curr->is_free && curr->size >= size) {
            if (curr->size >= size + sizeof(heap_block_t) + 16) {
                heap_block_t* split = (heap_block_t*)((uint8_t*)curr + sizeof(heap_block_t) + size);
                split->size = curr->size - size - sizeof(heap_block_t);
                split->is_free = true;
                split->next = curr->next;
                split->prev = curr;

                if (curr->next) curr->next->prev = split;
                curr->next = split;
                curr->size = size;
            }

            curr->is_free = false;
            return (void*)((uint8_t*)curr + sizeof(heap_block_t));
        }
        curr = curr->next;
    }

    if (!heap_expand(size)) return NULL;
    return kmalloc(size);
}

void kfree(void* ptr) {
    if (!ptr) return;

    heap_block_t* block = (heap_block_t*)((uint8_t*)ptr - sizeof(heap_block_t));
    block->is_free = true;

    if (block->next && block->next->is_free &&
        (uint8_t*)block + sizeof(heap_block_t) + block->size == (uint8_t*)block->next) {
        block->size += sizeof(heap_block_t) + block->next->size;
        block->next = block->next->next;
        if (block->next) block->next->prev = block;
    }

    if (block->prev && block->prev->is_free &&
        (uint8_t*)block->prev + sizeof(heap_block_t) + block->prev->size == (uint8_t*)block) {
        block->prev->size += sizeof(heap_block_t) + block->size;
        block->prev->next = block->next;
        if (block->next) block->next->prev = block->prev;
    }
}
