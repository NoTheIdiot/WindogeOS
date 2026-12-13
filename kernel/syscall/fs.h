#ifndef FS_H
#define FS_H

#include <stdint.h>
#include <stddef.h>
#include <bool.h>
#include <string.h>
#include <dogeio.h>
#include <syscalls.h>
#include "inter.h"

static inline uint64_t handle_fs(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case FS_READ: {
            const char *user_filename = (const char *)regs->rsi;
            uint8_t *user_buffer = (uint8_t *)regs->rdx;
            uint64_t max_size = regs->r10;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            if (max_size == 0 || max_size > USER_IO_LIMIT || !is_valid_user_ptr(user_buffer, max_size)) {
                return ERR_BAD_PTR;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            uint64_t bytes_read = 0;

            int res = read_file(&exfat_vol, kfilename, kbuf, max_size, &bytes_read);
            if (res != 0) {
                return ERR_INVAL;
            }

            if (bytes_read > 0 && !copy_to_user(user_buffer, kbuf, bytes_read)) {
                return ERR_BAD_PTR;
            }

            return bytes_read;
        }

        case FS_READ_RAW_AT: {
            const char *user_filename = (const char *)regs->rsi;
            uint8_t *user_buffer = (uint8_t *)regs->rdx;
            uint64_t offset = regs->r10;
            uint64_t size = regs->r8;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename,
                                    sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }
            if (size > USER_IO_LIMIT ||
                (size > 0 && !is_valid_user_ptr(user_buffer, size))) {
                return ERR_INVAL;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            int bytes_read = fs_read_raw_at(kfilename, kbuf, offset, size);
            if (bytes_read < 0)
                return ERR_INVAL;
            if (bytes_read > 0 &&
                !copy_to_user(user_buffer, kbuf, (size_t)bytes_read)) {
                return ERR_BAD_PTR;
            }
            return (uint64_t)bytes_read;
        }

        case FS_WRITE: {
            const char *user_filename = (const char *)regs->rsi;
            const uint8_t *user_buffer = (const uint8_t *)regs->rdx;
            uint64_t size = regs->r10;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            if (size > USER_IO_LIMIT || (size > 0 && !is_valid_user_ptr(user_buffer, size))) {
                return ERR_BAD_PTR;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            if (size > 0 && !copy_from_user(kbuf, user_buffer, size)) {
                return ERR_BAD_PTR;
            }

            sprintf("[FS_WRITE] fname=%s user_buf=0x%llx size=%llu\n", kfilename, (unsigned long long)user_buffer, (unsigned long long)size);

            int res = write_file(&exfat_vol, kfilename, kbuf, size);
            return (res == 0) ? size : ERR_INVAL;
        }

        case FS_APPEND_RAW: {
            const char *user_filename = (const char *)regs->rsi;
            const uint8_t *user_buffer = (const uint8_t *)regs->rdx;
            uint64_t size = regs->r10;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }
            if (size > USER_IO_LIMIT ||
                (size > 0 && !is_valid_user_ptr(user_buffer, size))) {
                return ERR_INVAL;
            }

            static uint8_t kbuf[USER_IO_LIMIT];
            if (size > 0 && !copy_from_user(kbuf, user_buffer, size)) {
                return ERR_BAD_PTR;
            }

            int res = fs_append_raw(kfilename, kbuf, size);
            return (res == 0) ? size : ERR_INVAL;
        }

        case FS_CREATE: {
            const char *user_filename = (const char *)regs->rsi;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            int res = create_file(&exfat_vol, kfilename);
            return (res == 0) ? 0 : ERR_INVAL;
        }

        case FS_DELETE: {
            const char *user_filename = (const char *)regs->rsi;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }

            int res = delete_file(&exfat_vol, kfilename);
            return (res == 0) ? 0 : ERR_INVAL;
        }

        case FS_STAT: {
            const char *user_filename = (const char *)regs->rsi;
            doge_fs_stat_t *user_stat = (doge_fs_stat_t *)regs->rdx;

            char kfilename[USER_PATH_LIMIT];
            if (!copy_str_from_user(kfilename, user_filename, sizeof(kfilename))) {
                return ERR_BAD_PTR;
            }
            if (!user_stat || !is_valid_user_ptr(user_stat, sizeof(doge_fs_stat_t))) {
                return ERR_BAD_PTR;
            }

            uint32_t file_size;
            if (fs_get_size(kfilename, &file_size) != 0) {
                return ERR_INVAL;
            }

            doge_fs_stat_t st = { .size = file_size };
            if (!copy_to_user(user_stat, &st, sizeof(st))) {
                return ERR_BAD_PTR;
            }
            return 0;
        }

        case FS_LISTDIR: {
            const char *user_path = (const char *)regs->rsi;
            fs_t *user_entries = (fs_t *)regs->rdx;
            uint64_t max_entries = regs->r10;

            char kpath[USER_PATH_LIMIT];
            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return ERR_BAD_PTR;
            }

            if (max_entries == 0 || max_entries > 256) {
                return ERR_INVAL;
            }

            size_t total_bytes = (size_t)max_entries * sizeof(fs_t);
            if (!is_valid_user_ptr(user_entries, total_bytes)) {
                return ERR_BAD_PTR;
            }

            static fs_t kentries[256];
            int count = fs_list(kpath, kentries, (int)max_entries);
            if (count < 0) {
                return ERR_INVAL;
            }
            if ((uint64_t)count > max_entries) {
                count = (int)max_entries;
            }

            if (count > 0) {
                if (!copy_to_user(user_entries, kentries, (size_t)count * sizeof(fs_t))) {
                    return ERR_BAD_PTR;
                }
            }

            return (uint64_t)count;
            }

        case FS_CHDIR: {
            const char *user_path = (const char *)regs->rsi;

            char kpath[USER_PATH_LIMIT];

            if (!copy_str_from_user(kpath, user_path, sizeof(kpath))) {
                return ERR_BAD_PTR;
            }

            int res = fs_chdir(kpath);

            return (res == 0) ? 0 : ERR_INVAL;
        }

        case FS_GETDIR: {
            char *user_buf = (char *)regs->rsi;
            uint64_t size = regs->rdx;

            if (!user_buf || size == 0 || size > USER_PATH_LIMIT) {
                return ERR_INVAL;
            }

            if (!is_valid_user_ptr(user_buf, size)) {
                return ERR_BAD_PTR;
            }

            char cwd[USER_PATH_LIMIT];
            get_cwd(cwd, sizeof(cwd));

            size_t len = strlen(cwd) + 1;

            if (len > size) {
                return ERR_INVAL;
            }

            if (!copy_to_user(user_buf, cwd, len)) {
                return ERR_BAD_PTR;
            }

            return len - 1;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}


#endif