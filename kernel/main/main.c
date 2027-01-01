#include <bool.h>
#include <stdint.h>
#include <stddef.h>
#include <dogeio.h>
#include <limine.h>

#ifndef GHC_AE
#define GHC_AE (1u << 31)
#endif
#ifndef GHC_IE
#define GHC_IE (1u << 1)
#endif

#ifndef PxCMD_ST
#define PxCMD_ST  (1u << 0)
#endif
#ifndef PxCMD_FRE
#define PxCMD_FRE (1u << 4)
#endif
#ifndef PxCMD_FR
#define PxCMD_FR  (1u << 14)
#endif
#ifndef PxCMD_CR
#define PxCMD_CR  (1u << 15)
#endif

#ifndef PORT_DET_PRESENT
#define PORT_DET_PRESENT 3u
#endif
#ifndef PORT_IPM_ACTIVE
#define PORT_IPM_ACTIVE  1u
#endif

#ifndef SATA_SIG_ATAPI
#define SATA_SIG_ATAPI 0xEB140101u
#endif
#ifndef SATA_SIG_SEMB
#define SATA_SIG_SEMB  0xC33C0101u
#endif
#ifndef SATA_SIG_PM
#define SATA_SIG_PM    0x96690101u
#endif

extern uint64_t hhdm_offset;

/* Limine requests */
__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t limine_requests_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
volatile struct limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST_ID,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID,
    .revision = 0
};

__attribute__((used, section(".limine_requests")))
volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID,
    .revision = 0
};

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

typedef struct {
    int found;
    uint64_t bar5_phys;
} ahci_pci_match_t;

static HBA_PORT *sata_port = NULL;
static inline void hcf(void) {
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

static inline void outl(uint16_t port, uint32_t val) {
    __asm__ volatile ("outl %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    __asm__ volatile ("inl %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
static uint32_t pci_cfg_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t addr = (1u << 31)
                  | ((uint32_t)bus << 16)
                  | ((uint32_t)(dev & 0x1Fu) << 11)
                  | ((uint32_t)(func & 0x07u) << 8)
                  | ((uint32_t)offset & 0xFCu);
    outl(0xCF8u, addr);
    return inl(0xCFCu);
}

static void pci_cfg_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = (1u << 31)
                  | ((uint32_t)bus << 16)
                  | ((uint32_t)(dev & 0x1Fu) << 11)
                  | ((uint32_t)(func & 0x07u) << 8)
                  | ((uint32_t)offset & 0xFCu);
    outl(0xCF8u, addr);
    outl(0xCFCu, val);
}

static ahci_pci_match_t find_ahci_controller(void) {
    ahci_pci_match_t match = { .found = 0, .bar5_phys = 0 };

    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint32_t id = pci_cfg_read32((uint8_t)bus, dev, func, 0x00u);
                if ((id & 0xFFFFu) == 0xFFFFu) {
                    if (func == 0) {
                        break;
                    }
                    continue;
                }

                uint32_t class_rev = pci_cfg_read32((uint8_t)bus, dev, func, 0x08u);
                uint8_t base_class = (uint8_t)((class_rev >> 24) & 0xFFu);
                uint8_t sub_class  = (uint8_t)((class_rev >> 16) & 0xFFu);
                uint8_t prog_if    = (uint8_t)((class_rev >> 8)  & 0xFFu);

                if (base_class == 0x01u && sub_class == 0x06u && prog_if == 0x01u) {
                    uint32_t cmd_status = pci_cfg_read32((uint8_t)bus, dev, func, 0x04u);
                    uint32_t new_cmd_status = (cmd_status & 0xFFFF0000u)
                                            | ((cmd_status & 0xFFFFu) | (1u << 1) | (1u << 2));
                    pci_cfg_write32((uint8_t)bus, dev, func, 0x04u, new_cmd_status);

                    uint32_t bar5 = pci_cfg_read32((uint8_t)bus, dev, func, 0x24u);
                    match.found = 1;
                    match.bar5_phys = (uint64_t)(bar5 & ~0xFu);
                    return match;
                }

                if (func == 0) {
                    uint32_t hdr = pci_cfg_read32((uint8_t)bus, dev, func, 0x0Cu);
                    uint8_t hdr_type = (uint8_t)((hdr >> 16) & 0xFFu);
                    if ((hdr_type & 0x80u) == 0) {
                        break;
                    }
                }
            }
        }
    }

    return match;
}

static void stop_port_dma(volatile HBA_PORT *port) {
    port->cmd &= ~PxCMD_ST;
    port->cmd &= ~PxCMD_FRE;

    while (((port->cmd & PxCMD_FR) != 0u) ||
           ((port->cmd & PxCMD_CR) != 0u)) {
    }
}

static void start_port_dma(volatile HBA_PORT *port) {
    while ((port->cmd & PxCMD_CR) != 0u) {
    }
    port->cmd |= PxCMD_FRE;
    port->cmd |= PxCMD_ST;
}

