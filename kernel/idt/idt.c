#include <stdint.h>
#include <stdbool.h>
#include <dogeio.h>

#define IDT_ENTRY_COUNT   256
#define IDT_STUB_COUNT    49
#define IDT_KERNEL_CS     0x08

#define IDT_GATE_KERN_INT 0x8E
#define IDT_GATE_USER_INT 0xEE

typedef struct __attribute__((packed)) {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attributes;
    uint16_t offset_middle;
    uint32_t offset_high;
    uint32_t reserved;
} idt_entry_t;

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

static idt_entry_t idt[IDT_ENTRY_COUNT];
static idtr_t      idtr;

extern uint64_t isr_stub_table[IDT_STUB_COUNT];
extern void idt_load(const idtr_t *idtr_ptr);
__attribute__((noreturn)) extern void syscall_exit_to_launcher(void);

extern int demand_page_fault_handler(uint64_t cr2, uint64_t err_code);

static inline uint64_t read_cr2(void) {
    uint64_t val = 0;
    __asm__ __volatile__("mov %%cr2, %0" : "=r"(val));
    return val;
}

static void log_both(const char *msg) {
    printf("%s", msg);
    sprintf("%s", msg);
}

void idt_set_gate(uint8_t vector, uint64_t handler, uint8_t ist, uint8_t flags) {
    idt[vector].offset_low      = (uint16_t)(handler & 0xFFFFULL);
    idt[vector].selector        = IDT_KERNEL_CS;
    idt[vector].ist             = ist & 0x07U;
    idt[vector].type_attributes = flags;
    idt[vector].offset_middle   = (uint16_t)((handler >> 16) & 0xFFFFULL);
    idt[vector].offset_high     = (uint32_t)((handler >> 32) & 0xFFFFFFFFULL);
    idt[vector].reserved        = 0;
}

static void print_exception_name(uint64_t vector) {
    switch (vector) {
        case 0:  log_both("\033[91m[Not Wow]\033[0m Divide-by-Zero (Vector 0)\n"); break;
        case 1:  log_both("\033[91m[Not Wow]\033[0m Debug (Vector 1)\n"); break;
        case 3:  log_both("\033[91m[Not Wow]\033[0m Breakpoint (Vector 3)\n"); break;
        case 4:  log_both("\033[91m[Not Wow]\033[0m Overflow (Vector 4)\n"); break;
        case 5:  log_both("\033[91m[Not Wow]\033[0m Bound Range Exceeded (Vector 5)\n"); break;
        case 6:  log_both("\033[91m[Not Wow]\033[0m Invalid Opcode (Vector 6)\n"); break;
        case 7:  log_both("\033[91m[Not Wow]\033[0m Device Not Available (Vector 7)\n"); break;
        case 8:  log_both("\033[91m[Not Wow]\033[0m Double Fault (Vector 8)\n"); break;
        case 10: log_both("\033[91m[Not Wow]\033[0m Invalid TSS (Vector 10)\n"); break;
        case 11: log_both("\033[91m[Not Wow]\033[0m Segment Not Present (Vector 11)\n"); break;
        case 12: log_both("\033[91m[Not Wow]\033[0m Stack-Segment Fault (Vector 12)\n"); break;
        case 13: log_both("\033[91m[Not Wow]\033[0m General Protection Fault (Vector 13)\n"); break;
        case 14: log_both("\033[91m[Not Wow]\033[0m Page Fault (Vector 14)\n"); break;
        default:
            printf("\033[91m[Not Wow]\033[0m Unhandled Interrupt / Fault (Vector %lu)\n", vector);
            sprintf("\033[91m[Not Wow]\033[0m Unhandled Interrupt / Fault (Vector %lu)\n", vector);
            break;
    }
}

static void print_page_fault_details(uint64_t cr2, uint64_t err) {
    printf("  CR2: 0x%lx\n", cr2);
    sprintf("  CR2: 0x%lx\n", cr2);

    printf("  [PF Flags]:\n  - %s\n  - %s\n  - %s\n",
           !(err & 1ULL) ? "Not-Present page" : "Protection fault",
           (err & 2ULL)  ? "Caused by a Write" : "Caused by a Read/Fetch",
           (err & 4ULL)  ? "Access was User-mode" : "Access was Supervisor-mode");

    sprintf("  [PF Flags]:\n  - %s\n  - %s\n  - %s\n",
            !(err & 1ULL) ? "Not-Present page" : "Protection fault",
            (err & 2ULL)  ? "Caused by a Write" : "Caused by a Read/Fetch",
            (err & 4ULL)  ? "Access was User-mode" : "Access was Supervisor-mode");

    if (err & 16ULL) {
        log_both("  - Instruction Fetch\n");
    }
}

interrupt_frame_t *isr_common_handler(interrupt_frame_t *frame) {
    if (!frame) {
        while (1) {
            __asm__ __volatile__("cli; hlt");
        }
    }

    if (frame->vector == 255) {
        return frame;
    }

    if (frame->vector == 32) {
        apic_tick();
        return frame;
    }

    uint64_t pf_cr2 = 0;
    if (frame->vector == 14) {
        pf_cr2 = read_cr2();
        if (demand_page_fault_handler(pf_cr2, frame->error_code) == 0) {
            return frame;
        }
    }

    bool is_user = (frame->cs & 3ULL) != 0;
    print_exception_name(frame->vector);

    printf("  Mode: %s\n  RIP: 0x%lx\n  RSP: 0x%lx\n  CS: 0x%lx\n  ERR: 0x%lx\n  RFLAGS: 0x%lx\n",
           is_user ? "User (Ring 3)" : "Kernel (Ring 0)",
           frame->rip, frame->rsp, frame->cs, frame->error_code, frame->rflags);

    sprintf("  Mode: %s\n  RIP: 0x%lx\n  RSP: 0x%lx\n  CS: 0x%lx\n  ERR: 0x%lx\n  RFLAGS: 0x%lx\n",
            is_user ? "User (Ring 3)" : "Kernel (Ring 0)",
            frame->rip, frame->rsp, frame->cs, frame->error_code, frame->rflags);

    if (frame->vector == 14) {
        print_page_fault_details(pf_cr2, frame->error_code);
    }

    if (is_user && frame->vector < 32) {
        printf("  Terminating faulting user process; kernel will continue.\n");
        sprintf("  Terminating faulting user process; kernel will continue.\n");
        syscall_exit_to_launcher();
    }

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
}