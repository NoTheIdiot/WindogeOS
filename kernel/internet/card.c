#include <io.h>
#include <dogeio.h>

#define INTEL_VEND      0x8086
#define E1000E_DEV      0x10D3

#define REG_CTRL        0x0000
#define REG_STATUS      0x0008
#define REG_EERD        0x0014
#define REG_ICR         0x00C0
#define REG_IMS         0x00D0
#define REG_IMC         0x00D8
#define REG_RCTL        0x0100
#define REG_TCTL        0x0400
#define REG_TIPG        0x0410
#define REG_RDBAL       0x2800
#define REG_RDBAH       0x2804
#define REG_RDLEN       0x2808
#define REG_RDH         0x2810
#define REG_RDT         0x2818
#define REG_TDBAL       0x3800
#define REG_TDBAH       0x3804
#define REG_TDLEN       0x3808
#define REG_TDH         0x3810
#define REG_TDT         0x3818
#define REG_RAL         0x5400
#define REG_RAH         0x5404
#define REG_MTA         0x5200

#define CTRL_SLU        (1U << 6)
#define CTRL_RST        (1U << 26)

#define RCTL_EN         (1U << 1)
#define RCTL_SBP        (1U << 2)
#define RCTL_UPE        (1U << 3)
#define RCTL_MPE        (1U << 4)
#define RCTL_BAM        (1U << 15)
#define RCTL_BSIZE_2048 (0U << 16)
#define RCTL_SECRC      (1U << 26)

#define TCTL_EN         (1U << 1)
#define TCTL_PSP        (1U << 3)
#define TCTL_CT_SHIFT   4
#define TCTL_COLD_SHIFT 12

#define TXD_CMD_EOP     (1U << 0)
#define TXD_CMD_IFCS    (1U << 1)
#define TXD_CMD_RS      (1U << 3)
#define TXD_STAT_DD     (1U << 0)
#define RXD_STAT_DD     (1U << 0)

#define NUM_RX_DESC     32
#define NUM_TX_DESC     32
#define PKT_BUF_SIZE    2048

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} e1000_tx_desc_t;

static uintptr_t mmio_base = 0;
static e1000_rx_desc_t *rx_ring = NULL;
static e1000_tx_desc_t *tx_ring = NULL;
static uint8_t *rx_bufs[NUM_RX_DESC];
static uint8_t *tx_bufs[NUM_TX_DESC];
static uint16_t rx_cur = 0;
static uint16_t tx_cur = 0;
uint8_t e1000e_mac[6];

static inline void reg_write(uint32_t reg, uint32_t val) {
    mmio_write32(mmio_base + reg, val);
}

static inline uint32_t reg_read(uint32_t reg) {
    return mmio_read32(mmio_base + reg);
}

static bool pci_find_e1000e(uint8_t *out_bus, uint8_t *out_slot, uint8_t *out_func) {
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            for (uint8_t func = 0; func < 8; func++) {
                uint16_t vendor = pci_read_16((uint8_t)bus, slot, func, 0x00);
                if (vendor == 0xFFFF) {
                    if (func == 0) break;
                    continue;
                }
                uint16_t device = pci_read_16((uint8_t)bus, slot, func, 0x02);
                if (vendor == INTEL_VEND && device == E1000E_DEV) {
                    *out_bus = (uint8_t)bus;
                    *out_slot = slot;
                    *out_func = func;
                    return true;
                }
                if (func == 0 && !(pci_read_8((uint8_t)bus, slot, func, 0x0E) & 0x80)) {
                    break;
                }
            }
        }
    }
    return false;
}

static uint16_t eeprom_read(uint8_t addr) {
    reg_write(REG_EERD, ((uint32_t)addr << 8) | 1U);
    for (int i = 0; i < 10000; i++) {
        uint32_t val = reg_read(REG_EERD);
        if (val & (1U << 4)) {
            return (uint16_t)(val >> 16);
        }
    }
    return 0;
}

static void read_mac(void) {
    uint32_t ral = reg_read(REG_RAL);
    uint32_t rah = reg_read(REG_RAH);
    if (ral != 0 && ral != 0xFFFFFFFF) {
        e1000e_mac[0] = ral & 0xFF;
        e1000e_mac[1] = (ral >> 8) & 0xFF;
        e1000e_mac[2] = (ral >> 16) & 0xFF;
        e1000e_mac[3] = (ral >> 24) & 0xFF;
        e1000e_mac[4] = rah & 0xFF;
        e1000e_mac[5] = (rah >> 8) & 0xFF;
        return;
    }
    for (int i = 0; i < 3; i++) {
        uint16_t word = eeprom_read((uint8_t)i);
        e1000e_mac[i * 2]     = word & 0xFF;
        e1000e_mac[i * 2 + 1] = (word >> 8) & 0xFF;
    }
}

