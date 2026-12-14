#ifndef IPC_H
#define IPC_H

#include <stdint.h>
#include <bool.h>
#include <dogeio.h>
#include <syscalls.h>
#include "inter.h"

static inline uint64_t handle_ipc(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case 1: {
            const void *user_buf = (const void *)regs->rsi;
            size_t len = (size_t)regs->rdx;

            if (len == 0 || len > IPC_MSG_MAX) {
                return ERR_INVAL;
            }
            if (!copy_from_user(g_ipc_slot.data, user_buf, len)) {
                return ERR_BAD_PTR;
            }
            g_ipc_slot.len = len;
            g_ipc_slot.has_msg = true;
            return (uint64_t)len;
        }

        case 2: {
            void *user_buf = (void *)regs->rsi;
            size_t max_len = (size_t)regs->rdx;

            if (!g_ipc_slot.has_msg) {
                return 0;
            }
        if (max_len == 0 || !is_valid_user_ptr(user_buf, max_len)) {
                return ERR_BAD_PTR;
            }

            size_t to_copy = (g_ipc_slot.len < max_len) ? g_ipc_slot.len : max_len;
            if (!copy_to_user(user_buf, g_ipc_slot.data, to_copy)) {
                return ERR_BAD_PTR;
            }
            g_ipc_slot.has_msg = false;
            return (uint64_t)to_copy;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

#endif