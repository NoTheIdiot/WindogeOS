#ifndef ROOT_H
#define ROOT_H

#include <stdint.h>
#include "stdarg.h"
#include <stddef.h>

#define ERR_UNKNOWN_SYSCALL ((uint64_t)-1)
#define ERR_UNKNOWN_OPCODE  ((uint64_t)-2)
#define ERR_BAD_PTR         ((uint64_t)-3)
#define ERR_INVAL           ((uint64_t)-4)

enum {
   PROC = 1,
   TEXT = 2, 
   UTIL = 3,
   FS   = 4,
   NET  = 5,
   IPC  = 6,
};

enum {
    FS_READ = 1,
    FS_WRITE = 2,
    FS_CREATE = 3,
    FS_DELETE = 4,
    FS_OVERWRITE = 5,
    FS_MKDIR = 6,
    FS_CHDIR = 7,
    FS_MOUNT = 8,
    FS_EXISTS = 9,
};

enum {
    PROC_EXIT = 1,
    PROC_RUN  = 2,
    PROC_CREATE = 3,
    PROC_GETPID = 4,
    PROC_YIELD = 5,
};

enum {
    TEXT_PUTCHAR = 1,
    TEXT_INPUT = 2,
    TEXT_CLEAR = 3,
    TEXT_SET_CURSOR = 4,
    TEXT_DRAW_PIXEL = 5,
    TEXT_DRAW_RECT = 6,
    TEXT_GET_FB_INFO = 7,
};

enum {
    UTIL_SLEEPMS = 1,
    UTIL_SHUTDOWN = 2,
    UTIL_REBOOT = 3,
    UTIL_GETTIME = 4,
    UTIL_GETDATE = 5,
};

enum {
    NET_DNS_RESOLVE = 1,
    NET_HTTP_GET = 2,
    NET_HTTPS_GET = 3,
    NET_INIT = 4,
    NET_STATUS = 5,
};

enum {
    IPC_CREATE = 1,
    IPC_SEND = 2,
    IPC_RECV = 3,
    IPC_CLOSE = 4,
    IPC_POLL = 5,
};

