#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stdint.h>
#include <stdbool.h>

#ifndef MAX_TASKS
#define MAX_TASKS 16
#endif

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector;
    uint64_t error_code;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
} scheduler_frame_t;

typedef struct process {
    uintptr_t pml4;
    int pid;
    int exit_code;
    bool active;
    scheduler_frame_t frame;
    struct process *next;
} process_t;

extern process_t* current_proc;

process_t* scheduler_add(uintptr_t pml4, uint64_t entry, uint64_t rsp, uint64_t argc, uint64_t argv);
bool scheduler_has_tasks(void);
process_t* scheduler_current(void);
int scheduler_getpid(void);
scheduler_frame_t* scheduler_tick(scheduler_frame_t* frame);
process_t* scheduler_exit_current(int exit_code);
void scheduler_yield(void);
process_t* scheduler_yield_to_next(void);
void scheduler_snapshot(process_t **queue_out, process_t **current_out);
void scheduler_clear_for_direct_run(void);
void scheduler_restore(process_t *queue, process_t *current);

#endif
