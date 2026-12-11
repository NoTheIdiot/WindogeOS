#ifndef TEXT_H
#define TEXT_H

#include <stdint.h>
#include <bool.h>
#include <dogeio.h>
#include <syscalls.h>
#include "inter.h"

static inline uint64_t handle_text(registers_t *regs) {
    uint64_t op = regs->rdi;

    switch (op) {
        case TEXT_PRINTF: {
            const char *user_str = (const char *)regs->rsi;
            if (!is_valid_user_ptr(user_str, 1)) {
                return ERR_BAD_PTR;
            }

            size_t explicit_len = (size_t)regs->rdx;
            bool use_explicit = (explicit_len > 0 && explicit_len <= USER_IO_LIMIT);
            size_t max_bytes = use_explicit ? explicit_len : USER_IO_LIMIT;

            char kbuf[256];
            size_t total_printed = 0;
            size_t offset = 0;

            while (offset < max_bytes) {
                size_t chunk = max_bytes - offset;
                if (chunk > sizeof(kbuf) - 1) {
                    chunk = sizeof(kbuf) - 1;
                }

                size_t i = 0;
                bool hit_null = false;

                for (; i < chunk; i++) {
                    char ch;
                    if (!copy_from_user(&ch, user_str + offset + i, 1)) {
                        return ERR_BAD_PTR;
                    }
                    if (ch == '\0') {
                        hit_null = true;
                        break;
                    }
                    kbuf[i] = ch;
                }

                kbuf[i] = '\0';

                if (i > 0) {
                    printf("%s", kbuf);
                    total_printed += i;
                }

                if (hit_null) {
                    break;
                }

                offset += i;
            }

            return total_printed;
        }

        case TEXT_GETKEY: {
            sti();
            char c = 0;
            while ((c = get_key()) == 0) {
                __asm__ volatile ("pause");
            }
            return (uint64_t)(uint8_t)c;
        }

        case TEXT_INPUT: {
            sti();
            char *user_buf = (char *)regs->rsi;
            size_t max_len = (size_t)regs->rdx;

            if (max_len == 0 || max_len > USER_INPUT_LIMIT) {
                return ERR_INVAL;
            }
            if (!is_valid_user_ptr(user_buf, max_len)) {
                return ERR_BAD_PTR;
            }

            char kbuf[USER_INPUT_LIMIT];
            size_t pos = 0;

            while (pos + 1 < max_len) {
                char c = get_key();
                if (c == 0) {
                    __asm__ volatile ("pause");
                    continue;
                }

                if (c == '\r' || c == '\n') {
                    putchar('\n');
                    break;
                } else if (c == '\b' || c == 0x7F) {
                    if (pos > 0) {
                        pos--;
                        printf("\b \b");
                    }
                } else if (c >= 32 && c <= 126) {
                    kbuf[pos++] = c;
                    putchar(c);
                }
            }

            kbuf[pos] = '\0';
            if (!copy_to_user(user_buf, kbuf, pos + 1)) {
                return ERR_BAD_PTR;
            }

            return (uint64_t)pos;
        }

        default: {
            return ERR_UNKNOWN_OPCODE;
        }
    }
}

#endif