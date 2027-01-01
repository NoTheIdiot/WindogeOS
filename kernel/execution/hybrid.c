#include "hybrid.h"
#include "../execution/syscall/syscallc.h"
#include "../execution/syscall/proc.h"
#include "../execution/syscall/text.h"
#include "../execution/syscall/util.h"
#include "../execution/syscall/fs.h"
#include "../execution/syscall/net.h"
#include "ipc.h"

#ifndef HYBRID_MAX_SERVICES
#define HYBRID_MAX_SERVICES 16
#endif

static kernel_service_t services[HYBRID_MAX_SERVICES];

static uint64_t hybrid_proc_handler(syscall_regs_t *regs) {
    return syscall_proc(regs);
}

static uint64_t hybrid_text_handler(syscall_regs_t *regs) {
    return syscall_text(regs);
}

static uint64_t hybrid_util_handler(syscall_regs_t *regs) {
    return syscall_util(regs);
}

static uint64_t hybrid_fs_handler(syscall_regs_t *regs) {
    return syscall_fs(regs);
}

static uint64_t hybrid_net_handler(syscall_regs_t *regs) {
    return syscall_net(regs);
}

static uint64_t hybrid_ipc_handler(syscall_regs_t *regs) {
    return syscall_ipc(regs);
}

bool hybrid_register_service(uint32_t service_id, const char *name,
                             kernel_service_handler_t handler) {
    if (service_id == 0 || !name || !handler) return false;
    kernel_service_t *existing = hybrid_get_service(service_id);
    if (existing) {
        existing->name = name;
        existing->handler = handler;
        existing->active = true;
        return true;
    }
    for (int i = 0; i < HYBRID_MAX_SERVICES; i++) {
        if (!services[i].active) {
            services[i].name = name;
            services[i].service_id = service_id;
            services[i].calls = 0;
            services[i].active = true;
            services[i].handler = handler;
            return true;
        }
    }
    return false;
}

kernel_service_t *hybrid_get_service(uint32_t service_id) {
    for (int i = 0; i < HYBRID_MAX_SERVICES; i++) {
        if (services[i].active && services[i].service_id == service_id) {
            return &services[i];
        }
    }
    return NULL;
}

uint64_t hybrid_service_call(uint32_t service_id, syscall_regs_t *regs) {
    kernel_service_t *service = hybrid_get_service(service_id);
    if (!service || !service->handler) return 0xFF;
    service->calls++;
    return service->handler(regs);
}

void init_hybrid_kernel(void) {
    for (int i = 0; i < HYBRID_MAX_SERVICES; i++) {
        services[i].active = false;
        services[i].calls = 0;
        services[i].handler = NULL;
    }
    hybrid_register_service(PROC, "process", hybrid_proc_handler);
    hybrid_register_service(TEXT, "text", hybrid_text_handler);
    hybrid_register_service(UTIL, "utility", hybrid_util_handler);
    hybrid_register_service(FS, "filesystem", hybrid_fs_handler);
    hybrid_register_service(NET, "network", hybrid_net_handler);
    hybrid_register_service(IPC, "ipc", hybrid_ipc_handler);
}
