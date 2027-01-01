#ifndef WINDOGE_IPC_H
#define WINDOGE_IPC_H

#include <stdint.h>
#include <stddef.h>
#include "syscall/syscallc.h"

#ifndef IPC_MAX_CHANNELS
#define IPC_MAX_CHANNELS 64
#endif

#ifndef IPC_MAX_MESSAGES
#define IPC_MAX_MESSAGES 16
#endif

void init_ipc(void);
uint64_t syscall_ipc(syscall_regs_t *regs);

#endif
