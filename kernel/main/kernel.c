#include <limine.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <io.h>
#include <fonts.h>
#include <string.h>
#include <dogeio.h>

#define WINDOGE_CONFIG_PATH ".windoge"
#define DEFAULT_SHELL_PATH "/programs/sh"
#define MAX_SHELL_PATH 128

#ifndef PCI_CONFIG_ADDR
#define PCI_CONFIG_ADDR 0xCF8U
#endif

#ifndef PCI_CONFIG_DATA
#define PCI_CONFIG_DATA 0xCFCU
#endif

extern int init_nvme(uint64_t nvme_bar0, uint64_t nvme_bar1);
extern int storage_select_drive(uintptr_t ecam_base_addr, uint64_t nvme_bar0, uint64_t nvme_bar1);

static void enter_user_directory(void) {
    char path[sizeof("/users/") + MAX_USERNAME];
    strcpy(path, "/users/");
    strcat(path, user_current_name());
    if (fs_chdir(path) != 0) {
        printf("[account] could not enter user directory: %s\n", path);
    }
}

__attribute__((used, section(".limine_requests_start")))
volatile uint64_t limine_request_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
volatile uint64_t limine_base_revision[] = LIMINE_BASE_REVISION(6);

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
volatile uint64_t limine_request_end_marker[] = LIMINE_REQUESTS_END_MARKER;

typedef struct __attribute__((packed)) {
    uint64_t kernel_stack;
    uint64_t user_stack_scratch;
} cpu_gs_t;

static cpu_gs_t bootstrap_cpu_gs;

void init_cpu_gs(uint64_t kernel_stack_top) {
    bootstrap_cpu_gs.kernel_stack = kernel_stack_top;
    bootstrap_cpu_gs.user_stack_scratch = 0;

    uint64_t gs_base = (uint64_t)&bootstrap_cpu_gs;
    __asm__ volatile (
        "wrmsr"
        :
        : "c" (0xC0000102),
          "a" ((uint32_t)(gs_base & 0xFFFFFFFF)),
          "d" ((uint32_t)(gs_base >> 32))
    );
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

static uint32_t pci_cfg_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t addr = 0x80000000U
                  | ((uint32_t)bus << 16)
                  | ((uint32_t)slot << 11)
                  | ((uint32_t)func << 8)
                  | ((uint32_t)offset & 0xFCU);
    outl(PCI_CONFIG_ADDR, addr);
    return inl(PCI_CONFIG_DATA);
}

static void pci_cfg_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = 0x80000000U
                  | ((uint32_t)bus << 16)
                  | ((uint32_t)slot << 11)
                  | ((uint32_t)func << 8)
                  | ((uint32_t)offset & 0xFCU);
    outl(PCI_CONFIG_ADDR, addr);
    outl(PCI_CONFIG_DATA, val);
}

static bool pci_find_nvme_bars(uint64_t *out_bar0, uint64_t *out_bar1) {
    if (out_bar0) *out_bar0 = 0;
    if (out_bar1) *out_bar1 = 0;

    for (uint16_t bus = 0; bus < 256U; bus++) {
        for (uint8_t slot = 0; slot < 32U; slot++) {
            uint32_t id = pci_cfg_read32((uint8_t)bus, slot, 0, 0x00);
            if ((id & 0xFFFFU) == 0xFFFFU) continue;

            uint32_t hdr = pci_cfg_read32((uint8_t)bus, slot, 0, 0x0C);
            uint8_t funcs = (hdr & 0x00800000U) ? 8U : 1U;

            for (uint8_t func = 0; func < funcs; func++) {
                uint32_t fid = pci_cfg_read32((uint8_t)bus, slot, func, 0x00);
                if ((fid & 0xFFFFU) == 0xFFFFU) continue;

                uint32_t class_rev = pci_cfg_read32((uint8_t)bus, slot, func, 0x08);
                uint8_t class_code = (class_rev >> 24) & 0xFFU;
                uint8_t subclass   = (class_rev >> 16) & 0xFFU;
                uint8_t prog_if    = (class_rev >> 8)  & 0xFFU;

                if (class_code == 0x01U && subclass == 0x08U && prog_if == 0x02U) {
                    uint32_t cmd = pci_cfg_read32((uint8_t)bus, slot, func, 0x04);
                    pci_cfg_write32((uint8_t)bus, slot, func, 0x04, cmd | 0x06U);

                    uint32_t bar0_raw = pci_cfg_read32((uint8_t)bus, slot, func, 0x10);
                    uint32_t bar1_raw = pci_cfg_read32((uint8_t)bus, slot, func, 0x14);

                    uint64_t bar0_addr = (uint64_t)(bar0_raw & ~0xFU);
                    uint64_t bar1_addr = 0;

                    if (((bar0_raw >> 1) & 0x3U) == 0x2U) {
                        bar0_addr |= ((uint64_t)bar1_raw << 32);
                    } else {
                        bar1_addr = (uint64_t)(bar1_raw & ~0xFU);
                    }

                    if (out_bar0) *out_bar0 = bar0_addr;
                    if (out_bar1) *out_bar1 = bar1_addr;
                    return true;
                }
            }
        }
    }
    return false;
}

