#ifndef IO_H
#define IO_H

#include <stdint.h>
#include <stddef.h>
#include <bool.h>

static inline uint8_t inb(uint16_t port) {
#if defined(__x86_64__) || defined(__i386__)
    uint8_t ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
#elif defined(__aarch64__) || defined(_M_ARM64)
    (void)port;
    return 0;
#else
    (void)port;
    return 0;
#endif
}

static inline void outb(uint16_t port, uint8_t val) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
#elif defined(__aarch64__) || defined(_M_ARM64)
    (void)port;
    (void)val;
#else
    (void)port;
    (void)val;
#endif
}

static inline uint16_t inw(uint16_t port) {
#if defined(__x86_64__) || defined(__i386__)
    uint16_t result;
    __asm__ volatile ("inw %1, %0" : "=a"(result) : "Nd"(port));
    return result;
#elif defined(__aarch64__) || defined(_M_ARM64)
    (void)port;
    return 0;
#else
    (void)port;
    return 0;
#endif
}

static inline void outw(uint16_t port, uint16_t data) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile ("outw %0, %1" : : "a"(data), "Nd"(port));
#elif defined(__aarch64__) || defined(_M_ARM64)
    (void)port;
    (void)data;
#else
    (void)port;
    (void)data;
#endif
}

static inline void outsw(unsigned short port, const void *addr, unsigned long count) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile (
        "rep outsw"
        : "+S" (addr), "+c" (count)
        : "d" (port)
        : "memory"
    );
#elif defined(__aarch64__) || defined(_M_ARM64)
    (void)port;
    (void)addr;
    (void)count;
#else
    (void)port;
    (void)addr;
    (void)count;
#endif
}

static inline void insw(unsigned short port, void *addr, unsigned long count) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile (
        "rep insw"
        : "+D" (addr), "+c" (count)
        : "d" (port)
        : "memory"
    );
#elif defined(__aarch64__) || defined(_M_ARM64)
    (void)port;
    (void)addr;
    (void)count;
#else
    (void)port;
    (void)addr;
    (void)count;
#endif
}

static inline void outl(uintptr_t addr, uint32_t val) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"((uint16_t)addr));
#elif defined(__aarch64__) || defined(__arm__)
#if defined(__aarch64__)
    __asm__ volatile ("dsb sy" ::: "memory");
#else
    __asm__ volatile ("dsb" ::: "memory");
#endif
    *(volatile uint32_t *)addr = val;
#if defined(__aarch64__)
    __asm__ volatile ("dsb sy" ::: "memory");
#else
    __asm__ volatile ("dsb" ::: "memory");
#endif
#endif
}

static inline uint32_t inl(uintptr_t addr) {
#if defined(__x86_64__) || defined (__i386__)
    uint32_t ret;
    __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"((uint16_t)addr));
    return ret;
#elif defined(__aarch64__) || defined(__arm__)
    uint32_t val = *(volatile uint32_t *)addr;
#if defined(__aarch64__)
    __asm__ volatile ("dmb sy" ::: "memory");
#else
    __asm__ volatile ("dmb" ::: "memory");
#endif
    return val;
#endif
}

static inline void io_barrier(void) {
#if defined(__x86_64__) || defined(__i386__)
    __asm__ volatile ("mfence" ::: "memory");
#elif defined(__aarch64__) || defined(_M_ARM64)
    __asm__ volatile ("dsb sy" ::: "memory");
#else
    __asm__ volatile ("" ::: "memory");
#endif
}

static inline uint8_t mmio_read8(uintptr_t addr) {
    uint8_t ret = *(volatile uint8_t *)addr;
    io_barrier();
    return ret;
}

static inline void mmio_write8(uintptr_t addr, uint8_t val) {
    *(volatile uint8_t *)addr = val;
    io_barrier();
}

static inline uint16_t mmio_read16(uintptr_t addr) {
    uint16_t ret = *(volatile uint16_t *)addr;
    io_barrier();
    return ret;
}

static inline void mmio_write16(uintptr_t addr, uint16_t val) {
    *(volatile uint16_t *)addr = val;
    io_barrier();
}

