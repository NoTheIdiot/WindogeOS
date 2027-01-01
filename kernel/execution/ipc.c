#include "ipc.h"
#include <syscalls.h>
#include "../headers/dogeio.h"
#include "../execution/scheduler.h"
#include <stdbool.h>
#include <string.h>

typedef struct {
    int sender_pid;
    uint16_t len;
    uint8_t data[IPC_MSG_MAX];
} ipc_message_t;

typedef struct {
    char name[64];
    int owner_pid;
    bool active;
    ipc_message_t messages[IPC_MAX_MESSAGES];
    uint32_t read_index;
    uint32_t write_index;
    uint32_t count;
} ipc_channel_t;

static ipc_channel_t channels[IPC_MAX_CHANNELS];

void init_ipc(void) {
    memset(channels, 0, sizeof(channels));
}

static ipc_channel_t *find_channel_by_id(uint32_t id) {
    if (id >= IPC_MAX_CHANNELS) return NULL;
    return channels[id].active ? &channels[id] : NULL;
}

static ipc_channel_t *find_channel_by_name(const char *name) {
    for (uint32_t i = 0; i < IPC_MAX_CHANNELS; i++) {
        if (channels[i].active && strcmp(channels[i].name, name) == 0) {
            return &channels[i];
        }
    }
    return NULL;
}

static int current_pid(void) {
    return scheduler_getpid();
}

uint64_t syscall_ipc(syscall_regs_t *regs) {
    uint32_t op = (uint32_t)regs->rdi;

    switch (op) {
        case IPC_CREATE: {
            char name[64];
            if (!copy_str_from_user(name, (const char *)regs->rsi, sizeof(name))) {
                return (uint64_t)-3;
            }
            ipc_channel_t *existing = find_channel_by_name(name);
            if (existing) return (uint64_t)(existing - channels);
            for (uint32_t i = 0; i < IPC_MAX_CHANNELS; i++) {
                if (!channels[i].active) {
                    memset(&channels[i], 0, sizeof(channels[i]));
                    strncpy(channels[i].name, name, sizeof(channels[i].name) - 1);
                    channels[i].owner_pid = current_pid();
                    channels[i].active = true;
                    return i;
                }
            }
            return (uint64_t)-4;
        }

        case IPC_SEND: {
            uint32_t id = (uint32_t)regs->rsi;
            const void *src = (const void *)regs->rdx;
            size_t len = (size_t)regs->r10;
            ipc_channel_t *channel = find_channel_by_id(id);
            if (!channel) return (uint64_t)-3;
            if (len == 0) return 0;
            if (len > IPC_MSG_MAX) len = IPC_MSG_MAX;
            if (channel->count >= IPC_MAX_MESSAGES) return (uint64_t)-4;
            if (!is_valid_user_ptr(src, len)) return (uint64_t)-3;
            ipc_message_t *message = &channel->messages[channel->write_index];
            memset(message, 0, sizeof(*message));
            message->sender_pid = current_pid();
            message->len = (uint16_t)len;
            memcpy(message->data, src, len);
            channel->write_index = (channel->write_index + 1) % IPC_MAX_MESSAGES;
            channel->count++;
            return (uint64_t)len;
        }

        case IPC_RECV: {
            uint32_t id = (uint32_t)regs->rsi;
            void *dst = (void *)regs->rdx;
            size_t len = (size_t)regs->r10;
            ipc_channel_t *channel = find_channel_by_id(id);
            if (!channel) return (uint64_t)-3;
            if (channel->count == 0) return (uint64_t)-4;
            if (len == 0) return 0;
            ipc_message_t *message = &channel->messages[channel->read_index];
            size_t copy_len = message->len < len ? message->len : len;
            if (!copy_to_user(dst, message->data, copy_len)) return (uint64_t)-3;
            channel->read_index = (channel->read_index + 1) % IPC_MAX_MESSAGES;
            channel->count--;
            return (uint64_t)copy_len;
        }

        case IPC_POLL: {
            uint32_t id = (uint32_t)regs->rsi;
            ipc_channel_t *channel = find_channel_by_id(id);
            return channel ? (uint64_t)channel->count : (uint64_t)-3;
        }

        case IPC_CLOSE: {
            uint32_t id = (uint32_t)regs->rsi;
            ipc_channel_t *channel = find_channel_by_id(id);
            if (!channel) return (uint64_t)-3;
            if (channel->owner_pid != 0 && channel->owner_pid != current_pid()) {
                return (uint64_t)-4;
            }
            memset(channel, 0, sizeof(*channel));
            return 0;
        }

        default:
            return (uint64_t)-2;
    }
}
