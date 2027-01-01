#ifndef NET_SYSCALL_H
#define NET_SYSCALL_H

#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <syscalls.h>
#include "syscallc.h"

static inline uint64_t syscall_net(syscall_regs_t *regs) {
    uint32_t op = (uint32_t)regs->rdi;

    switch (op) {
        case NET_DNS_RESOLVE: {
            char host[256];
            uint8_t ip[4];
            const char *host_addr = (const char *)regs->rsi;
            uint8_t *ip_addr = (uint8_t *)regs->rdx;

            if (!copy_str_from_user(host, host_addr, sizeof(host)) ||
                !is_valid_user_ptr(ip_addr, sizeof(ip))) {
                return (uint64_t)-3;
            }
            if (http.init() < 0) return (uint64_t)-1;
            if (http.resolve(host, ip) < 0) return (uint64_t)-1;
            if (!copy_to_user(ip_addr, ip, sizeof(ip))) return (uint64_t)-3;
            return 0;
        }

        case NET_HTTP_GET: {
            char host[256];
            char path[512];
            char response[4096];
            const char *host_addr = (const char *)regs->rsi;
            const char *path_addr = (const char *)regs->rdx;
            char *out_addr = (char *)regs->r10;
            size_t out_size = (size_t)regs->r8;

            if (out_size == 0) return 0;
            if (out_size > sizeof(response)) out_size = sizeof(response);
            if (!copy_str_from_user(host, host_addr, sizeof(host)) ||
                !copy_str_from_user(path, path_addr, sizeof(path)) ||
                !is_valid_user_ptr(out_addr, out_size)) {
                return (uint64_t)-3;
            }
            if (http.init() < 0) return (uint64_t)-1;
            int rc = http.get(host, path, response, out_size);
            if (rc < 0) return (uint64_t)-1;
            if (!copy_to_user(out_addr, response, (size_t)rc + 1)) {
                return (uint64_t)-3;
            }
            return (uint64_t)rc;
        }

        case NET_HTTPS_GET: {
            char host[256];
            char path[512];
            char response[4096];
            const char *host_addr = (const char *)regs->rsi;
            const char *path_addr = (const char *)regs->rdx;
            char *out_addr = (char *)regs->r10;
            size_t out_size = (size_t)regs->r8;

            if (out_size == 0) return 0;
            if (out_size > sizeof(response)) out_size = sizeof(response);
            if (!copy_str_from_user(host, host_addr, sizeof(host)) ||
                !copy_str_from_user(path, path_addr, sizeof(path)) ||
                !is_valid_user_ptr(out_addr, out_size)) {
                return (uint64_t)-3;
            }
            int rc = http.https_get(host, path, response, out_size);
            if (rc < 0) return (uint64_t)rc;
            if (!copy_to_user(out_addr, response, (size_t)rc + 1)) {
                return (uint64_t)-3;
            }
            return (uint64_t)rc;
        }

        case NET_INIT: {
            if (http.init() < 0) return (uint64_t)-1;
            return 0;
        }

        case NET_STATUS: {
            return http.init() < 0 ? (uint64_t)-1 : 0;
        }

        default:
            return (uint64_t)-2;
    }
}

#endif
