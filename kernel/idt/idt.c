// the damn idt, to catch stuff
#include <dogeio.h>
#include "../execution/scheduler.h"
#include <stdint.h>
#include <stddef.h>
#include <bool.h>

#define IDT_ENTRY_COUNT   256
#define IDT_STUB_COUNT    49
#define IDT_KERNEL_CS     0x08

#define IDT_GATE_KERN_INT 0x8E
#define IDT_GATE_USER_INT 0xEE

// idt entry descriptor, which equals to 64 bits
// geez why so much reserved
typedef struct __attribute__((packed)) {
    uint16_t offset1;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attributes;
    uint16_t offset2;
    uint32_t offset3;
    uint32_t nothing;
} idt_desc;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint64_t base;
} idtr_t;

typedef struct __attribute__((packed)) {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector;
    uint64_t error_code;

    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
} interrupt_frame_t;

static idt_desc idt[IDT_ENTRY_COUNT];
static idtr_t      idtr;

extern uint64_t isr_stub_table[IDT_STUB_COUNT];
extern void idt_load(const idtr_t *idtr_ptr);
extern void apic_tick(void);
extern void apic_record_tick(void);
extern scheduler_frame_t* scheduler_tick(scheduler_frame_t* frame);

void idt_set_gate(uint8_t vector, uint64_t handler, uint8_t ist, uint8_t flags) {
    idt[vector].offset1         = (uint16_t)(handler & 0xFFFFULL);
    idt[vector].selector        = IDT_KERNEL_CS;
    idt[vector].ist             = ist & 0x07U;
    idt[vector].type_attributes = flags;
    idt[vector].offset2         = (uint16_t)((handler >> 16) & 0xFFFFULL);
    idt[vector].offset3         = (uint32_t)((handler >> 32) & 0xFFFFFFFFULL);
    idt[vector].nothing         = 0;
}

static void log_both(const char *msg) {
    printf("%s", msg);
    sprintf("%s", msg);
}


static void print_exception_name(uint64_t vector) {
    switch (vector) {
        case 0:  log_both("\033[91m Divide-by-Zero (Vector 0)\033[0m\n"); break;
        case 1:  log_both("\033[91m Debug (Vector 1)\033[0m\n"); break;
        case 3:  log_both("\033[91m Breakpoint (Vector 3)\033[0m\n"); break;
        case 4:  log_both("\033[91m Overflow (Vector 4)\033[0m\n"); break;
        case 5:  log_both("\033[91m Bound Range Exceeded (Vector 5)\033[0m\n"); break;
        case 6:  log_both("\033[91m Invalid Opcode (Vector 6)\033[0m\n"); break;
        case 7:  log_both("\033[91m Device Not Available (Vector 7)\033[0m\n"); break;
        case 8:  log_both("\033[91m Double Fault (Vector 8)\033[0m\n"); break;
        case 10: log_both("\033[91m Invalid TSS (Vector 10)\033[0m\n"); break;
        case 11: log_both("\033[91m Segment Not Present (Vector 11)\033[0m\n"); break;
        case 12: log_both("\033[91m Stack-Segment Fault (Vector 12)\033[0m\n"); break;
        case 13: log_both("\033[91m General Protection Fault (Vector 13)\033[0m\n"); break;
        case 14: log_both("\033[91m Page Fault (Vector 14)\033[0m\n"); break;
        case 16: log_both("\033[91m Floating Point Error (Vector 16)\033[0m\n"); break;
        case 17: log_both("\033[91m Alignment Check Fault (Vector 17)\033[0m\n"); break;
        case 18: log_both("\033[91m Machine Check Fault (Vector 18)\033[0m\n"); break;
        case 19: log_both("\033[91m SSE Floting Point Exception (Vector 19)\033[0m\n"); break;
        case 20: log_both("\033[91m Virtualization Exception (Vector 20)\033[0m\n"); break;
        case 21: log_both("\033[91m Control Protection Fault (vector 21)\033[0m\n"); break;
        default:
            printf("\033[91m Unhandled Interrupt / Fault (Vector %lu)\033[0m\n", vector);
            sprintf("\033[91m Unhandled Interrupt / Fault (Vector %lu)\033[0m\n", vector);
            break;
    }
}

static inline uint64_t read_cr2(void) {
    uint64_t val = 0;
    __asm__ __volatile__("mov %%cr2, %0" : "=r"(val));
    return val;
}

interrupt_frame_t *isr_common_handler(interrupt_frame_t *frame) {
    if (!frame) {
        log_both("\033[91mSomething went horribly wrong, I do not know it though.\033[0m\n");
        while (1) asm volatile ("cli ; hlt");
    }

    if (frame->vector == 255) {
        return frame;
    }

    if (frame->vector == 32) {
        apic_tick();
        return (interrupt_frame_t*)scheduler_tick((scheduler_frame_t*)frame);
    }

    if (frame->vector >= 33 && frame->vector < 48) {
        return frame;
    }

    bool is_user = (frame->cs & 3ULL) != 0;
    print_exception_name(frame->vector);

    if (frame->vector == 14) {
        uint64_t pf_cr2 = read_cr2();
        printf("  CR2: 0x%lx\n", pf_cr2);
        sprintf("  CR2: 0x%lx\n", pf_cr2);
    }

    printf("  Mode: %s\n  RIP: 0x%lx\n  RSP: 0x%lx\n  CS: 0x%lx\n  ERR: 0x%lx\n  RFLAGS: 0x%lx\n",
           is_user ? "User (Ring 3)" : "Kernel (Ring 0)",
           frame->rip, frame->rsp, frame->cs, frame->error_code, frame->rflags);

    sprintf("  Mode: %s\n  RIP: 0x%lx\n  RSP: 0x%lx\n  CS: 0x%lx\n  ERR: 0x%lx\n  RFLAGS: 0x%lx\n",
            is_user ? "User (Ring 3)" : "Kernel (Ring 0)",
            frame->rip, frame->rsp, frame->cs, frame->error_code, frame->rflags);


    while (1) {
        __asm__ __volatile__("cli; hlt");
    }
}

void init_idt(void) {
    for (int i = 0; i < IDT_ENTRY_COUNT; i++) {
        idt_set_gate((uint8_t)i, 0, 0, 0);
    }

    for (uint8_t vector = 0; vector < 32; vector++) {
        uint8_t ist_index = (vector == 8) ? 1 : 0;
        idt_set_gate(vector, isr_stub_table[vector], ist_index, IDT_GATE_KERN_INT);
    }

    for (uint8_t vector = 32; vector < 48; vector++) {
        idt_set_gate(vector, isr_stub_table[vector], 0, IDT_GATE_KERN_INT);
    }

    idt_set_gate(255, isr_stub_table[48], 0, IDT_GATE_KERN_INT);

    idtr.limit = (uint16_t)(sizeof(idt) - 1);
    idtr.base  = (uint64_t)&idt[0];

    idt_load(&idtr);
    sprintf("\033[96mIDT Initialized much wow.\033[0m\n");
}
