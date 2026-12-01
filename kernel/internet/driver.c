#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <io.h>
#include <string.h>
#include <limine.h>

#define NUM_RX_DESC     32
#define NUM_TX_DESC     32
#define PKT_BUF_SIZE    2048

typedef struct __attribute__((packed)) {
    uint8_t dst[6];
    uint8_t src[6];
    uint16_t ethertype;
    uint16_t htype;
    uint16_t ptype;
    uint8_t hlen;
    uint8_t plen;
    uint16_t oper;
    uint8_t sha[6];
    uint8_t spa[4];
    uint8_t tha[6];
    uint8_t tpa[4];
} net_arp_packet_t;

extern volatile struct limine_hhdm_request hhdm_request;

static inline void *phys_to_virt(uint64_t phys) {
    return (void *)(uintptr_t)(phys + hhdm_request.response->offset);
}

static uintptr_t mmio_base = 0;
static net_rx_desc_t *rx_ring = NULL;
static net_tx_desc_t *tx_ring = NULL;
static uint8_t *rx_buffers[NUM_RX_DESC];
static uint8_t *tx_buffers[NUM_TX_DESC];
static uint16_t rx_cur = 0;
static uint16_t tx_cur = 0;
uint8_t net_mac[6];

static uint16_t net_bswap16(uint16_t value) {
    return (uint16_t)((value << 8) | (value >> 8));
}

static int net_handle_arp_request(const uint8_t *frame, uint16_t len) {
    if (len < sizeof(net_arp_packet_t)) {
        return 0;
    }

    const net_arp_packet_t *request = (const net_arp_packet_t *)frame;
    static const uint8_t guest_ip[4] = { 10, 0, 2, 15 };
    if (net_bswap16(request->ethertype) != 0x0806 ||
        net_bswap16(request->htype) != 1 ||
        net_bswap16(request->ptype) != 0x0800 ||
        request->hlen != 6 || request->plen != 4 ||
        net_bswap16(request->oper) != 1 ||
        memcmp(request->tpa, guest_ip, sizeof(guest_ip)) != 0) {
        return 0;
    }

    net_arp_packet_t reply;
    memcpy(reply.dst, request->src, sizeof(reply.dst));
    memcpy(reply.src, net_mac, sizeof(reply.src));
    reply.ethertype = net_bswap16(0x0806);
    reply.htype = net_bswap16(1);
    reply.ptype = net_bswap16(0x0800);
    reply.hlen = 6;
    reply.plen = 4;
    reply.oper = net_bswap16(2);
    memcpy(reply.sha, net_mac, sizeof(reply.sha));
    memcpy(reply.spa, guest_ip, sizeof(reply.spa));
    memcpy(reply.tha, request->sha, sizeof(reply.tha));
    memcpy(reply.tpa, request->spa, sizeof(reply.tpa));
    int rc = net_send(&reply, sizeof(reply));
    return rc < 0 ? rc : 1;
}

static uint16_t eeprom_read(uint8_t addr) {
    mmio_write32(mmio_base + NET_EERD, ((uint32_t)addr << 8) | 1);
    uint32_t val;
    while (!((val = mmio_read32(mmio_base + NET_EERD)) & (1 << 4)));
    return (uint16_t)(val >> 16);
}

static void net_read_mac(void) {
    uint16_t w0 = eeprom_read(0);
    uint16_t w1 = eeprom_read(1);
    uint16_t w2 = eeprom_read(2);

    net_mac[0] = w0 & 0xFF;
    net_mac[1] = w0 >> 8;
    net_mac[2] = w1 & 0xFF;
    net_mac[3] = w1 >> 8;
    net_mac[4] = w2 & 0xFF;
    net_mac[5] = w2 >> 8;

    uint32_t low  = (uint32_t)net_mac[0] | ((uint32_t)net_mac[1] << 8) |
                    ((uint32_t)net_mac[2] << 16) | ((uint32_t)net_mac[3] << 24);
    uint32_t high = (uint32_t)net_mac[4] | ((uint32_t)net_mac[5] << 8) | RAH_AV;

    mmio_write32(mmio_base + NET_RAL, low);
    mmio_write32(mmio_base + NET_RAH, high);
}