static void init_nvme_subsystem(uint64_t *out_bar0, uint64_t *out_bar1) {
    uint64_t bar0 = 0;
    uint64_t bar1 = 0;

    if (pci_find_nvme_bars(&bar0, &bar1)) {
        if (init_nvme(bar0, bar1) != 0) {
            printf("[\033[91m bad \033[0m] NVMe init failed (BAR0=0x%llx BAR1=0x%llx)\n",
                   (unsigned long long)bar0, (unsigned long long)bar1);
        }
    }

    if (out_bar0) *out_bar0 = bar0;
    if (out_bar1) *out_bar1 = bar1;
}

static int save_default_shell_config(const char *shell_path) {
    char buf[MAX_SHELL_PATH + 16];
    const char *prefix = "shell=";
    size_t p_len = strlen(prefix);
    size_t s_len = strlen(shell_path);

    if (p_len + s_len + 2 >= sizeof(buf)) {
        return -1;
    }

    memcpy(buf, prefix, p_len);
    memcpy(buf + p_len, shell_path, s_len);
    buf[p_len + s_len] = '\n';
    buf[p_len + s_len + 1] = '\0';

    fs_create(WINDOGE_CONFIG_PATH);

    return fs_write(WINDOGE_CONFIG_PATH, buf, strlen(buf));
}

static void load_default_shell_config(char *out_shell, size_t out_size) {
    char buf[512];
    int bytes_read = 0;

    strncpy(out_shell, DEFAULT_SHELL_PATH, out_size - 1);
    out_shell[out_size - 1] = '\0';

    if (!fs_exists(WINDOGE_CONFIG_PATH)) {
        return;
    }

    bytes_read = fs_read(WINDOGE_CONFIG_PATH, buf, sizeof(buf) - 1);
    if (bytes_read <= 0) {
        return;
    }
    buf[bytes_read] = '\0';

    char *line = buf;
    while (*line != '\0') {
        char *next_line = line;
        while (*next_line != '\0' && *next_line != '\n' && *next_line != '\r') {
            next_line++;
        }
        if (*next_line != '\0') {
            *next_line = '\0';
            next_line++;
            while (*next_line == '\n' || *next_line == '\r') {
                next_line++;
            }
        }

        if (strncmp(line, "shell=", 6) == 0) {
            const char *val = line + 6;
            while (*val == ' ' || *val == '\t') {
                val++;
            }
            if (*val != '\0') {
                strncpy(out_shell, val, out_size - 1);
                out_shell[out_size - 1] = '\0';
                return;
            }
        }

        line = next_line;
    }
}

static void load_default_font_config(void) {
    char buf[512];
    int bytes_read = fs_read(WINDOGE_CONFIG_PATH, buf, sizeof(buf) - 1);
    if (bytes_read <= 0 || (size_t)bytes_read >= sizeof(buf)) {
        set_font(vga_text);
        return;
    }
    buf[bytes_read] = '\0';

    const uint8_t *font = vga_text;
    char *line = buf;
    while (*line != '\0') {
        char *next_line = line;
        while (*next_line != '\0' && *next_line != '\n' && *next_line != '\r') {
            next_line++;
        }
        if (*next_line != '\0') {
            *next_line++ = '\0';
            while (*next_line == '\n' || *next_line == '\r') {
                next_line++;
            }
        }

        if (strcmp(line, "font=terminus") == 0) {
            font = terminus;
        } else if (strcmp(line, "font=ubuntu_mono") == 0) {
            font = ubuntu_mono;
        } else if (strcmp(line, "font=tamzen") == 0) {
            font = tamzen;
        } else if (strcmp(line, "font=spleen") == 0) {
            font = spleen;
        } else if (strcmp(line, "font=vga_text") == 0) {
            font = vga_text;
        } else if (strcmp(line, "font=linuxFont") == 0) {
            font = linuxFont;
        }
        line = next_line;
    }
    set_font(font);
}

