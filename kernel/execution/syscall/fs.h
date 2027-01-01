#ifndef FS_SYSCALL_H
#define FS_SYSCALL_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <dogeio.h>
#include <syscalls.h>
#include "syscallc.h"

static inline uint64_t syscall_fs(syscall_regs_t* regs) {
    uint32_t op = (uint32_t)regs->rdi;

    // sprintf is serial printf
    switch (op) {
        case FS_READ: {
            const char* filename_addr = (const char*)regs->rsi;
            char* buffer_addr = (char*)regs->rdx;
            size_t req_size = (size_t)regs->r10;
            size_t size = req_size;

            if (size == 0) {
                sprintf("\033[93m[sc:fs.read] size=0 (rsi=%p rdx=%p)\033[0m\n",
                        (const void*)filename_addr, (void*)buffer_addr);
                return 0;
            }

            if (size > 4096) {
                sprintf("\033[93m[sc:fs.read] clamping req_size %llu -> 4096\033[0m\n",
                        (unsigned long long)size);
                size = 4096;
            }

            char filename[256];
            char buffer[4097];

            if (!copy_str_from_user(filename, filename_addr, sizeof(filename))) {
                sprintf("\033[91m[sc:fs.read] BAD filename ptr: rsi=%p max=%zu\033[0m\n",
                        (const void*)filename_addr, sizeof(filename));
                return (uint64_t)-3;
            }

            uintptr_t buf_addr = (uintptr_t)buffer_addr;
            if (buf_addr == 0 || buf_addr >= USER_LIMIT) {
                sprintf("\033[91m[sc:fs.read] BAD buffer start: file=\"%s\" rdx=%p req_size=%llu USER_LIMIT=%p\033[0m\n",
                        filename, (void*)buffer_addr, (unsigned long long)req_size, (void*)(uintptr_t)USER_LIMIT);
                return (uint64_t)-3;
            }

            size_t max_avail = (size_t)(USER_LIMIT - buf_addr);
            if (size > max_avail) {
                sprintf("\033[93m[sc:fs.read] clamping size to USER_LIMIT: file=\"%s\" rdx=%p %zu -> %zu (avail=%zu)\033[0m\n",
                        filename, (void*)buffer_addr, size, max_avail, max_avail);
                size = max_avail;
            }

            if (!is_valid_user_ptr(buffer_addr, size)) {
                sprintf("\033[91m[sc:fs.read] BAD buffer range: file=\"%s\" rdx=%p size=%zu avail=%zu\033[0m\n",
                        filename, (void*)buffer_addr, size, max_avail);
                return (uint64_t)-3;
            }

            int ret = fs.read(filename, buffer, size);
            if (ret < 0 || ret > (int)size) {
                sprintf("\033[91m[sc:fs.read] fs.read failed: file=\"%s\" rdx=%p req_size=%llu size=%zu ret=%d\033[0m\n",
                        filename, (void*)buffer_addr, (unsigned long long)req_size, size, ret);
                return (uint64_t)-1;
            }

            buffer[ret] = '\0';
            sprintf("[sc:fs.read] ok: file=\"%s\" rdx=%p req_size=%llu size=%zu ret=%d\nbuffer: %s\n",
                    filename, (void*)buffer_addr, (unsigned long long)req_size, size, ret, buffer);

            if (!copy_to_user(buffer_addr, buffer, (size_t)ret)) {
                sprintf("\033[91m[sc:fs.read] copy_to_user failed: file=\"%s\" dst=%p bytes=%d\033[0m\n",
                        filename, (void*)buffer_addr, ret);
                return (uint64_t)-3;
            }

            return (uint64_t)ret;
        }

        case FS_WRITE: {
            const char* filename_addr = (const char*)regs->rsi;
            const char* buffer_addr = (const char*)regs->rdx;
            size_t req_size = (size_t)regs->r10;
            size_t size = req_size;

            if (size == 0) {
                sprintf("\033[93m[sc:fs.write] size=0 (rsi=%p rdx=%p)\033[0m\n",
                        (const void*)filename_addr, (const void*)buffer_addr);
                return 0;
            }

            if (size > 4096) {
                sprintf("\033[93m[sc:fs.write] clamping req_size %llu -> 4096\033[0m\n",
                        (unsigned long long)size);
                size = 4096;
            }

            char filename[256];
            char buffer[size];

            if (!copy_str_from_user(filename, filename_addr, sizeof(filename))) {
                sprintf("\033[91m[sc:fs.write] BAD filename ptr: rsi=%p max=%zu\033[0m\n",
                        (const void*)filename_addr, sizeof(filename));
                return (uint64_t)-3;
            }

            uintptr_t buf_addr = (uintptr_t)buffer_addr;
            if (buf_addr == 0 || buf_addr >= USER_LIMIT) {
                sprintf("\033[91m[sc:fs.write] BAD buffer start: file=\"%s\" rdx=%p req_size=%llu USER_LIMIT=%p\033[0m\n",
                        filename, (const void*)buffer_addr, (unsigned long long)req_size, (void*)(uintptr_t)USER_LIMIT);
                return (uint64_t)-3;
            }

            size_t max_avail = (size_t)(USER_LIMIT - buf_addr);
            if (size > max_avail) {
                sprintf("\033[93m[sc:fs.write] clamping size to USER_LIMIT: file=\"%s\" rdx=%p %zu -> %zu (avail=%zu)\033[0m\n",
                        filename, (void*)buffer_addr, size, max_avail, max_avail);
                size = max_avail;
            }

            if (!is_valid_user_ptr((void*)buffer_addr, size)) {
                sprintf("\033[91m[sc:fs.write] BAD buffer range: file=\"%s\" rdx=%p size=%zu avail=%zu\033[0m\n",
                        filename, (const void*)buffer_addr, size, max_avail);
                return (uint64_t)-3;
            }

            if (!copy_from_user(buffer, buffer_addr, size)) {
                sprintf("\033[91m[sc:fs.write] copy_from_user failed: file=\"%s\" src=%p bytes=%zu\033[0m\n",
                        filename, (const void*)buffer_addr, size);
                return (uint64_t)-3;
            }

            int ret = fs.write(filename, buffer, size);
            if (ret < 0) {
                sprintf("\033[91m[sc:fs.write] fs.write failed: file=\"%s\" rdx=%p req_size=%llu size=%zu ret=%d\033[0m\n",
                        filename, (const void*)buffer_addr, (unsigned long long)req_size, size, ret);
                return (uint64_t)-1;
            }

            sprintf("[sc:fs.write] ok: file=\"%s\" rdx=%p req_size=%llu size=%zu ret=%d\n",
                    filename, (const void*)buffer_addr, (unsigned long long)req_size, size, ret);
            return (uint64_t)ret;
        }

        case FS_CREATE: {
            char* filename_addr = (char*)regs->rsi;
            char filename[256];

            if (!copy_str_from_user(filename, filename_addr, sizeof(filename))) {
                sprintf("\033[91m[sc:fs.create] bad filename ptr: rsi=%p max=%zu\033[0m\n",
                        (const void*)filename_addr, sizeof(filename));
                return (uint64_t)-3;
            }

            int ret = fs.create(filename);
            return ret;
        }

        case FS_DELETE: {
            char* filename_addr = (char*)regs->rsi;
            char filename[256];

            if (!copy_str_from_user(filename, filename_addr, sizeof(filename))) {
                sprintf("\033[91m[sc:fs.create] bad filename ptr: rsi=%p max=%zu\033[0m\n",
                        (const void*)filename_addr, sizeof(filename));
                return (uint64_t)-3;
            }

            int ret = fs.delete(filename);
            return ret;
        }

        case FS_MKDIR: {
            char* folder_addr = (char*)regs->rsi;
            char folder[256];

            if (!copy_str_from_user(folder, folder_addr, sizeof(folder))) {
                sprintf("\033[91m[sc:fs.create] bad filename ptr: rsi=%p max=%zu\033[0m\n",
                        (const void*)folder_addr, sizeof(folder));
                return (uint64_t)-3;
            }

            int ret = fs.mkdir(folder);
            return ret;
        }

        case FS_CHDIR: {
            char* folder_addr = (char*)regs->rsi;
            char folder[256];

            if (!copy_str_from_user(folder, folder_addr, sizeof(folder))) {
                sprintf("\033[91m[sc:fs.create] bad filename ptr: rsi=%p max=%zu\033[0m\n",
                        (const void*)folder_addr, sizeof(folder));
                return (uint64_t)-3;
            }

            int ret = fs.chdir(folder);
            return ret;
        }

        case FS_EXISTS: {
            char* filename_addr = (char*)regs->rsi;
            char filename[256];
            if (!copy_str_from_user(filename, filename_addr, sizeof(filename))) {
                return (uint64_t)-3;
            }
            return fs.exists(filename) ? 1 : 0;
        }

        default: {
            sprintf("\033[93m[sc:fs] unknown op=%u (rdi=%llu)\033[0m\n",
                    op, (unsigned long long)regs->rdi);
            return (uint64_t)-2;
        }
    }
}

#endif