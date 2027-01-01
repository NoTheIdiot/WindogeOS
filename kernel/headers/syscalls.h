#ifndef SYSCALLS_H
#define SYSCALLS_H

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
    PROC_CREATE = 3,    // this one creates a task that runs alonside it
    PROC_GETPID = 4,
    PROC_YIELD = 5,
};

// what else am i supposed to put here?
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

#endif