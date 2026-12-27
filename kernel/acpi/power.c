#include <io.h>
#include <stdint.h>
#include <dogeio.h>
#include <string.h>
#include <limine.h>

extern uint64_t hhdm_offset;

extern volatile struct limine_rsdp_request rsdp_request;

typedef struct __attribute__((packed)) {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_addr;
    uint32_t length;
    uint64_t xsdt_addr;
    uint8_t  extended_checksum;
    uint8_t  reserved[3];
} acpi_rsdp_t;

typedef struct __attribute__((packed)) {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} acpi_sdt_t;

typedef struct __attribute__((packed)) {
    uint8_t  address_space;
    uint8_t  bit_width;
    uint8_t  bit_offset;
    uint8_t  access_size;
    uint64_t address;
} acpi_gas_t;

typedef struct __attribute__((packed)) {
    acpi_sdt_t header;
    uint32_t   firmware_ctrl;
    uint32_t   dsdt;
    uint8_t    reserved;
    uint8_t    preferred_pm_profile;
    uint16_t   sci_interrupt;
    uint32_t   smi_command_port;
    uint8_t    acpi_enable;
    uint8_t    acpi_disable;
    uint8_t    s4bios_req;
    uint8_t    pstate_control;
    uint32_t   pm1a_event_block;
    uint32_t   pm1b_event_block;
    uint32_t   pm1a_control_block;
    uint32_t   pm1b_control_block;
    uint32_t   pm2_control_block;
    uint32_t   pm_timer_block;
    uint32_t   gpe0_block;
    uint32_t   gpe1_block;
    uint8_t    pm1_event_length;
    uint8_t    pm1_control_length;
    uint8_t    pm2_control_length;
    uint8_t    pm_timer_length;
    uint8_t    gpe0_length;
    uint8_t    gpe1_length;
    uint8_t    gpe1_base;
    uint8_t    cstate_control;
    uint16_t   worst_c2_latency;
    uint16_t   worst_c3_latency;
    uint16_t   flush_size;
    uint16_t   flush_stride;
    uint8_t    duty_offset;
    uint8_t    duty_width;
    uint8_t    day_alarm;
    uint8_t    month_alarm;
    uint8_t    century;
    uint16_t   boot_architecture_flags;
    uint8_t    reserved2;
    uint32_t   flags;
    acpi_gas_t reset_reg;
    uint8_t    reset_value;
} acpi_fadt_t;

// find the rsdp stack or idk exactly
static acpi_rsdp_t *find_rsdp(void) {
    if (rsdp_request.response == NULL || rsdp_request.response->address == NULL) {
        return NULL;
    }

    uintptr_t addr = (uintptr_t)rsdp_request.response->address;
    if (addr < hhdm_offset) {
        addr += hhdm_offset;
    }
    return (acpi_rsdp_t *)addr;
}

static acpi_fadt_t *find_fadt(void) {
    acpi_rsdp_t *rsdp = find_rsdp();
    if (rsdp != NULL) {
        acpi_sdt_t *rsdt = (acpi_sdt_t *)(hhdm_offset + rsdp->rsdt_addr);
        int entries = (rsdt->length - sizeof(acpi_sdt_t)) / 4;
        uint32_t *ptrs = (uint32_t *)((uintptr_t)rsdt + sizeof(acpi_sdt_t));

        for (int i = 0; i < entries; i++) {
            acpi_sdt_t *hdr = (acpi_sdt_t *)(hhdm_offset + ptrs[i]);
            if (memcmp(hdr->signature, "FACP", 4) == 0) {
                return (acpi_fadt_t *)hdr;
            }
        }
    }
    return NULL;
}

void reboot(void) {
    asm volatile ("cli");

    // kindly ask the system to reboot via guess what, MORE PORTS.
    // i wonder who invented all of these outb and inb
    acpi_fadt_t *fadt = find_fadt();
    if (fadt != NULL && fadt->header.revision >= 2 && (fadt->flags & (1 << 10))) {
        if (fadt->reset_reg.address_space == 1) {
            outb((uint16_t)fadt->reset_reg.address, fadt->reset_value);
        } else if (fadt->reset_reg.address_space == 0) {
            *(volatile uint8_t *)(hhdm_offset + fadt->reset_reg.address) = fadt->reset_value;
        }
    }

    // wait till it reboots or timeouts
    int timeout = 100000;
    while (--timeout > 0) {
        asm volatile ("pause");
    }

    // if it timeouts, loop forever.
    halt();
}

void shutdown(void) {
    // disable interrupts so nothing does wrong
    asm volatile ("cli");

    acpi_fadt_t *fadt = find_fadt();
    if (fadt != NULL) {
        acpi_sdt_t *dsdt = (acpi_sdt_t *)(hhdm_offset + fadt->dsdt);

        if (fadt->smi_command_port != 0 && fadt->acpi_enable != 0) {
            if ((inw(fadt->pm1a_control_block) & 1) == 0) {
                outb(fadt->smi_command_port, fadt->acpi_enable);
            }
        }

        uint8_t *s5 = (uint8_t *)dsdt + sizeof(acpi_sdt_t);
        uint8_t *end = (uint8_t *)dsdt + dsdt->length - 4;
        while (s5 < end) {
            if (memcmp(s5, "_S5_", 4) == 0) {
                s5 += 5;
                s5 += ((*s5 & 0xC0) >> 6) + 2;
                if (*s5 == 0x0A) s5++;
                uint16_t slp_typa = (*s5) << 10;
                s5++;
                if (*s5 == 0x0A) s5++;
                uint16_t slp_typb = (*s5) << 10;

                outw(fadt->pm1a_control_block, slp_typa | (1 << 13));
                if (fadt->pm1b_control_block != 0) {
                    outw(fadt->pm1b_control_block, slp_typb | (1 << 13));
                }
                break;
            }
            s5++;
        }
    }

    halt();
}

const acpi_table acpi = {
    .reboot = reboot,
    .shutdown = shutdown,
};
