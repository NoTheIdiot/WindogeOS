#ifndef TEXT_SYSCALL_H
#define TEXT_SYSCALL_H

#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include "syscallc.h"
#include <syscalls.h>

static inline uint64_t syscall_text(syscall_regs_t* regs) {
    int opcode = (int)regs->rdi;

    switch (opcode) {
        case TEXT_PUTCHAR: {
            char text = (char)regs->rsi;
            putchar(text);
            return 0;
        }
        case TEXT_CLEAR: {
            clear();
            return 0;
        }
        case TEXT_SET_CURSOR: {
            set_cursor((uint32_t)regs->rsi, (uint32_t)regs->rdx);
            return 0;
        }
        case TEXT_DRAW_PIXEL: {
            fb_draw_pixel((uint32_t)regs->rsi, (uint32_t)regs->rdx,
                          (uint32_t)regs->r10);
            return 0;
        }
        case TEXT_DRAW_RECT: {
            fb_draw_rect((uint32_t)regs->rsi, (uint32_t)regs->rdx,
                         (uint32_t)regs->rcx, (uint32_t)regs->r10,
                         (uint32_t)regs->r8);
            return 0;
        }
        case TEXT_GET_FB_INFO: {
            struct fb_info {
                uint64_t width;
                uint64_t height;
                uint16_t bpp;
            } info = {fb_width(), fb_height(), fb_bpp()};
            return copy_to_user((void*)regs->rsi, &info, sizeof(info)) ? 0 : (uint64_t)-3;
        }

        case TEXT_INPUT: {
            char* prompt_addr = (char*)regs->rsi;
            char* buffer_addr = (char*)regs->rdx;
            size_t max = (size_t)regs->r10;

            char buffer[4096];
            char prompt[2048];

            if (max == 0) {
                return 0;
            }
            if (max > sizeof(buffer)) {
                max = sizeof(buffer);
            }

            if (!is_valid_user_ptr(buffer_addr, max)) {
                sprintf("\033[91mBAD.\033[0m\n");
                return (uint64_t)-1;
            }

            if (!copy_str_from_user(prompt, prompt_addr, sizeof(prompt))) {
                sprintf("\033[91mBAD.\033[0m\n");
                return (uint64_t)-1;
            }

            size_t val = input(prompt, buffer, max);

            if (!copy_to_user(buffer_addr, buffer, val + 1)) {
                sprintf("\033[91mBAD.\033[0m\n");
                return (uint64_t)-1;
            }

            return (uint64_t)val;
        }

        default: {
            sprintf("[text_syscall] bad opcode=%d\n", opcode);
            return (uint64_t)-1;
        }
    }
}

#endif