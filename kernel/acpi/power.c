#include <io.h>
#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <string.h>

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
    uint8_t    pm1a_event_length;
    uint8_t    pm1b_event_length;
    uint8_t    pm1a_control_length;
    uint8_t    pm1b_control_length;
    uint8_t    pm2_control_length;
    uint8_t    pm_timer_length;
    uint8_t    gpe0_length;
    uint8_t    gpe1_length;
    uint8_t    gpe1_base;
    uint8_t    cst_control;
    uint16_t   c2_latency;
    uint16_t   c3_latency;
    uint16_t   flush_size;
    uint16_t   flush_stride;
    uint8_t    duty_offset;
    uint8_t    duty_width;
    uint8_t    day_alarm;
    uint8_t    month_alarm;
    uint8_t    century;
    uint16_t   iapc_boot_arch;
    uint8_t    reserved2;
    uint32_t   flags;
    uint8_t    reset_reg[12];
    uint8_t    reset_value;
    uint16_t   arm_boot_arch;
    uint8_t    fadt_minor_version;
    uint64_t   x_firmware_ctrl;
    uint64_t   x_dsdt;
} acpi_fadt_t;

/* Intel GPU backlight PWM registers (BAR0 MMIO) */
#define INTEL_BLC_PWM_CTL_GEN9   0xC8254u
#define INTEL_BLC_PWM_FREQ_GEN9  0xC8250u
#define INTEL_BLC_PWM_CTL_LEG    0x61254u
#define INTEL_BLC_PWM_FREQ_LEG   0x61250u

static uint8_t            g_brightness_pct = 100u;
static volatile uint8_t  *g_intel_gfx_mmio = NULL;
static uint32_t           g_blc_ctl_reg = 0u;
static uint32_t           g_blc_freq_reg = 0u;
static bool               g_blc_probed = false;

static void *acpi_map_range(uint64_t phys, size_t len) {
    if (len == 0) {
        return NULL;
    }
    uint64_t aligned_phys = ALIGN_DOWN(phys, PAGE_SIZE);
    size_t offset = (size_t)(phys - aligned_phys);
    size_t map_len = ALIGN_UP(offset + len, PAGE_SIZE);
    uint8_t *base = (uint8_t *)map_kernel_mmio(aligned_phys, map_len);
    if (!base) {
        return NULL;
    }
    return base + offset;
}

static uint8_t sum_bytes(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    return sum;
}

static bool rsdp_valid(const acpi_rsdp_t *rsdp) {
    if (!rsdp || memcmp(rsdp->signature, "RSD PTR ", 8) != 0) {
        return false;
    }
    if (sum_bytes(rsdp, 20) != 0) {
        return false;
    }
    if (rsdp->revision >= 2 && rsdp->length >= sizeof(acpi_rsdp_t) && rsdp->length <= 4096) {
        if (sum_bytes(rsdp, rsdp->length) != 0) {
            return false;
        }
    }
    return true;
}

static acpi_rsdp_t *scan_rsdp_range(uint64_t start_phys, uint64_t end_phys) {
    for (uint64_t phys = start_phys; phys < end_phys; phys += 16) {
        acpi_rsdp_t *cand = (acpi_rsdp_t *)acpi_map_range(phys, sizeof(acpi_rsdp_t));
        if (cand && rsdp_valid(cand)) {
            return cand;
        }
    }
    return NULL;
}

static acpi_rsdp_t *find_rsdp(void) {
    uint16_t *ebda_seg_ptr = (uint16_t *)acpi_map_range(0x040E, sizeof(uint16_t));
    if (ebda_seg_ptr) {
        uint64_t ebda_phys = (uint64_t)(*ebda_seg_ptr) << 4;
        if (ebda_phys >= 0x80000 && ebda_phys < 0xA0000) {
            acpi_rsdp_t *found = scan_rsdp_range(ebda_phys, ebda_phys + 0x400);
            if (found) {
                return found;
            }
        }
    }

    return scan_rsdp_range(0xE0000, 0x100000);
}

static acpi_sdt_t *map_sdt(uint64_t phys) {
    if (phys == 0) {
        return NULL;
    }
    acpi_sdt_t *hdr = (acpi_sdt_t *)acpi_map_range(phys, sizeof(acpi_sdt_t));
    if (!hdr) {
        return NULL;
    }
    uint32_t len = hdr->length;
    if (len < sizeof(acpi_sdt_t) || len > (16u * 1024u * 1024u)) {
        return NULL;
    }

    acpi_sdt_t *full = (acpi_sdt_t *)acpi_map_range(phys, len);
    if (!full || sum_bytes(full, len) != 0) {
        return NULL;
    }
    return full;
}

