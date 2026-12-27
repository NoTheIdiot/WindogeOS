#ifndef SYSCALLS_H
#define SYSCALLS_H

enum {
   PROC = 1,
   TEXT = 2, 
   UTIL = 3,
   FS   = 4,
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
};

enum {
    PROC_EXIT = 1,
    PROC_RUN  = 2,
};

enum {
    TEXT_PUTCHAR = 1,
    TEXT_INPUT = 2,
};

enum {
    UTIL_SLEEPMS = 1,
};

#endif