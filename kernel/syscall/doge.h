#ifndef DOGE_H
#define DOGE_H

#include <stdint.h>
#include <bool.h>
#include <dogeio.h>
#include <syscalls.h>
#include "inter.h"

static inline uint64_t handle_doge(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case DOGE_EXIT: {
            process_exit(regs->rsi, "DOGE_EXIT");
            return 0;
        }

        case DOGE_SLEEP: {
            sti();
            uint64_t time = regs->rsi;
            sleep_ms(time);
            return 0;
        }

        case DOGE_UPTIME: {
            update_time();
            return get_epoch_seconds();
        }

        case DOGE_GET_TIME: {
            char *user_buf = (char *)regs->rsi;
            size_t buf_size = (size_t)regs->rdx;

            update_time();
            const char *t = get_time();
            if (!t) t = "00:00:00";

            size_t len = strlen(t);
            if (!user_buf || buf_size <= len || !is_valid_user_ptr(user_buf, len + 1)) {
                return ERR_BAD_PTR;
            }
            if (!copy_to_user(user_buf, t, len + 1)) {
                return ERR_BAD_PTR;
            }
            return (uint64_t)len;
        }

        case DOGE_GET_DATE: {
            char *user_buf = (char *)regs->rsi;
            size_t buf_size = (size_t)regs->rdx;

            update_time();
            const char *date = get_date();
            size_t len = strlen(date);
            if (!user_buf || buf_size <= len ||
                !is_valid_user_ptr(user_buf, len + 1)) {
                return ERR_BAD_PTR;
            }
            if (!copy_to_user(user_buf, date, len + 1)) {
                return ERR_BAD_PTR;
            }
            return (uint64_t)len;
        }

        case DOGE_BEEP: {
            uint64_t hz   = regs->rsi;
            uint64_t time = regs->rdx;
            speaker_beep((uint32_t)hz, (uint32_t)time);
            return 0;
        }

        case DOGE_RAND: {
            uint64_t *user_out = (uint64_t *)regs->rsi;
            if (!user_out || !is_valid_user_ptr(user_out, sizeof(uint64_t))) {
                return ERR_BAD_PTR;
            }
            if (!cpu_supports_rdrand) {
                return ERR_UNKNOWN_OPCODE;
            }
            uint64_t r = 0;
            if (!arch_rdrand64(&r)) {
                return ERR_INVAL;
            }
            if (!copy_to_user(user_out, &r, sizeof(r))) {
                return ERR_BAD_PTR;
            }
            return 0;
        }

        case DOGE_REBOOT: {
            reboot();
            return 0;
        }

        case DOGE_SHUTDOWN: {
            shutdown();
            return 0;
        }

        case DOGE_GET_CPU_NAME: {
            char *user_buf = (char *)regs->rsi;
            size_t buf_size = (size_t)regs->rdx;

            if (!user_buf || buf_size == 0 || !is_valid_user_ptr(user_buf, buf_size)) {
                return ERR_BAD_PTR;
            }

            char cpu_name[64];
            if (!get_cpu_brand_string(cpu_name, sizeof(cpu_name))) {
                return ERR_INVAL;
            }

            size_t len = strlen(cpu_name);
            if (len + 1 > buf_size) {
                return ERR_INVAL;
            }

            if (!copy_to_user(user_buf, cpu_name, len + 1)) {
                return ERR_BAD_PTR;
            }
            return (uint64_t)len;
        }

        case DOGE_GET_RAM: {
            uint64_t total_bytes = 0;
            uint64_t usable_bytes = 0;
            if (!query_limine_ram_bytes(&total_bytes, &usable_bytes)) {
                return ERR_INVAL;
            }

            if (regs->rsi != 0) {
                uint64_t *user_usable = (uint64_t *)regs->rsi;
                if (!is_valid_user_ptr(user_usable, sizeof(uint64_t))) {
                    return ERR_BAD_PTR;
                }
                if (!copy_to_user(user_usable, &usable_bytes, sizeof(usable_bytes))) {
                    return ERR_BAD_PTR;
                }
            }

            return total_bytes;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

#endif