static bool parse_s5_aml(const uint8_t *aml, size_t len, uint16_t *slp_typa, uint16_t *slp_typb) {
    if (!aml || len < 8 || !slp_typa || !slp_typb) {
        return false;
    }

    for (size_t i = 0; i + 6 < len; i++) {
        if (memcmp(&aml[i], "_S5_", 4) != 0) {
            continue;
        }
        size_t pos = i + 4;

        if (pos >= len || aml[pos] != 0x12) {
            continue;
        }
        pos++;

        if (pos >= len) {
            return false;
        }
        uint8_t lead = aml[pos];
        uint8_t pkg_len_bytes = (uint8_t)(1 + ((lead >> 6) & 0x03));
        if (pos + pkg_len_bytes >= len) {
            return false;
        }
        pos += pkg_len_bytes;

        pos++; // NumElements
        if (pos >= len) {
            return false;
        }

        uint8_t val_a = 0;
        if (aml[pos] == 0x0A) {
            if (pos + 1 >= len) return false;
            val_a = aml[pos + 1];
            pos += 2;
        } else if (aml[pos] == 0x00) {
            val_a = 0;
            pos += 1;
        } else if (aml[pos] == 0x01) {
            val_a = 1;
            pos += 1;
        } else {
            val_a = aml[pos];
            pos += 1;
        }

        uint8_t val_b = 0;
        if (pos < len) {
            if (aml[pos] == 0x0A) {
                if (pos + 1 >= len) return false;
                val_b = aml[pos + 1];
            } else if (aml[pos] == 0x00) {
                val_b = 0;
            } else if (aml[pos] == 0x01) {
                val_b = 1;
            } else {
                val_b = aml[pos];
            }
        }

        *slp_typa = (uint16_t)((val_a & 0x07u) << 10);
        *slp_typb = (uint16_t)((val_b & 0x07u) << 10);
        return true;
    }

    return false;
}

static void spin_delay(volatile uint32_t cycles) {
    while (cycles--) {
        asm volatile ("nop");
    }
}

static void probe_intel_backlight(void) {
    if (g_blc_probed) {
        return;
    }
    g_blc_probed = true;

    uint32_t id = pci_read_32(0u, 2u, 0u, 0x00u);
    if (id == 0xFFFFFFFFu) {
        return;
    }
    uint16_t vendor = (uint16_t)(id & 0xFFFFu);
    if (vendor != 0x8086u) {
        return;
    }

    pci_enable_device(0u, 2u, 0u);
    pci_bar_t bar0 = pci_get_bar(0u, 2u, 0u, 0u);
    if (bar0.address == 0u || !bar0.is_mmio) {
        return;
    }

    void *virt = map_kernel_mmio(bar0.address, 0x100000u);
    if (!virt) {
        return;
    }
    g_intel_gfx_mmio = (volatile uint8_t *)virt;

    uint32_t gen9_freq = mmio_read32((uintptr_t)(g_intel_gfx_mmio + INTEL_BLC_PWM_FREQ_GEN9));
    uint32_t gen9_ctl  = mmio_read32((uintptr_t)(g_intel_gfx_mmio + INTEL_BLC_PWM_CTL_GEN9));
    if ((gen9_freq & 0xFFFFu) != 0u || (gen9_ctl & (1u << 31)) != 0u) {
        g_blc_freq_reg = INTEL_BLC_PWM_FREQ_GEN9;
        g_blc_ctl_reg  = INTEL_BLC_PWM_CTL_GEN9;
        return;
    }

    uint32_t leg_freq = mmio_read32((uintptr_t)(g_intel_gfx_mmio + INTEL_BLC_PWM_FREQ_LEG));
    uint32_t leg_ctl  = mmio_read32((uintptr_t)(g_intel_gfx_mmio + INTEL_BLC_PWM_CTL_LEG));
    if ((leg_freq >> 16) != 0u || (leg_ctl & (1u << 31)) != 0u) {
        g_blc_freq_reg = INTEL_BLC_PWM_FREQ_LEG;
        g_blc_ctl_reg  = INTEL_BLC_PWM_CTL_LEG;
        return;
    }

    g_intel_gfx_mmio = NULL;
}

void set_brightness(uint8_t percent) {
    if (percent > 100u) {
        percent = 100u;
    }
    g_brightness_pct = percent;

    probe_intel_backlight();
    if (g_intel_gfx_mmio && g_blc_ctl_reg != 0u && g_blc_freq_reg != 0u) {
        uint32_t freq_reg_val = mmio_read32((uintptr_t)(g_intel_gfx_mmio + g_blc_freq_reg));
        uint32_t max_duty = (g_blc_freq_reg == INTEL_BLC_PWM_FREQ_GEN9)
            ? (freq_reg_val & 0xFFFFu)
            : ((freq_reg_val >> 16) & 0xFFFFu);

        if (max_duty > 0u) {
            uint32_t duty = (max_duty * (uint32_t)percent) / 100u;
            uint32_t ctl = mmio_read32((uintptr_t)(g_intel_gfx_mmio + g_blc_ctl_reg));
            ctl &= ~0xFFFFu;
            ctl |= (duty & 0xFFFFu);
            if (percent > 0u) {
                ctl |= (1u << 31);
            }
            mmio_write32((uintptr_t)(g_intel_gfx_mmio + g_blc_ctl_reg), ctl);
        }
    }
}