static int is_sata_device(volatile HBA_PORT *port) {
    uint32_t ssts = port->ssts;
    uint32_t det = ssts & 0x0Fu;
    uint32_t ipm = (ssts >> 8) & 0x0Fu;

    if (det != PORT_DET_PRESENT || ipm != PORT_IPM_ACTIVE) {
        return 0;
    }
    if (port->sig == SATA_SIG_ATAPI ||
        port->sig == SATA_SIG_SEMB  ||
        port->sig == SATA_SIG_PM) {
        return 0;
    }
    return 1;
}

static int setup_ahci_from_pages(void *abar_virt, HBA_PORT **out_port) {
    if (!abar_virt) {
        return -1;
    }

    HBA_MEM *hba = (HBA_MEM *)abar_virt;
    abar = hba;

    hba->ghc |= GHC_AE;
    hba->ghc |= GHC_IE;

    uint32_t pi = hba->pi;
    for (int port_no = 0; port_no < 32; port_no++) {
        if ((pi & (1u << port_no)) == 0u) {
            continue;
        }

        volatile HBA_PORT *port = &hba->ports[port_no];
        if (!is_sata_device(port)) {
            continue;
        }

        stop_port_dma(port);

        uint64_t clb_phys = page_allocate();
        uint64_t fb_phys  = page_allocate();
        uint64_t ct0_phys = page_allocate();
        uint64_t ct1_phys = page_allocate();
        if (!clb_phys || !fb_phys || !ct0_phys || !ct1_phys) {
            return -1;
        }

        port->clb  = (uint32_t)(clb_phys & 0xFFFFFFFFu);
        port->clbu = (uint32_t)(clb_phys >> 32);
        port->fb   = (uint32_t)(fb_phys & 0xFFFFFFFFu);
        port->fbu  = (uint32_t)(fb_phys >> 32);

        port->serr = 0xFFFFFFFFu;
        port->is   = 0xFFFFFFFFu;
        port->ie   = 0u;

        page_zero((uint8_t *)phys_to_virt(clb_phys));
        page_zero((uint8_t *)phys_to_virt(fb_phys));
        page_zero((uint8_t *)phys_to_virt(ct0_phys));
        page_zero((uint8_t *)phys_to_virt(ct1_phys));

        HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER *)phys_to_virt(clb_phys);
        for (uint32_t slot = 0u; slot < 32u; slot++) {
            uint64_t ct_phys = (slot < 16u)
                ? (ct0_phys + ((uint64_t)slot * 256ULL))
                : (ct1_phys + ((uint64_t)(slot - 16u) * 256ULL));

            cmdheader[slot].prdtl = 8u;
            cmdheader[slot].ctba  = (uint32_t)(ct_phys & 0xFFFFFFFFu);
            cmdheader[slot].ctbau = (uint32_t)(ct_phys >> 32);
        }

        start_port_dma(port);

        port->is = 0xFFFFFFFFu;
        port->ie = 0xFFFFFFFFu;

        if (out_port) {
            *out_port = (HBA_PORT *)port;
        }
        return 0;
    }

    return -1;
}

static void enable_sse2(void) {
    uint64_t cr0 = 0;
    uint64_t cr4 = 0;
    uint32_t mxcsr = 0x1F80U;

    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1ULL << 2);
    cr0 &= ~(1ULL << 3);
    cr0 |=  (1ULL << 1);
    __asm__ volatile ("mov %0, %%cr0" :: "r"(cr0) : "memory");

    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr4 |=  (1ULL << 9);
    cr4 |=  (1ULL << 10);
    __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4) : "memory");

    __asm__ volatile ("fninit");
    __asm__ volatile ("ldmxcsr %0" :: "m"(mxcsr) : "memory");
}

void init_nvme_subsystem(void)
{
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            uint32_t id = pci_read_32((uint8_t)bus, dev, 0, 0x00u);
            if ((id & 0xFFFFu) == 0xFFFFu) continue;

            uint32_t class_reg = pci_read_32((uint8_t)bus, dev, 0, 0x08u);
            uint8_t  prog_if   = (uint8_t)((class_reg >> 8) & 0xFFu);
            uint8_t  subclass  = (uint8_t)((class_reg >> 16) & 0xFFu);
            uint8_t  base_cls  = (uint8_t)((class_reg >> 24) & 0xFFu);

            if (base_cls == 0x01u && subclass == 0x08u && prog_if == 0x02u) {
                if (nvme.probe((uint8_t)bus, dev, 0) == 0) {
                    sprintf("NVMe probed at %02x:%02x.0\n", bus, dev);
                }
            }
        }
    }
}

extern ext2_fs_t boot_drive;

int init_filesystem(uint8_t drive_id) {
    if (ext2.auto_mount(&boot_drive, drive_id) < 0) {
        sprintf("\033[91m[fs] failed to auto-mount ext2 on drive %u\033[0m\n", drive_id);
        return -1;
    }

    sprintf("\033[92m[fs] mounted %s at LBA %llu (block_size=%u)\033[0m\n",
           ext2.name,
           (unsigned long long)boot_drive.part_lba,
           boot_drive.block_size);
    return 0;
}