static void load_default_color_config(void) {
    char buf[512];
    int bytes_read = fs_read(WINDOGE_CONFIG_PATH, buf, sizeof(buf) - 1);
    if (bytes_read <= 0 || (size_t)bytes_read >= sizeof(buf)) {
        set_default_text_color(COLOR_GRAY);
        return;
    }
    buf[bytes_read] = '\0';

    uint32_t color = COLOR_GRAY;
    char *line = buf;
    while (*line != '\0') {
        char *next_line = line;
        while (*next_line != '\0' && *next_line != '\n' && *next_line != '\r') {
            next_line++;
        }
        if (*next_line != '\0') {
            *next_line++ = '\0';
            while (*next_line == '\n' || *next_line == '\r') {
                next_line++;
            }
        }

        if (strcmp(line, "color=red") == 0) {
            color = COLOR_RED;
        } else if (strcmp(line, "color=green") == 0) {
            color = COLOR_GREEN;
        } else if (strcmp(line, "color=yellow") == 0) {
            color = COLOR_YELLOW;
        } else if (strcmp(line, "color=blue") == 0) {
            color = COLOR_BLUE;
        } else if (strcmp(line, "color=magenta") == 0) {
            color = COLOR_MAGENTA;
        } else if (strcmp(line, "color=cyan") == 0) {
            color = COLOR_CYAN;
        } else if (strcmp(line, "color=white") == 0) {
            color = COLOR_WHITE;
        } else if (strcmp(line, "color=bright_black") == 0) {
            color = COLOR_BRIGHT_BLACK;
        } else if (strcmp(line, "color=bright_red") == 0) {
            color = COLOR_BRIGHT_RED;
        } else if (strcmp(line, "color=bright_green") == 0) {
            color = COLOR_BRIGHT_GREEN;
        } else if (strcmp(line, "color=bright_yellow") == 0) {
            color = COLOR_BRIGHT_YELLOW;
        } else if (strcmp(line, "color=bright_blue") == 0) {
            color = COLOR_BRIGHT_BLUE;
        } else if (strcmp(line, "color=bright_magenta") == 0) {
            color = COLOR_BRIGHT_MAGENTA;
        } else if (strcmp(line, "color=bright_cyan") == 0) {
            color = COLOR_BRIGHT_CYAN;
        } else if (strcmp(line, "color=bright_white") == 0) {
            color = COLOR_BRIGHT_WHITE;
        }
        line = next_line;
    }
    set_default_text_color(color);
}

static void prompt_default_shell(char *out_shell, size_t out_size) {
    char choice[MAX_SHELL_PATH];

    printf("\nDefault Shell Setup:\n");
    printf("  1) /system/dogeshell (default)\n");
    printf("  2) /programs/sh \n");
    input("Default shell [1]: ", choice, sizeof(choice));

    if (strcmp(choice, "2") == 0) {
        strncpy(out_shell, "/programs/sh", out_size - 1);
        out_shell[out_size - 1] = '\0';
    } else if (choice[0] == '\0' || strcmp(choice, "1") == 0) {
        strncpy(out_shell, "/system/dogeshell", out_size - 1);
        out_shell[out_size - 1] = '\0';
    } else {
        strncpy(out_shell, "/system/dogeshell", out_size - 1);
        out_shell[out_size - 1] = '\0';
    }
}

static void login_screen(void) {
    char username[MAX_USERNAME];
    char password[64];

    user_logout();

    while (1) {
        clear();
        printf("WindogeOS login\n");
        printf("Welcome back. Time: %s\n", get_time());

        input("Username: ", username, sizeof(username));
        input_masked("Password: ", password, sizeof(password), true);

        if (user_login(username, password) >= 0) {
            enter_user_directory();
            return;
        }

        printf("\n[\033[91m bad \033[0m] Invalid username or password. Press any key...\n");
        wait_for_next();
    }
}

static void create_account_setup(void) {
    char username[MAX_USERNAME];
    char password[64];
    char confirm[64];
    char selected_shell[MAX_SHELL_PATH];

    fs_create(WINDOGE_CONFIG_PATH);
    while (1) {
        clear();
        printf("WindogeOS Account Setup\nWelcome to WindogeOS setup. Create an account, select shell and thats it.\n\n");

        input("Username: ", username, sizeof(username));
        if (username[0] == '\0') {
            printf("\n[\033[91m bad \033[0m] Username cannot be empty. Press any key...\n");
            wait_for_next();
            continue;
        }

        input_masked("Password: ", password, sizeof(password), true);
        input_masked("Confirm password: ", confirm, sizeof(confirm), true);

        if (strcmp(password, confirm) != 0) {
            printf("\n[\033[91m bad \033[0m] Passwords do not match. Press any key...\n");
            wait_for_next();
            continue;
        }

        prompt_default_shell(selected_shell, sizeof(selected_shell));

        int rc = user_add(username, password, 1);
        if (rc < 0) {
            printf("\n[\033[91m bad \033[0m] Could not create account (rc=%d). Press any key...\n", rc);
            wait_for_next();
            continue;
        }

        if (user_login(username, password) < 0) {
            printf("\n[\033[91m bad \033[0m] Account created, but login failed. Press any key...\n");
            wait_for_next();
            continue;
        }
        enter_user_directory();

        if (save_default_shell_config(selected_shell) < 0) {
            printf("\n[\033[91m bad \033[0m] Warning: failed to save %s\n", WINDOGE_CONFIG_PATH);
        }

        return;
    }
}