static void net_rx_init(void) {
    uint64_t ring_phys = alloc_page();
    rx_ring = (net_rx_desc_t *)phys_to_virt(ring_phys);
    zero_page_4k(rx_ring);

    for (int i = 0; i < NUM_RX_DESC; i++) {
        uint64_t buf_phys = alloc_page();
        rx_buffers[i] = (uint8_t *)phys_to_virt(buf_phys);
        zero_page_4k(rx_buffers[i]);
        rx_ring[i].addr = buf_phys;
        rx_ring[i].status = 0;
    }

    mmio_write32(mmio_base + NET_RDBAL, (uint32_t)(ring_phys & 0xFFFFFFFF));
    mmio_write32(mmio_base + NET_RDBAH, (uint32_t)(ring_phys >> 32));
    mmio_write32(mmio_base + NET_RDLEN, NUM_RX_DESC * sizeof(net_rx_desc_t));
    mmio_write32(mmio_base + NET_RDH, 0);
    mmio_write32(mmio_base + NET_RDT, NUM_RX_DESC - 1);
    rx_cur = 0;

    mmio_write32(mmio_base + NET_RCTL, RCTL_EN | RCTL_BAM | RCTL_BSIZE_2048 | RCTL_SECRC);
}

static void net_tx_init(void) {
    uint64_t ring_phys = alloc_page();
    tx_ring = (net_tx_desc_t *)phys_to_virt(ring_phys);
    zero_page_4k(tx_ring);

    for (int i = 0; i < NUM_TX_DESC; i++) {
        uint64_t buf_phys = alloc_page();
        tx_buffers[i] = (uint8_t *)phys_to_virt(buf_phys);
        zero_page_4k(tx_buffers[i]);
        tx_ring[i].addr = buf_phys;
        tx_ring[i].cmd = 0;
        tx_ring[i].status = TXD_STAT_DD;
    }

    mmio_write32(mmio_base + NET_TDBAL, (uint32_t)(ring_phys & 0xFFFFFFFF));
    mmio_write32(mmio_base + NET_TDBAH, (uint32_t)(ring_phys >> 32));
    mmio_write32(mmio_base + NET_TDLEN, NUM_TX_DESC * sizeof(net_tx_desc_t));
    mmio_write32(mmio_base + NET_TDH, 0);
    mmio_write32(mmio_base + NET_TDT, 0);
    tx_cur = 0;

    mmio_write32(mmio_base + NET_TIPG, 0x0060200A);
    mmio_write32(mmio_base + NET_TCTL, TCTL_EN | TCTL_PSP | (0x10 << TCTL_CT_SHIFT) | (0x40 << TCTL_COLD_SHIFT));
}

static bool pci_enable_msi(uint8_t bus, uint8_t slot, uint8_t func, uint8_t vector) {
    uint16_t status = pci_read_16(bus, slot, func, 0x06);
    if (!(status & (1 << 4))) return false;

    uint8_t cap_ptr = pci_read_8(bus, slot, func, 0x34) & 0xFC;
    while (cap_ptr != 0) {
        uint8_t cap_id = pci_read_8(bus, slot, func, cap_ptr);
        if (cap_id == 0x05) {
            uint16_t msg_ctrl = pci_read_16(bus, slot, func, cap_ptr + 2);
            bool is_64bit = (msg_ctrl & (1 << 7)) != 0;

            pci_write_32(bus, slot, func, cap_ptr + 4, 0xFEE00000U);
            if (is_64bit) {
                pci_write_32(bus, slot, func, cap_ptr + 8, 0);
                pci_write_32(bus, slot, func, cap_ptr + 12, vector);
            } else {
                pci_write_32(bus, slot, func, cap_ptr + 8, vector);
            }

            msg_ctrl = (msg_ctrl & ~(0x7 << 4)) | 1;
            pci_write_32(bus, slot, func, cap_ptr, ((uint32_t)msg_ctrl << 16) | cap_id);

            uint16_t cmd = pci_read_16(bus, slot, func, 0x04);
            pci_write_32(bus, slot, func, 0x04, cmd | (1 << 10));
            return true;
        }
        cap_ptr = pci_read_8(bus, slot, func, cap_ptr + 1) & 0xFC;
    }
    return false;
}