uint8_t get_brightness(void) {
    return g_brightness_pct;
}

void brightness_up(uint8_t step) {
    if (step == 0u) step = 10u;
    uint16_t next = (uint16_t)g_brightness_pct + (uint16_t)step;
    set_brightness(next > 100u ? 100u : (uint8_t)next);
}

void brightness_down(uint8_t step) {
    if (step == 0u) step = 10u;
    if (step >= g_brightness_pct) {
        set_brightness(0u);
    } else {
        set_brightness((uint8_t)(g_brightness_pct - step));
    }
}

void reboot(void) {
    asm volatile ("cli");

    outb(0xCF9, 0x06);
    spin_delay(50000);

    uint8_t status;
    int timeout = 100000;
    do {
        status = inb(0x64);
    } while ((status & 0x02) && --timeout > 0);
    outb(0x64, 0xFE);

    spin_delay(50000);
    halt();
}

void shutdown(void) {
    asm volatile ("cli");

    acpi_rsdp_t *rsdp = find_rsdp();
    if (!rsdp) {
        halt();
    }

    acpi_sdt_t *root = NULL;
    bool use_xsdt = false;

    if (rsdp->revision >= 2 && rsdp->xsdt_addr != 0) {
        root = map_sdt(rsdp->xsdt_addr);
        if (root && memcmp(root->signature, "XSDT", 4) == 0) {
            use_xsdt = true;
        } else {
            root = NULL;
        }
    }

    if (!root && rsdp->rsdt_addr != 0) {
        root = map_sdt(rsdp->rsdt_addr);
        if (root && memcmp(root->signature, "RSDT", 4) != 0) {
            root = NULL;
        }
    }

    if (!root) {
        halt();
    }

    size_t entry_size = use_xsdt ? sizeof(uint64_t) : sizeof(uint32_t);
    size_t body_len = (root->length > sizeof(acpi_sdt_t))
        ? (size_t)(root->length - sizeof(acpi_sdt_t))
        : 0;
    size_t entries = body_len / entry_size;
    const uint8_t *table_ptrs = (const uint8_t *)root + sizeof(acpi_sdt_t);

    for (size_t i = 0; i < entries; i++) {
        uint64_t entry_phys = 0;
        if (use_xsdt) {
            memcpy(&entry_phys, table_ptrs + i * sizeof(uint64_t), sizeof(uint64_t));
        } else {
            uint32_t p32 = 0;
            memcpy(&p32, table_ptrs + i * sizeof(uint32_t), sizeof(uint32_t));
            entry_phys = p32;
        }

        acpi_sdt_t *hdr = map_sdt(entry_phys);
        if (!hdr) {
            continue;
        }

        if (memcmp(hdr->signature, "FACP", 4) == 0 && hdr->length >= 116) {
            acpi_fadt_t *fadt = (acpi_fadt_t *)hdr;

            uint64_t dsdt_phys = fadt->dsdt;
            if (fadt->header.length >= 148 && fadt->x_dsdt != 0) {
                dsdt_phys = fadt->x_dsdt;
            }

            if (fadt->smi_command_port != 0 && fadt->acpi_enable != 0 && fadt->pm1a_control_block != 0) {
                if ((inw((uint16_t)fadt->pm1a_control_block) & 1u) == 0) {
                    outb((uint16_t)fadt->smi_command_port, fadt->acpi_enable);
                    spin_delay(100000);
                }
            }

            acpi_sdt_t *dsdt = map_sdt(dsdt_phys);
            if (dsdt && dsdt->length > sizeof(acpi_sdt_t)) {
                const uint8_t *aml = (const uint8_t *)dsdt + sizeof(acpi_sdt_t);
                size_t aml_len = (size_t)(dsdt->length - sizeof(acpi_sdt_t));

                uint16_t slp_typa = 0;
                uint16_t slp_typb = 0;
                if (parse_s5_aml(aml, aml_len, &slp_typa, &slp_typb) && fadt->pm1a_control_block != 0) {
                    uint16_t pm1a = inw((uint16_t)fadt->pm1a_control_block);
                    pm1a &= (uint16_t)~((0x7u << 10) | (1u << 13));
                    pm1a |= (uint16_t)(slp_typa | (1u << 13));
                    outw((uint16_t)fadt->pm1a_control_block, pm1a);

                    if (fadt->pm1b_control_block != 0) {
                        uint16_t pm1b = inw((uint16_t)fadt->pm1b_control_block);
                        pm1b &= (uint16_t)~((0x7u << 10) | (1u << 13));
                        pm1b |= (uint16_t)(slp_typb | (1u << 13));
                        outw((uint16_t)fadt->pm1b_control_block, pm1b);
                    }

                    spin_delay(200000);
                }
            }
        }
    }

    halt();
}