int test_e1000e(void) {
    int fails = 0;

    int rc = e1000e.init();
    printf("[e1000e] init -> %d\n", rc);
    if (rc != 0) fails++;

    uint8_t dummy[16] = {0};
    int bad_ptr = e1000e.send(NULL, 16);
    int bad_len = e1000e.send(dummy, 0);
    printf("[e1000e] send(NULL) -> %d, send(0) -> %d\n", bad_ptr, bad_len);
    if (bad_ptr >= 0 || bad_len >= 0) fails++;

    uint8_t tx[60] = {
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0x52, 0x54, 0x00, 0x12, 0x34, 0x56,
        0x08, 0x06,
        0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01,
        0x52, 0x54, 0x00, 0x12, 0x34, 0x56,
        10, 0, 2, 15,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        10, 0, 2, 2
    };
    int sent = e1000e.send(tx, sizeof(tx));
    printf("[e1000e] send(arp) -> %d\n", sent);
    if (sent < 0) fails++;

    uint8_t rx[1518];
    int rx_len = 0;
    for (volatile int i = 0; i < 1000000; i++) {
        rx_len = e1000e.get(rx, sizeof(rx));
        if (rx_len > 0) break;
    }
    printf("[e1000e] get(rx) -> %d\n", rx_len);
    if (rx_len <= 0) fails++;

    printf("[e1000e] %s (%d failures)\n", fails == 0 ? "PASS" : "FAIL", fails);
    return fails;
}


void kernel_main(void) {
    enable_sse2();
    sprintf("=======================================================\n\
Booting WindogeOS, much wow.\n\
=======================================================\n");

    clear();
    init_gdt_tss();
    init_idt();
    init_memory();

    if (!init_apic() || !init_apic_timer(32, 1)) {
        printf("\033[91mWAPIC or APIC timer Initialization failed.\033[0m\n");
    }

    init_pcie();

    ahci_pci_match_t ahci_pci = find_ahci_controller();
    if (!ahci_pci.found || ahci_pci.bar5_phys == 0) {
        sprintf("No AHCI controller found on PCI bus\n");
        printf("Welcome to WindogeOS\n");
        hcf();
    }

    void *abar_virt = page_map_mmio(ahci_pci.bar5_phys, 2u * PAGE_SIZE);
    uint64_t scratch_phys = page_allocate();

    if (!abar_virt || !scratch_phys) {
        sprintf("Failed to map ABAR or allocate AHCI scratch page\n");
        printf("Welcome to WindogeOS\n");
        hcf();
    }

    page_zero((uint8_t *)phys_to_virt(scratch_phys));

    if (setup_ahci_from_pages(abar_virt, &sata_port) == 0 && sata_port != NULL) {
        uint8_t *scratch_virt = (uint8_t *)phys_to_virt(scratch_phys);
        if (ahci_read(sata_port, 0u, 0u, 1u, scratch_phys)) {
            sprintf("Boot signature: 0x%02x%02x\n", scratch_virt[510], scratch_virt[511]);
        }

        sata_register_drive(0, sata_port, scratch_virt, scratch_phys);
    } else {
        sprintf("No SATA port ready\n");
    }

    init_nvme_subsystem();
    sprintf("\033[96mNVME Initialized\n\033[0m");
    if (xhci.hid->init_keyboard() == -1) {
        printf("\033[91mKeyboard unable to be initialized.\033[0m\n");
    }

    printf("exist\n");
    int http_rc = http.init();
    sprintf("[http] init -> %d\n", http_rc);
    if (http_rc == 0) {
        sprintf("[http] initialized (port 80, DNS over UDP)\n");
    } else {
        sprintf("\033[91m[http] initialization failed\033[0m\n");
    }
    sprintf("[https] TLS 1.3 driver registered (X25519/ChaCha20-Poly1305)\n");
    sprintf("[https] usage: https_get(\"example.com\", \"/\", buffer, sizeof(buffer));\n");
    uint8_t test_ip[4];
    int dns_rc = http.resolve("10.0.2.2", test_ip);
    sprintf("[test] numeric DNS -> %d.%d.%d.%d rc=%d\n",
            test_ip[0], test_ip[1], test_ip[2], test_ip[3], dns_rc);
    init_syscalls();
    int please_work = init_filesystem(0);

    if (please_work != 0) {
        printf("\033[91mMount boot drive failed, try rebooting.\033[0m\n");
    }
    if (!fs.exists("/system")) {printf("shit\n");}
    char *assembler_argv[3] = {
        "/programs/asm.elf",
        "/programs/test.asm",
        "/programs/test.elf"
    };
    printf("\033[96m[main] testing tiny assembler\033[0m\n");
    if (run("/programs/asm.elf", 4194304, 3, assembler_argv) == 0) {
        printf("\033[96m[main] running assembled test ELF\033[0m\n");
        run("/programs/test.elf", 4194304, 0, NULL);
    } else {
        printf("\033[91m[main] tiny assembler failed\033[0m\n");
    }
    printf("\033[96m[main] starting multitasking smoke test\033[0m\n");
    run("/programs/multitask_parent.elf", 4194304, 0, NULL);
    run("/programs/test.elf", 32768, 0, NULL);

    printf("Welcome to WindogeOS\n");
    hcf();
}