void net_init(uintptr_t bar0_virt) {
    mmio_base = bar0_virt;

    mmio_write32(mmio_base + NET_IMC, 0xFFFFFFFF);
    mmio_write32(mmio_base + NET_CTRL, CTRL_RST);
    while (mmio_read32(mmio_base + NET_CTRL) & CTRL_RST);
    mmio_write32(mmio_base + NET_IMC, 0xFFFFFFFF);

    net_read_mac();

    for (int i = 0; i < 128; i++) {
        mmio_write32(mmio_base + NET_MTA + (i * 4), 0);
    }

    net_rx_init();
    net_tx_init();

    mmio_write32(mmio_base + NET_CTRL, mmio_read32(mmio_base + NET_CTRL) | CTRL_SLU | CTRL_ASDE);
    mmio_write32(mmio_base + NET_IMS, INT_RXT0 | INT_LSC);
    mmio_read32(mmio_base + NET_ICR);
}

void start_network(void) {
    sprintf("net: scanning PCI for e1000...\n");
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            uint32_t id = pci_read_32((uint8_t)bus, slot, 0, 0x00);
            if (id == 0xFFFFFFFF) continue;
            if (id == 0x100E8086) {
                sprintf("net: found e1000 at %u:%u.0\n", bus, slot);
                pci_enable_device((uint8_t)bus, slot, 0);
                pci_bar_t bar0 = pci_get_bar((uint8_t)bus, slot, 0, 0);
                if (!bar0.is_mmio || bar0.address == 0) {
                    sprintf("net: invalid BAR0\n");
                    return;
                }

                size_t map_size = bar0.size ? (size_t)bar0.size : 0x20000;
                uintptr_t bar0_virt = (uintptr_t)map_kernel_mmio(bar0.address, map_size);
                if (!bar0_virt) {
                    sprintf("net: map_kernel_mmio failed\n");
                    return;
                }

                pci_enable_msi((uint8_t)bus, slot, 0, 43);
                net_init(bar0_virt);

                sprintf("net: e1000 ready! MAC = %02x:%02x:%02x:%02x:%02x:%02x STATUS=0x%x\n",
                        net_mac[0], net_mac[1], net_mac[2],
                        net_mac[3], net_mac[4], net_mac[5],
                        mmio_read32(mmio_base + NET_STATUS));
                return;
            }
        }
    }
    sprintf("net: e1000 not found on PCI bus\n");
}


int net_send(const void *data, uint16_t len) {
    if (!mmio_base || len > PKT_BUF_SIZE) return -1;
    if (!(tx_ring[tx_cur].status & TXD_STAT_DD)) return -2;

    memcpy(tx_buffers[tx_cur], data, len);
    tx_ring[tx_cur].length = len;
    tx_ring[tx_cur].cmd = TXD_CMD_EOP | TXD_CMD_IFCS | TXD_CMD_RS;
    tx_ring[tx_cur].status = 0;
    io_barrier();

    tx_cur = (tx_cur + 1) % NUM_TX_DESC;
    mmio_write32(mmio_base + NET_TDT, tx_cur);
    return 0;
}

int net_recv(void *out_buf, uint16_t max_len) {
    if (!mmio_base || !out_buf || max_len == 0) return -1;
    if (!(rx_ring[rx_cur].status & RXD_STAT_DD)) return 0;

    io_barrier();
    uint16_t len = rx_ring[rx_cur].length;
    int arp_result = net_handle_arp_request(rx_buffers[rx_cur], len);
    if (arp_result == 0) {
        if (len > max_len) len = max_len;
        memcpy(out_buf, rx_buffers[rx_cur], len);
    }

    rx_ring[rx_cur].status = 0;
    uint16_t old_cur = rx_cur;
    rx_cur = (rx_cur + 1) % NUM_RX_DESC;
    mmio_write32(mmio_base + NET_RDT, old_cur);

    return arp_result < 0 ? arp_result : (arp_result ? 0 : len);
}

void net_irq_handler(void) {
    if (!mmio_base) return;
    uint32_t icr = mmio_read32(mmio_base + NET_ICR);
    if (icr & INT_RXT0) {
    }
}