int e1000e_init(void) {
    uint8_t bus = 0, slot = 0, func = 0;
    if (!pci_find_e1000e(&bus, &slot, &func)) return -1;

    pci_enable_device(bus, slot, func);
    pci_bar_t bar0 = pci_get_bar(bus, slot, func, 0);
    if (!bar0.is_mmio || bar0.address == 0) return -1;

    size_t map_size = bar0.size ? (size_t)bar0.size : 0x20000;
    void *mapped = page_map_mmio(bar0.address, map_size);
    if (!mapped) return -1;
    mmio_base = (uintptr_t)mapped;

    reg_write(REG_IMC, 0xFFFFFFFF);
    reg_write(REG_CTRL, reg_read(REG_CTRL) | CTRL_RST);
    for (volatile int i = 0; i < 100000; i++) {
        nop();
    }
    reg_write(REG_IMC, 0xFFFFFFFF);

    read_mac();

    uint32_t ral = (uint32_t)e1000e_mac[0] |
                   ((uint32_t)e1000e_mac[1] << 8) |
                   ((uint32_t)e1000e_mac[2] << 16) |
                   ((uint32_t)e1000e_mac[3] << 24);
    uint32_t rah = (uint32_t)e1000e_mac[4] |
                   ((uint32_t)e1000e_mac[5] << 8) |
                   (1U << 31);
    reg_write(REG_RAL, ral);
    reg_write(REG_RAH, rah);

    for (int i = 0; i < 128; i++) {
        reg_write(REG_MTA + i * 4, 0);
    }

    uintptr_t rx_ring_phys = page_allocate();
    if (!rx_ring_phys) return -1;
    rx_ring = (e1000_rx_desc_t *)phys_to_virt(rx_ring_phys);
    page_zero((uint8_t *)rx_ring);

    for (int i = 0; i < NUM_RX_DESC; i += 2) {
        uintptr_t buf_page_phys = page_allocate();
        if (!buf_page_phys) return -1;
        uint8_t *buf_page_virt = (uint8_t *)phys_to_virt(buf_page_phys);
        page_zero(buf_page_virt);

        rx_bufs[i]       = buf_page_virt;
        rx_ring[i].addr  = buf_page_phys;

        rx_bufs[i + 1]      = buf_page_virt + PKT_BUF_SIZE;
        rx_ring[i + 1].addr = buf_page_phys + PKT_BUF_SIZE;
    }

    reg_write(REG_RDBAL, (uint32_t)(rx_ring_phys & 0xFFFFFFFF));
    reg_write(REG_RDBAH, (uint32_t)(rx_ring_phys >> 32));
    reg_write(REG_RDLEN, NUM_RX_DESC * sizeof(e1000_rx_desc_t));
    reg_write(REG_RDH, 0);
    reg_write(REG_RDT, NUM_RX_DESC - 1);
    rx_cur = 0;

    uintptr_t tx_ring_phys = page_allocate();
    if (!tx_ring_phys) return -1;
    tx_ring = (e1000_tx_desc_t *)phys_to_virt(tx_ring_phys);
    page_zero((uint8_t *)tx_ring);

    for (int i = 0; i < NUM_TX_DESC; i += 2) {
        uintptr_t buf_page_phys = page_allocate();
        if (!buf_page_phys) return -1;
        uint8_t *buf_page_virt = (uint8_t *)phys_to_virt(buf_page_phys);
        page_zero(buf_page_virt);

        tx_bufs[i]         = buf_page_virt;
        tx_ring[i].addr    = buf_page_phys;
        tx_ring[i].status  = TXD_STAT_DD;

        tx_bufs[i + 1]        = buf_page_virt + PKT_BUF_SIZE;
        tx_ring[i + 1].addr   = buf_page_phys + PKT_BUF_SIZE;
        tx_ring[i + 1].status = TXD_STAT_DD;
    }

    reg_write(REG_TDBAL, (uint32_t)(tx_ring_phys & 0xFFFFFFFF));
    reg_write(REG_TDBAH, (uint32_t)(tx_ring_phys >> 32));
    reg_write(REG_TDLEN, NUM_TX_DESC * sizeof(e1000_tx_desc_t));
    reg_write(REG_TDH, 0);
    reg_write(REG_TDT, 0);
    tx_cur = 0;

    reg_write(REG_CTRL, reg_read(REG_CTRL) | CTRL_SLU);
    reg_write(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_BSIZE_2048 | RCTL_SECRC);
    reg_write(REG_TCTL, TCTL_EN | TCTL_PSP | (15U << TCTL_CT_SHIFT) | (64U << TCTL_COLD_SHIFT));
    reg_write(REG_TIPG, 0x00602008);

    return 0;
}

int e1000e_send(const void *data, uint16_t len) {
    if (!mmio_base || !data || len == 0 || len > PKT_BUF_SIZE) return -1;

    e1000_tx_desc_t *desc = &tx_ring[tx_cur];
    while (!(desc->status & TXD_STAT_DD)) {
        io_barrier();
    }

    const uint8_t *src = (const uint8_t *)data;
    for (uint16_t i = 0; i < len; i++) {
        tx_bufs[tx_cur][i] = src[i];
    }

    desc->length = len;
    desc->cmd    = TXD_CMD_EOP | TXD_CMD_IFCS | TXD_CMD_RS;
    desc->status = 0;
    io_barrier();

    tx_cur = (tx_cur + 1) % NUM_TX_DESC;
    reg_write(REG_TDT, tx_cur);
    return 0;
}

int e1000e_get(void *out_buf, uint16_t max_len) {
    if (!mmio_base || !out_buf || max_len == 0) return -1;

    io_barrier();
    e1000_rx_desc_t *desc = &rx_ring[rx_cur];
    if (!(desc->status & RXD_STAT_DD)) {
        return 0;
    }

    uint16_t len = desc->length;
    if (len > max_len) len = max_len;

    uint8_t *dst = (uint8_t *)out_buf;
    for (uint16_t i = 0; i < len; i++) {
        dst[i] = rx_bufs[rx_cur][i];
    }

    desc->status = 0;
    io_barrier();

    uint16_t old_cur = rx_cur;
    rx_cur = (rx_cur + 1) % NUM_RX_DESC;
    reg_write(REG_RDT, old_cur);
    return (int)len;
}

const network_card_vtable e1000e = {
    .init = e1000e_init,
    .send = e1000e_send,
    .get = e1000e_get,
};