extern bool usb_msc_present(void);
extern uint64_t usb_msc_sector_count(void);
extern int usb_msc_read_sector(uint64_t lba, uint8_t *buffer);
extern int usb_msc_write_sector(uint64_t lba, const uint8_t *buffer);

static void temp(void) {
    if (!usb_msc_present()) {
        printf("[usb-msc-test] no USB MSC device detected (skipping)\n");
        return;
    }

    uint64_t sectors = usb_msc_sector_count();
    printf("[usb-msc-test] MSC present, sectors=%llu\n", (unsigned long long)sectors);
    if (sectors == 0u) {
        printf("[usb-msc-test] FAIL: sector count is 0\n");
        return;
    }

    uint64_t test_lba = (sectors > 128u) ? 64u : (sectors - 1u);

    uint8_t orig[512];
    uint8_t pattern[512];
    uint8_t verify[512];

    if (usb_msc_read_sector(test_lba, orig) != 0) {
        printf("[usb-msc-test] FAIL: read LBA %llu failed\n", (unsigned long long)test_lba);
        return;
    }

    for (size_t i = 0; i < sizeof(pattern); i++) {
        pattern[i] = (uint8_t)((i * 13u + 0x5Au) & 0xFFu);
        verify[i] = 0u;
    }

    if (usb_msc_write_sector(test_lba, pattern) != 0) {
        printf("[usb-msc-test] FAIL: write LBA %llu failed\n", (unsigned long long)test_lba);
        return;
    }

    if (usb_msc_read_sector(test_lba, verify) != 0) {
        printf("[usb-msc-test] FAIL: readback LBA %llu failed\n", (unsigned long long)test_lba);
        (void)usb_msc_write_sector(test_lba, orig);
        return;
    }

    bool matched = true;
    for (size_t i = 0; i < sizeof(pattern); i++) {
        if (verify[i] != pattern[i]) {
            matched = false;
            break;
        }
    }
    int restore_rc = usb_msc_write_sector(test_lba, orig);

    if (!matched) {
        printf("[usb-msc-test] FAIL: readback mismatch at LBA %llu\n", (unsigned long long)test_lba);
        return;
    }

    printf("[usb-msc-test] PASS: write/read verified at LBA %llu (restore=%d)\n",
           (unsigned long long)test_lba, restore_rc);
}
extern void elf_sched_init(void);
void windoge(void) {
    enable_sse2();
    printf("Starting WindogeOS... [v0.5]\n");
    init_serial();
    init_gdt_tss();
    init_idt();
    init_fpu();
    enable_sse2();
    init_memory();
    if (!init_apic() || !init_apic_timer(32, 1)) {
        printf("[\033[91m bad \033[0m] APIC init failed\n");
        halt();
    }
    init_smp();
    uint64_t current_rsp;
    __asm__ volatile ("movq %%rsp, %0" : "=r"(current_rsp));
    init_cpu_gs(current_rsp);

    init_pcie();
    uint64_t nvme_bar0 = 0, nvme_bar1 = 0;
    init_nvme_subsystem(&nvme_bar0, &nvme_bar1);
    ata_probe_devices();
    if (storage_select_drive(0, nvme_bar0, nvme_bar1)) {
        printf("[\033[91m bad \033[0m] Drive initialization failed, try rebooting the machine.\n");
        halt();
    }
    init_keyboard();
    init_rtc_time();
    if (fs_mount()) {
        printf("[\033[91m bad \033[0m] Mount failed, hard drive may be failing, or try rebooting.\n");
        halt();
    }
    init_syscalls();
    elf_sched_init();
    
    start_network();
    load_default_font_config();
    load_default_color_config();

    sti();

    temp();
    printf("Testing networking\n");
    test_networking();
    halt();
    users_init();
    if (!fs_exists(WINDOGE_CONFIG_PATH)) {
        create_account_setup();
        reboot();
    } else {
        login_screen();
    }

    char default_shell[MAX_SHELL_PATH];
    load_default_shell_config(default_shell, sizeof(default_shell));

    clear();
    uint32_t shell_size;
    if (fs_get_size(default_shell, &shell_size) != 0) {
        printf("Failed to load shell: %s\n", default_shell);
        halt();
    }
    while (true) {
        run(default_shell, shell_size, 0, NULL);
    }
    halt();
}