static inline uint64_t syscall_7(uint64_t num, uint64_t arg1, uint64_t arg2,
                                 uint64_t arg3, uint64_t arg4, uint64_t arg5,
                                 uint64_t arg6, uint64_t arg7) {
    register uint64_t r10_arg __asm__("r10") = arg4;
    register uint64_t r8_arg  __asm__("r8")  = arg5;
    register uint64_t r9_arg  __asm__("r9")  = arg6;
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2), "d"(arg3),
          "r"(r10_arg), "r"(r8_arg), "r"(r9_arg),
          "b"(arg7)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_8(uint64_t num, uint64_t arg1, uint64_t arg2,
                                 uint64_t arg3, uint64_t arg4, uint64_t arg5,
                                 uint64_t arg6, uint64_t arg7, uint64_t arg8) {
    register uint64_t r10_arg __asm__("r10") = arg4;
    register uint64_t r8_arg  __asm__("r8")  = arg5;
    register uint64_t r9_arg  __asm__("r9")  = arg6;
    register uint64_t r12_arg __asm__("r12") = arg8;
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2), "d"(arg3),
          "r"(r10_arg), "r"(r8_arg), "r"(r9_arg),
          "b"(arg7), "r"(r12_arg)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_0(uint64_t num) {
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        :
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_1(uint64_t num, uint64_t arg1) {
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_2(uint64_t num, uint64_t arg1, uint64_t arg2) {
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_3(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3) {
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2), "d"(arg3)
        : "rcx", "r11", "memory"
    );
    return num;
}
static inline uint64_t syscall_4(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4) {
    register uint64_t r10_arg __asm__("r10") = arg4;
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2), "d"(arg3), "r"(r10_arg)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_5(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5) {
    register uint64_t r10_arg __asm__("r10") = arg4;
    register uint64_t r8_arg  __asm__("r8")  = arg5;
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2), "d"(arg3), "r"(r10_arg), "r"(r8_arg)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t syscall_6(uint64_t num, uint64_t arg1, uint64_t arg2,
                                 uint64_t arg3, uint64_t arg4, uint64_t arg5,
                                 uint64_t arg6) {
    register uint64_t r10_arg __asm__("r10") = arg4;
    register uint64_t r8_arg  __asm__("r8")  = arg5;
    register uint64_t r9_arg  __asm__("r9")  = arg6;
    __asm__ volatile (
        "syscall"
        : "+a"(num)
        : "D"(arg1), "S"(arg2), "d"(arg3), "r"(r10_arg), "r"(r8_arg), "r"(r9_arg)
        : "rcx", "r11", "memory"
    );
    return num;
}

static inline uint64_t root_proc(uint32_t opcode, ...) {
    va_list args;
    va_start(args, opcode);
    uint64_t ret = ERR_UNKNOWN_OPCODE;

    switch (opcode) {
        case PROC_EXIT: {
            ret = syscall_1(PROC, PROC_EXIT);
            break;
        }
        case PROC_RUN: {
            char* file = va_arg(args, char*);
            size_t size = va_arg(args, size_t);
            int argc = va_arg(args, int);
            char** argv = va_arg(args, char**);

            ret = syscall_5(PROC, PROC_RUN, (uint64_t)file, (uint64_t)size, (uint64_t)argc, (uint64_t)argv);
            break;
        }
        case PROC_CREATE: {
            char* file = va_arg(args, char*);
            size_t size = va_arg(args, size_t);
            int argc = va_arg(args, int);
            char** argv = va_arg(args, char**);

            ret = syscall_5(PROC, PROC_CREATE, (uint64_t)file, (uint64_t)size, (uint64_t)argc, (uint64_t)argv);
            break;
        }
        case PROC_GETPID: {
            ret = syscall_1(PROC, PROC_GETPID);
            break;
        }
        case PROC_YIELD: {
            ret = syscall_1(PROC, PROC_YIELD);
            break;
        }
        default:
            break;
    }

    va_end(args);
    return ret;
}

static inline uint64_t root_text(uint32_t opcode, ...) {
    va_list args;
    va_start(args, opcode);
    uint64_t ret = ERR_UNKNOWN_OPCODE;

    switch (opcode) {
        case TEXT_PUTCHAR: {
            char c = (char)va_arg(args, int);
            ret = syscall_2(TEXT, TEXT_PUTCHAR, (uint64_t)(uint8_t)c);
            break;
        }

        case TEXT_INPUT: {
            char* prompt = va_arg(args, char*);
            char* buffer = va_arg(args, char*);
            size_t max = va_arg(args, size_t);
            ret = syscall_4(TEXT, TEXT_INPUT, (uint64_t)prompt, (uint64_t)buffer, (uint64_t)max);
            break;
        }
        case TEXT_CLEAR: {
            ret = syscall_1(TEXT, TEXT_CLEAR);
            break;
        }
        case TEXT_SET_CURSOR: {
            uint32_t x = va_arg(args, uint32_t);
            uint32_t y = va_arg(args, uint32_t);
            ret = syscall_3(TEXT, TEXT_SET_CURSOR, x, y);
            break;
        }
        case TEXT_DRAW_PIXEL: {
            uint32_t x = va_arg(args, uint32_t);
            uint32_t y = va_arg(args, uint32_t);
            uint32_t color = va_arg(args, uint32_t);
            ret = syscall_4(TEXT, TEXT_DRAW_PIXEL, x, y, color);
            break;
        }
        case TEXT_DRAW_RECT: {
            uint32_t x = va_arg(args, uint32_t);
            uint32_t y = va_arg(args, uint32_t);
            uint32_t w = va_arg(args, uint32_t);
            uint32_t h = va_arg(args, uint32_t);
            uint32_t color = va_arg(args, uint32_t);
            ret = syscall_6(TEXT, TEXT_DRAW_RECT, x, y, w, h, color);
            break;
        }
        case TEXT_GET_FB_INFO: {
            void* info = va_arg(args, void*);
            ret = syscall_2(TEXT, TEXT_GET_FB_INFO, (uint64_t)info);
            break;
        }

        default:
            break;
    }

    va_end(args);
    return ret;
}

static inline uint64_t root_util(uint32_t opcode, ...) {
    va_list args;
    va_start(args, opcode);
    uint64_t ret = ERR_UNKNOWN_OPCODE;

    switch (opcode) {
        case UTIL_SLEEPMS: {
            uint64_t ms = va_arg(args, uint64_t);
            ret = syscall_2(UTIL, UTIL_SLEEPMS, ms);
            break;
        }

        case UTIL_SHUTDOWN: {
            ret = syscall_1(UTIL, UTIL_SHUTDOWN);
            break;
        }

        case UTIL_REBOOT: {
            ret = syscall_1(UTIL, UTIL_REBOOT);
            break;
        }
        case UTIL_GETTIME: {
            void* time = va_arg(args, void*);
            ret = syscall_2(UTIL, UTIL_GETTIME, (uint64_t)time);
            break;
        }
        case UTIL_GETDATE: {
            void* date = va_arg(args, void*);
            ret = syscall_2(UTIL, UTIL_GETDATE, (uint64_t)date);
            break;
        }
    }
    va_end(args);
    return ret;
}

static inline uint64_t root_fs(uint32_t opcode, ...) {
    va_list args;
    va_start(args, opcode);
    uint64_t ret = ERR_UNKNOWN_OPCODE;

    switch (opcode) {
        case FS_READ: {
            char* filename = va_arg(args, char*);
            char* buffer   = va_arg(args, char*);
            size_t size    = va_arg(args, size_t);
            ret = syscall_4(FS, FS_READ, (uint64_t)filename, (uint64_t)buffer, (uint64_t)size);
            break;
        }

        case FS_WRITE: {
            char* filename = va_arg(args, char*);
            char* buffer   = va_arg(args, char*);
            size_t size    = va_arg(args, size_t);
            ret = syscall_4(FS, FS_WRITE, (uint64_t)filename, (uint64_t)buffer, (uint64_t)size);
            break;
        }

        case FS_CREATE: {
            char* filename = va_arg(args, char*);
            ret = syscall_2(FS, FS_CREATE, (uint64_t)filename);
            break;
        }

        case FS_DELETE: {
            char* filename = va_arg(args, char*);
            ret = syscall_2(FS, FS_DELETE, (uint64_t)filename);
            break;
        }

        case FS_CHDIR: {
            char* filename = va_arg(args, char*);
            ret = syscall_2(FS, FS_CHDIR, (uint64_t)filename);
            break;
        }

        case FS_MKDIR: {
            char* filename = va_arg(args, char*);
            ret = syscall_2(FS, FS_MKDIR, (uint64_t)filename);
            break;
        }
        case FS_EXISTS: {
            char* filename = va_arg(args, char*);
            ret = syscall_2(FS, FS_EXISTS, (uint64_t)filename);
            break;
        }

        default:
            break;
    }

    va_end(args);
    return ret;
}

static inline uint64_t root_net(uint32_t opcode, ...) {
    va_list args;
    va_start(args, opcode);
    uint64_t ret = ERR_UNKNOWN_OPCODE;

    switch (opcode) {
        case NET_DNS_RESOLVE: {
            char* host = va_arg(args, char*);
            uint8_t* ip = va_arg(args, uint8_t*);
            ret = syscall_3(NET, NET_DNS_RESOLVE, (uint64_t)host, (uint64_t)ip);
            break;
        }
        case NET_HTTP_GET: {
            char* host = va_arg(args, char*);
            char* path = va_arg(args, char*);
            char* out = va_arg(args, char*);
            size_t out_size = va_arg(args, size_t);
            ret = syscall_6(NET, NET_HTTP_GET, (uint64_t)host, (uint64_t)path,
                            (uint64_t)out, (uint64_t)out_size, 0);
            break;
        }
        case NET_HTTPS_GET: {
            char* host = va_arg(args, char*);
            char* path = va_arg(args, char*);
            char* out = va_arg(args, char*);
            size_t out_size = va_arg(args, size_t);
            ret = syscall_6(NET, NET_HTTPS_GET, (uint64_t)host, (uint64_t)path,
                            (uint64_t)out, (uint64_t)out_size, 0);
            break;
        }
        case NET_INIT: {
            ret = syscall_1(NET, NET_INIT);
            break;
        }
        case NET_STATUS: {
            ret = syscall_1(NET, NET_STATUS);
            break;
        }
        default:
            break;
    }

    va_end(args);
    return ret;
}

static inline uint64_t root_ipc(uint32_t opcode, ...) {
    va_list args;
    va_start(args, opcode);
    uint64_t ret = ERR_UNKNOWN_OPCODE;

    switch (opcode) {
        case IPC_CREATE: {
            char* name = va_arg(args, char*);
            ret = syscall_2(IPC, IPC_CREATE, (uint64_t)name);
            break;
        }
        case IPC_SEND: {
            uint32_t channel = va_arg(args, uint32_t);
            void* data = va_arg(args, void*);
            size_t len = va_arg(args, size_t);
            ret = syscall_4(IPC, IPC_SEND, channel, (uint64_t)data, len);
            break;
        }
        case IPC_RECV: {
            uint32_t channel = va_arg(args, uint32_t);
            void* data = va_arg(args, void*);
            size_t len = va_arg(args, size_t);
            ret = syscall_4(IPC, IPC_RECV, channel, (uint64_t)data, len);
            break;
        }
        case IPC_CLOSE: {
            uint32_t channel = va_arg(args, uint32_t);
            ret = syscall_2(IPC, IPC_CLOSE, channel);
            break;
        }
        case IPC_POLL: {
            uint32_t channel = va_arg(args, uint32_t);
            ret = syscall_2(IPC, IPC_POLL, channel);
            break;
        }
        default:
            break;
    }

    va_end(args);
    return ret;
}

#endif