static inline uint32_t mmio_read32(uintptr_t addr) {
    uint32_t ret = *(volatile uint32_t *)addr;
    io_barrier();
    return ret;
}

static inline void mmio_write32(uintptr_t addr, uint32_t val) {
    *(volatile uint32_t *)addr = val;
    io_barrier();
}

static inline uint64_t mmio_read64(uintptr_t addr) {
    uint64_t ret = *(volatile uint64_t *)addr;
    io_barrier();
    return ret;
}

static inline void mmio_write64(uintptr_t addr, uint64_t val) {
    *(volatile uint64_t *)addr = val;
    io_barrier();
}

static inline void mmio_read_buffer32(uintptr_t addr, uint32_t *buffer, size_t count) {
    volatile uint32_t *port = (volatile uint32_t *)addr;
    for (size_t i = 0; i < count; i++) {
        buffer[i] = *port;
    }
    io_barrier();
}

static inline void mmio_write_buffer32(uintptr_t addr, const uint32_t *buffer, size_t count) {
    volatile uint32_t *port = (volatile uint32_t *)addr;
    for (size_t i = 0; i < count; i++) {
        *port = buffer[i];
    }
    io_barrier();
}

static inline void cli(void) {
    __asm__ volatile ("cli");
}

static inline void sti(void) {
    __asm__ volatile ("sti");
}

static inline void nop(void) {
    __asm__ volatile ("nop");
}

static inline void ltr(uint16_t selector) {
    __asm__ __volatile__("ltr %0" : : "r"(selector));
}

static inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t val) {
    uint32_t lo = (uint32_t)val;
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ volatile ("wrmsr" : : "a"(lo), "d"(hi), "c"(msr));
}

static inline uint64_t read_cr3(void) {
    uint64_t cr3;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3));
    return cr3;
}

static inline void write_cr3(uint64_t cr3) {
    __asm__ volatile ("mov %0, %%cr3" :: "r"(cr3) : "memory");
}

static inline void invlpg(uint64_t vaddr) {
    __asm__ volatile ("invlpg (%0)" :: "r"(vaddr) : "memory");
}

static inline void cpuid(uint32_t leaf, uint32_t *eax, uint32_t *edx) {
    uint32_t ebx, ecx;
    __asm__ volatile (
        "cpuid"
        : "=a"(*eax), "=b"(ebx), "=c"(ecx), "=d"(*edx)
        : "a"(leaf)
    );
}

static inline void halt(void) {
    for (;;) {
#if defined (__x86_64__) || defined (__i386__)
        asm volatile ("cli; hlt");
#elif defined (__aarch64__) || defined (__riscv)
        asm volatile ("wfi");
// i wonder why im including loongarch64
#elif defined (__loongarch64)
        asm volatile ("idle 0");
#endif
    }
}

static inline uint64_t get_cr3(void) {
    uint64_t cr3;
    __asm__ __volatile__ (
        "mov %%cr3, %0"
        : "=r" (cr3)
    );
    return cr3;
}

static inline void set_cr3(uint64_t val) {
    __asm__ __volatile__ (
        "mov %0, %%cr3"
        : 
        : "r" (val)
        : "memory"
    );
}

void     pcie_init_system(uint64_t v_addr, uint8_t start_bus, uint8_t end_bus);
void     init_pcie(void);
uint32_t pcie_read32(uint8_t bus, uint8_t device, uint8_t function, uint16_t reg_offset);
void     pcie_write32(uint8_t bus, uint8_t device, uint8_t function, uint16_t reg_offset, uint32_t value);

typedef struct {
    uint64_t address;
    uint64_t size;
    bool is_mmio;
    bool is_64bit;
} pci_bar_t;

void init_pci_ecam(uintptr_t rsdp_phys_addr);

uint32_t pci_read_32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);
void     pci_write_32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset, uint32_t val);
uint16_t pci_read_16(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);
uint8_t  pci_read_8(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);

void      pci_enable_device(uint8_t bus, uint8_t slot, uint8_t func);
pci_bar_t pci_get_bar(uint8_t bus, uint8_t slot, uint8_t func, uint8_t bar_index);
bool      pci_find_ahci(uint8_t *out_bus, uint8_t *out_slot, uint8_t *out_func, uint64_t *out_bar5_phys);

#endif