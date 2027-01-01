#include "scheduler.h"
#include "dogeio.h"
#include <io.h>

static process_t tasks[MAX_TASKS];
static process_t* run_queue;
static int next_pid = 1;

extern process_t* current_proc;

process_t* scheduler_add(uintptr_t pml4, uint64_t entry, uint64_t rsp, uint64_t argc, uint64_t argv) {
    process_t* slot = NULL;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (!tasks[i].active) {
            slot = &tasks[i];
            break;
        }
    }
    if (!slot) {
        return NULL;
    }

    for (uint64_t i = 0; i < sizeof(*slot); i++) {
        ((uint8_t*)slot)[i] = 0;
    }
    slot->pml4 = pml4;
    slot->pid = next_pid++;
    slot->exit_code = 0;
    slot->active = true;

    scheduler_frame_t* frame = &slot->frame;
    frame->rip = entry;
    frame->cs = 0x23;
    frame->rflags = 0x202;
    frame->rsp = rsp;
    frame->ss = 0x1b;
    frame->rdi = argc;
    frame->rsi = argv;

    if (!run_queue) {
        run_queue = slot;
        slot->next = slot;
    } else {
        process_t* tail = run_queue;
        while (tail->next != run_queue) {
            tail = tail->next;
        }
        tail->next = slot;
        slot->next = run_queue;
    }
    return slot;
}

bool scheduler_has_tasks(void) {
    return run_queue != NULL;
}

process_t* scheduler_current(void) {
    return current_proc;
}

int scheduler_getpid(void) {
    return current_proc ? current_proc->pid : 0;
}

scheduler_frame_t* scheduler_tick(scheduler_frame_t* frame) {
    if (!current_proc || current_proc->next == current_proc) {
        return frame;
    }
    if ((frame->cs & 3ULL) == 0) {
        return frame;
    }

    int from_pid = current_proc->pid;
    current_proc->frame = *frame;
    current_proc = current_proc->next;
    sprintf("\033[96m[SCHED] timer switch pid=%d -> pid=%d\033[0m\n",
            from_pid, current_proc->pid);
    set_cr3(current_proc->pml4);
    return &current_proc->frame;
}

void scheduler_yield(void) {
    if (run_queue && current_proc && current_proc->next != current_proc) {
        current_proc = current_proc->next;
    }
}

process_t* scheduler_yield_to_next(void) {
    if (!current_proc) {
        return NULL;
    }
    if (current_proc->next == current_proc) {
        return current_proc;
    }
    current_proc = current_proc->next;
    set_cr3(current_proc->pml4);
    return current_proc;
}

process_t* scheduler_exit_current(int exit_code) {
    if (!current_proc) {
        return NULL;
    }

    current_proc->exit_code = exit_code;
    current_proc->active = false;

    process_t* victim = current_proc;
    if (victim->next == victim) {
        run_queue = NULL;
        current_proc = NULL;
        return NULL;
    }

    process_t* prev = victim;
    while (prev->next != victim) {
        prev = prev->next;
    }
    prev->next = victim->next;
    if (run_queue == victim) {
        run_queue = victim->next;
    }
    current_proc = victim->next;
    return current_proc;
}

void scheduler_snapshot(process_t **queue_out, process_t **current_out) {
    if (queue_out) *queue_out = run_queue;
    if (current_out) *current_out = current_proc;
}

void scheduler_clear_for_direct_run(void) {
    run_queue = NULL;
    current_proc = NULL;
}

void scheduler_restore(process_t *queue, process_t *current) {
    run_queue = queue;
    current_proc = current;
}
