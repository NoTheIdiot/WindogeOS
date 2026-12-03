#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <io.h>
#include <limine.h>
#include <dogeio.h>

#ifndef PAGE_SIZE
#define PAGE_SIZE 4096U
#endif

#ifndef BLOCK_SIZE
#define BLOCK_SIZE 512U
#endif

#ifndef AHCI_MAX_PORTS
#define AHCI_MAX_PORTS 32U
#endif

#ifndef DRIVE_NONE
#define DRIVE_NONE 0
#endif

#ifndef DRIVE_SATA
#define DRIVE_SATA 1
#endif

#ifndef DRIVE_NVME
#define DRIVE_NVME 2
#endif

typedef struct {
    drive_type_t type;
    uint8_t      port_or_nsid;
    uint64_t     sector_count;
} drive_info_t;

static drive_info_t g_drive = {
    .type = DRIVE_NONE,
    .port_or_nsid = 0,
    .sector_count = 0
};

static uintptr_t g_nvme_sec_phys = 0;
static uint8_t  *g_nvme_sec_virt = NULL;

int storage_select_drive(uintptr_t ecam_base_addr, uint64_t nvme_bar0, uint64_t nvme_bar1) {
    (void)ecam_base_addr;

    ata_probe_devices();

    for (uint8_t port = 0; port < (uint8_t)AHCI_MAX_PORTS; port++) {
        if (ata_drive_present(port)) {
            ata_select_drive(port);
            g_drive.type = DRIVE_SATA;
            g_drive.port_or_nsid = port;
            g_drive.sector_count = ata_drive_sector_count(port);
            printf("[STORAGE] Active drive = SATA port %u (sectors=%llu)\n",
                   port, (unsigned long long)g_drive.sector_count);
            return 0;
        }
    }

    if (nvme_bar0 != 0 || nvme_bar1 != 0) {
        if (!g_nvme_sec_virt) {
            uint64_t phys = alloc_page();
            if (phys) {
                void *virt = map_kernel_mmio(phys, PAGE_SIZE);
                if (virt) {
                    memset(virt, 0, PAGE_SIZE);
                    g_nvme_sec_phys = (uintptr_t)phys;
                    g_nvme_sec_virt = (uint8_t *)virt;
                }
            }
        }

        if (init_nvme(nvme_bar0, nvme_bar1) == 0 && g_nvme_sec_virt != NULL) {
            g_drive.type = DRIVE_NVME;
            g_drive.port_or_nsid = 1U;
            g_drive.sector_count = 0;
            printf("[STORAGE] Active drive = NVMe NSID 1\n");
            return 0;
        }
    }

    g_drive.type = DRIVE_NONE;
    g_drive.port_or_nsid = 0;
    g_drive.sector_count = 0;
    printf("[STORAGE] No SATA or NVMe drive available.\n");
    return -1;
}

drive_type_t storage_drive_type(void) {
    return g_drive.type;
}

int storage_read_sector(uint64_t lba, uint8_t *buffer) {
    if (!buffer) return -1;

    if (g_drive.type == DRIVE_SATA) {
        return ata_read_sector(g_drive.port_or_nsid, lba, buffer);
    }

    if (g_drive.type == DRIVE_NVME) {
        if (!g_nvme_sec_virt || !g_nvme_sec_phys) return -1;
        if (!nvme_read(lba, 1U, (uint64_t)g_nvme_sec_phys)) return -1;
        memcpy(buffer, g_nvme_sec_virt, BLOCK_SIZE);
        return 0;
    }

    return -1;
}

int storage_write_sector(uint64_t lba, const uint8_t *buffer) {
    if (!buffer) return -1;

    if (g_drive.type == DRIVE_SATA) {
        return ata_write_sector(g_drive.port_or_nsid, lba, buffer);
    }

    if (g_drive.type == DRIVE_NVME) {
        if (!g_nvme_sec_virt || !g_nvme_sec_phys) return -1;
        memset(g_nvme_sec_virt, 0, PAGE_SIZE);
        memcpy(g_nvme_sec_virt, buffer, BLOCK_SIZE);
        return nvme_write(lba, 1U, (uint64_t)g_nvme_sec_phys) ? 0 : -1;
    }

    return -1;
}