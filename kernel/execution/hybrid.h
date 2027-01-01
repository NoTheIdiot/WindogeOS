#ifndef HYBRID_KERNEL_H
#define HYBRID_KERNEL_H

#include <stdint.h>
#include <stdbool.h>
#include "syscall/syscallc.h"

typedef uint64_t (*kernel_service_handler_t)(syscall_regs_t *regs);

typedef struct {
    const char *name;
    uint32_t service_id;
    uint64_t calls;
    bool active;
    kernel_service_handler_t handler;
} kernel_service_t;

void init_hybrid_kernel(void);
bool hybrid_register_service(uint32_t service_id, const char *name,
                             kernel_service_handler_t handler);
uint64_t hybrid_service_call(uint32_t service_id, syscall_regs_t *regs);
kernel_service_t *hybrid_get_service(uint32_t service_id);

#endif
