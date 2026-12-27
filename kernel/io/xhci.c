#include <io.h>
#include <string.h>
#include <dogeio.h>

#define KEY_F1      0x80
#define KEY_F2      0x81
#define KEY_F3      0x82
#define KEY_F4      0x83
#define KEY_F5      0x84
#define KEY_F6      0x85
#define KEY_F7      0x86
#define KEY_F8      0x87
#define KEY_F9      0x88
#define KEY_F10     0x89
#define KEY_F11     0x8A
#define KEY_F12     0x8B

#define KEY_INSERT  0x8C
#define KEY_HOME    0x8D
#define KEY_PGUP    0x8E
#define KEY_DEL     0x8F
#define KEY_END     0x90
#define KEY_PGDN    0x91

#define CTX_EP_DW1(cerr, ep_type, mult, max_pstreams, mps) \
    ((((uint32_t)(mps) & 0xFFFFu) << 16) |                 \
     (((uint32_t)(max_pstreams) & 0x1Fu) << 10) |          \
     (((uint32_t)(mult) & 0x03u) << 8) |                  \
     (((uint32_t)(ep_type) & 0x07u) << 3) |                \
     (((uint32_t)(cerr) & 0x03u) << 1))

#define XHCI_CC_SUCCESS         1u
#define XHCI_CC_STALL_ERROR     6u
#define XHCI_CC_SHORT_PACKET    13u

#define USB_REQ_CLEAR_FEATURE   1u
#define USB_FEAT_ENDPOINT_HALT  0u

#define HID_REQ_SET_IDLE        0x0Au

typedef struct {
    bool     ctrl;
    bool     shift;
    bool     alt;
    bool     gui;
    bool     fn;         /* Tracked Fn layer state */
    bool     caps_lock;
    uint8_t  iface_num;
    uint16_t rpt_len;
} hid_kbd_state_t;

typedef struct {
    int8_t   dx;
    int8_t   dy;
    int8_t   wheel;
    uint8_t  buttons;
} hid_mouse_state_t;

static uint32_t g_key_repeat_tick[256];
static bool     g_key_held[256];
xhci_ctrl_t       g_xhci;
usb_device_t      g_kbd_dev;
usb_device_t      g_mouse_dev;
usb_device_t      g_msc_dev;
bool              g_kbd_ready = false;
bool              g_mouse_ready = false;
bool              g_msc_ready = false;

static hid_kbd_state_t   g_kbd_state = {0};
static hid_mouse_state_t g_mouse_state = {0};

char              g_key_ring[KEY_BUF_SIZE];
size_t            g_key_head = 0;
size_t            g_key_tail = 0;
uint8_t           g_prev_keys[6];
uint8_t           g_prev_mouse_buttons = 0;

uint8_t          *g_msc_bounce_buf = NULL;
phys_addr_t       g_msc_bounce_phys = 0;

/* Deferred event buffer so polling for one event type does not lose other TRBs */
#define PENDING_EVT_CAP 32u
static xhci_trb_t g_pending_evts[PENDING_EVT_CAP];
static size_t     g_pending_head = 0u;
static size_t     g_pending_tail = 0u;

static bool pending_evt_push(const xhci_trb_t *evt) {
    size_t next = (g_pending_head + 1u) % PENDING_EVT_CAP;
    if (next == g_pending_tail) return false;
    g_pending_evts[g_pending_head] = *evt;
    g_pending_head = next;
    return true;
}

static bool pending_evt_pop_type(uint32_t expected_type, xhci_trb_t *out_evt) {
    size_t count = (g_pending_head + PENDING_EVT_CAP - g_pending_tail) % PENDING_EVT_CAP;
    for (size_t i = 0u; i < count; i++) {
        size_t idx = (g_pending_tail + i) % PENDING_EVT_CAP;
        uint32_t type = (g_pending_evts[idx].control >> 10) & 0x3Fu;
        if (type == expected_type) {
            if (out_evt) *out_evt = g_pending_evts[idx];
            size_t cur = idx;
            while (cur != g_pending_head) {
                size_t nxt = (cur + 1u) % PENDING_EVT_CAP;
                if (nxt == g_pending_head) break;
                g_pending_evts[cur] = g_pending_evts[nxt];
                cur = nxt;
            }
            g_pending_head = (g_pending_head + PENDING_EVT_CAP - 1u) % PENDING_EVT_CAP;
            return true;
        }
    }
    return false;
}

void *dma_alloc_pages(size_t size, phys_addr_t *out_phys) {
    size_t pages = ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE;
    if (pages == 0u) pages = 1u;

    /* Single 4 KiB page guarantees physical contiguity without relying on adjacent allocations */
    uint64_t p0 = page_allocate();
    if (!p0) {
        sprintf("[dma] page_allocate failed size=%u\n", (unsigned)size);
        return NULL;
    }

    void *v = page_map_mmio(p0, PAGE_SIZE);
    if (!v) {
        sprintf("[dma] page_map_mmio failed p0=0x%x\n", (unsigned)p0);
        return NULL;
    }
    page_zero((uint8_t *)v);
    if (out_phys) *out_phys = (phys_addr_t)p0;
    return v;
}

void dma_free_pages(void *virt, size_t size) {
    (void)virt;
    (void)size;
}
static uint8_t msc_ep_addr_from_dci(uint8_t dci, bool dir_in) {
    uint8_t ep_num = (dci >= 2u) ? (uint8_t)(dci / 2u) : 1u;
    return (uint8_t)(ep_num | (dir_in ? 0x80u : 0x00u));
}

void key_push(char c) {
    if (!c) return;
    size_t next = (g_key_head + 1u) % KEY_BUF_SIZE;
    if (next != g_key_tail) {
        g_key_ring[g_key_head] = c;
        g_key_head = next;
    }
}

bool key_pop(char *out) {
    if (!out || g_key_head == g_key_tail) return false;
    *out = g_key_ring[g_key_tail];
    g_key_tail = (g_key_tail + 1u) % KEY_BUF_SIZE;
    return true;
}

/* Remap USB HID usages when Fn layer is held.
- Return 0 to suppress/handle externally, or return a remapped usage code. */
static uint8_t hid_apply_fn_layer(uint8_t usage, bool fn_held) {
    if (!fn_held) return usage;

    switch (usage) {
        case 0x50u: return 0x4Au; /* Fn + Left  -> Home */
        case 0x4Fu: return 0x4Du; /* Fn + Right -> End */
        case 0x52u: return 0x4Bu; /* Fn + Up    -> Page Up */
        case 0x51u: return 0x4Eu; /* Fn + Down  -> Page Down */
        case 0x2Au: return 0x4Cu; /* Fn + BSpace-> Delete */
        default:    return usage;
    }
}

void hid_set_fn_state(bool pressed) {
    g_kbd_state.fn = pressed;
}

void hid_toggle_fn_state(void) {
    g_kbd_state.fn = !g_kbd_state.fn;
}

bool hid_get_fn_state(void) {
    return g_kbd_state.fn;
}

const hid_kbd_state_t *hid_get_kbd_state(void) {
    return &g_kbd_state;
}

const hid_mouse_state_t *hid_get_mouse_state(void) {
    return &g_mouse_state;
}

char hid_usage_to_ascii_ex(uint8_t usage, bool shift, bool caps_lock) {
    if (usage >= 0x04u && usage <= 0x1Du) {
        char base = (char)('a' + (usage - 0x04u));
        bool upper = shift ^ caps_lock;
        return upper ? (char)(base - 'a' + 'A') : base;
    }
    if (usage >= 0x1Eu && usage <= 0x26u) {
        const char n_norm[9]  = { '1','2','3','4','5','6','7','8','9' };
        const char n_shift[9] = { '!','@','#','$','%','^','&','*','(' };
        return shift ? n_shift[usage - 0x1Eu] : n_norm[usage - 0x1Eu];
    }
    if (usage == 0x27u) return shift ? ')' : '0';
    if (usage == 0x28u) return '\n';
    if (usage == 0x29u) return 0x1B; /* ESC */
    if (usage == 0x2Au) return '\b';
    if (usage == 0x2Bu) return '\t';
    if (usage == 0x2Cu) return ' ';
    if (usage == 0x2Du) return shift ? '_' : '-';
    if (usage == 0x2Eu) return shift ? '+' : '=';
    if (usage == 0x2Fu) return shift ? '{' : '[';
    if (usage == 0x30u) return shift ? '}' : ']';
    if (usage == 0x31u) return shift ? '|' : '\\';
    if (usage == 0x33u) return shift ? ':' : ';';
    if (usage == 0x34u) return shift ? '"' : '\'';
    if (usage == 0x35u) return shift ? '~' : '`';
    if (usage == 0x36u) return shift ? '<' : ',';
    if (usage == 0x37u) return shift ? '>' : '.';
    if (usage == 0x38u) return shift ? '?' : '/';

    if (usage >= 0x3Au && usage <= 0x45u) {
        static const uint8_t fkeys[12] = {
            KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
            KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12
        };
        return (char)fkeys[usage - 0x3Au];
    }

    if (usage == 0x49u) return (char)KEY_INSERT;
    if (usage == 0x4Au) return (char)KEY_HOME;
    if (usage == 0x4Bu) return (char)KEY_PGUP;
    if (usage == 0x4Cu) return (char)KEY_DEL;
    if (usage == 0x4Du) return (char)KEY_END;
    if (usage == 0x4Eu) return (char)KEY_PGDN;
    if (usage == 0x4Fu) return (char)KEY_RIGHT;
    if (usage == 0x50u) return (char)KEY_LEFT;
    if (usage == 0x51u) return (char)KEY_DOWN;
    if (usage == 0x52u) return (char)KEY_UP;
    return 0;
}

char hid_usage_to_ascii(uint8_t usage, bool shift) {
    return hid_usage_to_ascii_ex(usage, shift, false);
}

void ring_init(xhci_ring_t *r, xhci_trb_t *buf, phys_addr_t phys) {
    r->trbs = buf;
    r->phys = phys;
    r->enqueue = 0;
    r->pcs = 1;

    xhci_trb_t *link = &r->trbs[RING_SIZE - 1u];
    link->param = (uint64_t)phys;
    link->status = 0;
    link->control = (TRB_LINK << 10) | (1u << 1);
}

void ring_enqueue(xhci_ring_t *r, uint64_t param, uint32_t status, uint32_t ctrl_no_cycle) {
    if (r->enqueue == RING_SIZE - 1u) {
        xhci_trb_t *link = &r->trbs[r->enqueue];
        link->param = (uint64_t)r->phys;
        link->status = 0u;
        io_barrier();
        link->control = (TRB_LINK << 10) | (1u << 1) | (r->pcs & 1u);
        r->enqueue = 0;
        r->pcs ^= 1u;
    }

    xhci_trb_t *trb = &r->trbs[r->enqueue];
    trb->param = param;
    trb->status = status;
    io_barrier();
    trb->control = (ctrl_no_cycle & ~1u) | (r->pcs & 1u);
    r->enqueue++;
}

void ring_doorbell(xhci_ctrl_t *hc, uint32_t slot_id, uint32_t target) {
    if (!hc || !hc->db_base) return;
    io_barrier();
    mmio_write32((uintptr_t)&hc->db_base[slot_id], target & 0xFFu);
}

static bool xhci_poll_once(xhci_ctrl_t *hc, uint32_t expected_type, xhci_trb_t *out_evt) {
    if (!hc || !hc->evt_ring) return false;

    if (pending_evt_pop_type(expected_type, out_evt)) {
        return true;
    }

    io_barrier();
    xhci_trb_t *evt = &hc->evt_ring[hc->evt_dequeue];
    uint8_t cycle = (uint8_t)(evt->control & 1u);
    if (cycle == hc->evt_ccs) {
        xhci_trb_t copy = *evt;
        uint32_t type = (copy.control >> 10) & 0x3Fu;

        hc->evt_dequeue++;
        if (hc->evt_dequeue == RING_SIZE) {
            hc->evt_dequeue = 0;
            hc->evt_ccs ^= 1u;
        }

        phys_addr_t erdp = hc->evt_ring_phys + (phys_addr_t)(hc->evt_dequeue * sizeof(xhci_trb_t));
        mmio_write64((uintptr_t)(hc->rt_base + 0x20u + 0x18u), erdp | (1u << 3));
        mmio_write32((uintptr_t)(hc->op_base + XHCI_USBSTS), USBSTS_EINT);

        if (type == expected_type) {
            if (out_evt) *out_evt = copy;
            return true;
        }
        pending_evt_push(&copy);
    }
    return false;
}

bool xhci_wait_event(xhci_ctrl_t *hc, uint32_t expected_type, xhci_trb_t *out_evt) {
    if (!hc || !hc->evt_ring) return false;

    if (pending_evt_pop_type(expected_type, out_evt)) {
        return true;
    }

    for (uint32_t spin = 0; spin < 200000u; spin++) {
        if (xhci_poll_once(hc, expected_type, out_evt)) {
            return true;
        }
    }
    sprintf("[xhci] wait_event timeout type=%u idx=%u ccs=%u\n",
            (unsigned)expected_type, (unsigned)hc->evt_dequeue, (unsigned)hc->evt_ccs);
    return false;
}

uint32_t xhci_port_speed(xhci_ctrl_t *hc, uint32_t port_id) {
    uintptr_t portsc = (uintptr_t)(hc->op_base + XHCI_PORTSC_BASE + (port_id - 1u) * 0x10u);
    uint32_t psi = (mmio_read32(portsc) >> 10) & 0xFu;
    if (psi == 1u) return 2u;
    if (psi == 2u) return 1u;
    if (psi == 3u) return 3u;
    if (psi == 4u) return 4u;
    return 3u;
}

uint16_t xhci_default_ep0_mps(uint32_t speed) {
    if (speed == 1u) return 8u;
    if (speed == 4u) return 512u;
    return 64u;
}

bool xhci_init(xhci_ctrl_t *hc, volatile uint8_t *mmio_base) {
    if (!hc || !mmio_base) return false;

    uintptr_t base = (uintptr_t)mmio_base;
    uint8_t cap_len = mmio_read32(base) & 0xFFu;
    uint32_t hcs1 = mmio_read32(base + 0x04u);
    uint32_t dboff = mmio_read32(base + 0x14u);
    uint32_t rtsoff = mmio_read32(base + 0x18u);

    hc->cap_base = mmio_base;
    hc->op_base = mmio_base + cap_len;
    hc->rt_base = mmio_base + (rtsoff & ~0x1Fu);
    hc->db_base = (volatile uint32_t *)(mmio_base + (dboff & ~0x3u));
    hc->max_slots = hcs1 & 0xFFu;
    hc->max_ports = (hcs1 >> 24) & 0xFFu;
    sprintf("[xhci] init cap_len=%u slots=%u ports=%u\n",
            (unsigned)cap_len, (unsigned)hc->max_slots, (unsigned)hc->max_ports);

    uintptr_t op = (uintptr_t)hc->op_base;
    uint32_t cmd = mmio_read32(op + XHCI_USBCMD);
    mmio_write32(op + XHCI_USBCMD, cmd & ~USBCMD_RUN);
    while ((mmio_read32(op + XHCI_USBSTS) & USBSTS_HCH) == 0u) {
        io_barrier();
    }

    mmio_write32(op + XHCI_USBCMD, USBCMD_HCRST);
    while ((mmio_read32(op + XHCI_USBCMD) & USBCMD_HCRST) != 0u) {
        io_barrier();
    }

    mmio_write32(op + XHCI_CONFIG, hc->max_slots);

    hc->dcbaa = (uint64_t *)dma_alloc_pages(2048u, &hc->dcbaa_phys);
    if (!hc->dcbaa) return false;
    memset(hc->dcbaa, 0, 2048u);
    mmio_write64(op + XHCI_DCBAAP, (uint64_t)hc->dcbaa_phys);

    phys_addr_t cmd_phys = 0;
    xhci_trb_t *cmd_buf = (xhci_trb_t *)dma_alloc_pages(RING_SIZE * sizeof(xhci_trb_t), &cmd_phys);
    if (!cmd_buf) return false;
    memset(cmd_buf, 0, RING_SIZE * sizeof(xhci_trb_t));
    ring_init(&hc->cmd_ring, cmd_buf, cmd_phys);
    mmio_write64(op + XHCI_CRCR, (uint64_t)cmd_phys | 1u);

    hc->evt_ring = (xhci_trb_t *)dma_alloc_pages(RING_SIZE * sizeof(xhci_trb_t), &hc->evt_ring_phys);
    phys_addr_t erst_phys = 0;
    uint64_t *erst = (uint64_t *)dma_alloc_pages(64u, &erst_phys);
    if (!hc->evt_ring || !erst) return false;
    memset(hc->evt_ring, 0, RING_SIZE * sizeof(xhci_trb_t));
    memset(erst, 0, 64u);

    erst[0] = (uint64_t)hc->evt_ring_phys;
    erst[1] = RING_SIZE;
    hc->evt_dequeue = 0;
    hc->evt_ccs = 1;

    uintptr_t ir0 = (uintptr_t)(hc->rt_base + 0x20u);
    mmio_write32(ir0 + 0x08u, 1u);
    mmio_write64(ir0 + 0x10u, (uint64_t)erst_phys);
    mmio_write64(ir0 + 0x18u, (uint64_t)hc->evt_ring_phys);

    mmio_write32(op + XHCI_USBCMD, USBCMD_RUN);
    while ((mmio_read32(op + XHCI_USBSTS) & USBSTS_HCH) != 0u) {
        io_barrier();
    }
    return true;
}

bool xhci_reset_port(xhci_ctrl_t *hc, uint32_t port_id) {
    if (!hc || port_id == 0u) return false;
    uintptr_t portsc = (uintptr_t)(hc->op_base + XHCI_PORTSC_BASE + (port_id - 1u) * 0x10u);
    uint32_t val = mmio_read32(portsc);
    if ((val & PORTSC_CCS) == 0u) return false;
    if ((val & PORTSC_PP) == 0u) {
        mmio_write32(portsc, val | PORTSC_PP);
        sleep_ms(20);
    }
    val = mmio_read32(portsc);
    mmio_write32(portsc, val | PORTSC_PR);
    while ((mmio_read32(portsc) & PORTSC_PR) != 0u) {
        io_barrier();
    }
    mmio_write32(portsc, mmio_read32(portsc) | PORTSC_PRC | PORTSC_CSC);
    bool enabled = (mmio_read32(portsc) & PORTSC_PED) != 0u;
    sprintf("[xhci] port %u reset done enabled=%d portsc=0x%x\n",
            (unsigned)port_id, (int)enabled, (unsigned)mmio_read32(portsc));
    return enabled;
}

bool usb_control_transfer(usb_device_t *dev, uint8_t bmRequestType, uint8_t bRequest, uint16_t wValue, uint16_t wIndex, uint16_t wLength, void *data_buf, phys_addr_t data_phys) {
    if (!dev || !dev->hc) return false;
    if (wLength > 0u && (!data_buf || data_phys == 0u)) return false;

    uint64_t setup_param =
        ((uint64_t)bmRequestType) |
        ((uint64_t)bRequest << 8) |
        ((uint64_t)wValue << 16) |
        ((uint64_t)wIndex << 32) |
        ((uint64_t)wLength << 48);

    uint32_t trt = 0u;
    if (wLength > 0u) trt = (bmRequestType & 0x80u) ? 3u : 2u;

    /* IDT (1u << 6) on Setup; IOC (1u << 5) only on Status */
    ring_enqueue(&dev->ep0_ring, setup_param, 8u,
                 (TRB_SETUP_STAGE << 10) | (1u << 6) | (trt << 16));

    if (wLength > 0u) {
        uint32_t dir_in = (bmRequestType & 0x80u) ? (1u << 16) : 0u;
        ring_enqueue(&dev->ep0_ring, (uint64_t)data_phys, wLength,
                     (TRB_DATA_STAGE << 10) | dir_in);
    }

    uint32_t status_dir = (wLength > 0u && (bmRequestType & 0x80u)) ? 0u : (1u << 16);
    ring_enqueue(&dev->ep0_ring, 0u, 0u,
                 (TRB_STATUS_STAGE << 10) | status_dir | (1u << 5));

    io_barrier();
    ring_doorbell(dev->hc, dev->slot_id, 1u);

    xhci_trb_t evt;
    if (!xhci_wait_event(dev->hc, TRB_TRANSFER_EVT, &evt)) {
        sprintf("[usb] ctrl timeout req=0x%x val=0x%x len=%u\n",
                (unsigned)bRequest, (unsigned)wValue, (unsigned)wLength);
        return false;
    }
    uint8_t cc = (uint8_t)((evt.status >> 24) & 0xFFu);
    bool ok = (cc == XHCI_CC_SUCCESS || cc == XHCI_CC_SHORT_PACKET);
    if (!ok) {
        sprintf("[usb] ctrl fail cc=%u req=0x%x val=0x%x\n",
                (unsigned)cc, (unsigned)bRequest, (unsigned)wValue);
    }
    return ok;
}

bool xhci_configure_ep_in(usb_device_t *dev, uint8_t interval_exp) {
    if (!dev || !dev->hc) return false;

    uint32_t dci = dev->ep_in_dci;
    if (dci < 2u || dci > 31u) return false;

    phys_addr_t in_phys = 0;
    uint32_t *in_ctx = (uint32_t *)dma_alloc_pages(2048u, &in_phys);
    if (!in_ctx) return false;
    memset(in_ctx, 0, 2048u);

    in_ctx[0] = 0u;
    in_ctx[1] = (1u << 0) | (1u << dci);

    uint32_t *slot_ctx = &in_ctx[8];
    slot_ctx[0] = (slot_ctx[0] & ~(0x1Fu << 27)) | (dci << 27);

    uint32_t *ep_ctx = &in_ctx[8 + dci * 8u];
    uint32_t ep_type = (dev->ep_in_type == 3u) ? 7u : 6u;
    uint16_t mps = dev->ep_in_mps ? dev->ep_in_mps : 8u;
    uint8_t interval = (interval_exp > 15u) ? 4u : interval_exp;

    ep_ctx[0] = ((uint32_t)interval << 16);
    ep_ctx[1] = CTX_EP_DW1(3u, ep_type, 0u, 0u, mps);

    uint64_t deq = (uint64_t)dev->ep_in_ring.phys | (dev->ep_in_ring.pcs & 1u);
    ep_ctx[2] = (uint32_t)(deq & 0xFFFFFFFFu);
    ep_ctx[3] = (uint32_t)(deq >> 32);
    ep_ctx[4] = mps;

    io_barrier();
    ring_enqueue(&dev->hc->cmd_ring, (uint64_t)in_phys, 0u,
                 (TRB_CONFIG_EP << 10) | ((uint32_t)dev->slot_id << 24));
    ring_doorbell(dev->hc, 0u, 0u);

    xhci_trb_t evt;
    bool ok = xhci_wait_event(dev->hc, TRB_CMD_COMP_EVT, &evt);
    uint8_t cc = ok ? (uint8_t)((evt.status >> 24) & 0xFFu) : 0u;
    sprintf("[xhci] cfg_ep_in dci=%u type=%u mps=%u ok=%d cc=%u\n",
            (unsigned)dci, (unsigned)ep_type, (unsigned)mps, (int)ok, (unsigned)cc);
    dma_free_pages(in_ctx, 2048u);
    return ok && (cc == XHCI_CC_SUCCESS);
}

bool xhci_configure_msc_endpoints(usb_device_t *dev) {
    if (!dev || !dev->hc) return false;

    uint32_t in_dci = dev->ep_in_dci;
    uint32_t out_dci = dev->ep_out_dci;
    if (in_dci < 2u || in_dci > 31u || out_dci < 2u || out_dci > 31u || in_dci == out_dci) {
        sprintf("[msc] bad dci in=%u out=%u\n", (unsigned)in_dci, (unsigned)out_dci);
        return false;
    }

    phys_addr_t in_phys = 0;
    uint32_t *in_ctx = (uint32_t *)dma_alloc_pages(2048u, &in_phys);
    if (!in_ctx) return false;
    memset(in_ctx, 0, 2048u);

    uint32_t max_dci = (in_dci > out_dci) ? in_dci : out_dci;
    in_ctx[0] = 0u;
    in_ctx[1] = (1u << 0) | (1u << in_dci) | (1u << out_dci);

    uint32_t *slot_ctx = &in_ctx[8];
    slot_ctx[0] = (slot_ctx[0] & ~(0x1Fu << 27)) | (max_dci << 27);

    uint16_t in_mps = dev->ep_in_mps ? dev->ep_in_mps : 512u;
    uint32_t *ep_in = &in_ctx[8 + in_dci * 8u];
    ep_in[0] = 0u;
    ep_in[1] = CTX_EP_DW1(3u, 6u, 0u, 0u, in_mps);
    uint64_t in_deq = (uint64_t)dev->ep_in_ring.phys | (dev->ep_in_ring.pcs & 1u);
    ep_in[2] = (uint32_t)(in_deq & 0xFFFFFFFFu);
    ep_in[3] = (uint32_t)(in_deq >> 32);
    ep_in[4] = in_mps;

    uint16_t out_mps = dev->ep_out_mps ? dev->ep_out_mps : 512u;
    uint32_t *ep_out = &in_ctx[8 + out_dci * 8u];
    ep_out[0] = 0u;
    ep_out[1] = CTX_EP_DW1(3u, 2u, 0u, 0u, out_mps);
    uint64_t out_deq = (uint64_t)dev->ep_out_ring.phys | (dev->ep_out_ring.pcs & 1u);
    ep_out[2] = (uint32_t)(out_deq & 0xFFFFFFFFu);
    ep_out[3] = (uint32_t)(out_deq >> 32);
    ep_out[4] = out_mps;

    io_barrier();
    ring_enqueue(&dev->hc->cmd_ring, (uint64_t)in_phys, 0u,
                 (TRB_CONFIG_EP << 10) | ((uint32_t)dev->slot_id << 24));
    ring_doorbell(dev->hc, 0u, 0u);

    xhci_trb_t evt;
    bool ok = xhci_wait_event(dev->hc, TRB_CMD_COMP_EVT, &evt);
    uint8_t cc = ok ? (uint8_t)((evt.status >> 24) & 0xFFu) : 0u;
    sprintf("[msc] cfg_eps slot=%u in_dci=%u(mps=%u) out_dci=%u(mps=%u) ok=%d cc=%u\n",
            (unsigned)dev->slot_id, (unsigned)in_dci, (unsigned)in_mps,
            (unsigned)out_dci, (unsigned)out_mps, (int)ok, (unsigned)cc);
    dma_free_pages(in_ctx, 2048u);
    return ok && (cc == XHCI_CC_SUCCESS);
}

void hid_queue_kbd_poll(usb_device_t *dev) {
    if (!dev || !dev->kbd_rpt_buf) return;
    uint16_t len = dev->ep_in_mps ? dev->ep_in_mps : 8u;
    if (len > 64u) len = 64u;
    ring_enqueue(&dev->ep_in_ring, (uint64_t)dev->kbd_rpt_phys, len,
                 (TRB_NORMAL << 10) | (1u << 5));
    ring_doorbell(dev->hc, dev->slot_id, dev->ep_in_dci);
}

void hid_queue_mouse_poll(usb_device_t *dev) {
    if (!dev || !dev->mouse_rpt_buf) return;
    uint16_t len = dev->ep_in_mps ? dev->ep_in_mps : 4u;
    if (len > 64u) len = 64u;
    ring_enqueue(&dev->ep_in_ring, (uint64_t)dev->mouse_rpt_phys, len,
                 (TRB_NORMAL << 10) | (1u << 5));
    ring_doorbell(dev->hc, dev->slot_id, dev->ep_in_dci);
}

bool hid_init_device(usb_device_t *dev, uint8_t iface_subclass, uint8_t iface_proto, uint8_t iface_num) {
    if (!dev || !dev->hc) return false;

    if (iface_subclass == USB_SUBCLASS_BOOT) {
        (void)usb_control_transfer(dev, 0x21u, HID_REQ_SET_PROTOCOL,
                                   HID_PROTO_BOOT, (uint16_t)iface_num, 0u, NULL, 0u);
    }

    (void)usb_control_transfer(dev, 0x21u, HID_REQ_SET_IDLE,
                               0u, (uint16_t)iface_num, 0u, NULL, 0u);

    phys_addr_t ring_phys = 0;
    xhci_trb_t *ring_buf = (xhci_trb_t *)dma_alloc_pages(RING_SIZE * sizeof(xhci_trb_t), &ring_phys);
    if (!ring_buf) return false;
    memset(ring_buf, 0, RING_SIZE * sizeof(xhci_trb_t));
    ring_init(&dev->ep_in_ring, ring_buf, ring_phys);

    if (!xhci_configure_ep_in(dev, 4u)) {
        dma_free_pages(ring_buf, RING_SIZE * sizeof(xhci_trb_t));
        return false;
    }

    uint16_t rpt_len = dev->ep_in_mps ? dev->ep_in_mps : 8u;
    if (rpt_len > 64u) rpt_len = 64u;

    if (iface_proto == USB_PROTO_KEYBOARD || (iface_subclass != USB_SUBCLASS_BOOT && iface_proto == 0u)) {
        dev->kbd_rpt_buf = (uint8_t *)dma_alloc_pages(64u, &dev->kbd_rpt_phys);
        if (!dev->kbd_rpt_buf) {
            dma_free_pages(ring_buf, RING_SIZE * sizeof(xhci_trb_t));
            return false;
        }
        memset(dev->kbd_rpt_buf, 0, 64u);
        dev->role = DEV_ROLE_HID_KBD;
        g_kbd_state.iface_num = iface_num;
        g_kbd_state.rpt_len = rpt_len;
        g_kbd_dev = *dev;
        g_kbd_ready = true;
        hid_queue_kbd_poll(&g_kbd_dev);
    } else if (iface_proto == USB_PROTO_MOUSE) {
        dev->mouse_rpt_buf = (uint8_t *)dma_alloc_pages(64u, &dev->mouse_rpt_phys);
        if (!dev->mouse_rpt_buf) {
            dma_free_pages(ring_buf, RING_SIZE * sizeof(xhci_trb_t));
            return false;
        }
        memset(dev->mouse_rpt_buf, 0, 64u);
        dev->role = DEV_ROLE_HID_MOUSE;
        g_mouse_dev = *dev;
        g_mouse_ready = true;
        hid_queue_mouse_poll(&g_mouse_dev);
    } else {
        dev->role = DEV_ROLE_UNKNOWN;
    }
    return true;
}

void hid_process_kbd_report_ex(const uint8_t *rpt, uint16_t len) {
    if (!rpt || len < 3u) return;

    uint8_t mods = rpt[0];
    g_kbd_state.ctrl  = ((mods & 0x11u) != 0);
    g_kbd_state.shift = ((mods & 0x22u) != 0);
    g_kbd_state.alt   = ((mods & 0x44u) != 0);
    g_kbd_state.gui   = ((mods & 0x88u) != 0);

    uint8_t max_keys = (len > 8u) ? 8u : (uint8_t)(len - 2u);
    if (max_keys > 6u) max_keys = 6u;

    bool current_keys[256] = {0};
    uint64_t now = apic_ticks();

    for (uint8_t i = 0; i < max_keys; i++) {
        uint8_t raw_code = rpt[2u + i];

        if (raw_code == 0u || raw_code == 1u)
            continue;

        current_keys[raw_code] = true;

        bool emit = false;

        if (!g_key_held[raw_code]) {
            g_key_held[raw_code] = true;
            g_key_repeat_tick[raw_code] = now + 500;
            emit = true;
        } else if (now >= g_key_repeat_tick[raw_code]) {
            g_key_repeat_tick[raw_code] = now + 33;
            emit = true;
        }

        if (!emit)
            continue;

        if (raw_code == 0x39u) {
            g_kbd_state.caps_lock = !g_kbd_state.caps_lock;
            continue;
        }

        uint8_t effective = hid_apply_fn_layer(raw_code, g_kbd_state.fn);

        if (effective != 0u) {
            char ch = hid_usage_to_ascii_ex(
                effective,
                g_kbd_state.shift,
                g_kbd_state.caps_lock);

            if (g_kbd_state.ctrl && ch >= 'a' && ch <= 'z') {
                ch = (char)(ch - 'a' + 1);
            }

            if (ch) {
                key_push(ch);
            }
        }
    }

    for (uint32_t usage = 0; usage < 256u; usage++) {
        if (g_key_held[usage] && !current_keys[usage]) {
            g_key_held[usage] = false;
            g_key_repeat_tick[usage] = 0;
        }
    }
}

static bool usb_clear_endpoint_halt(usb_device_t *dev, uint8_t ep_addr) {
    if (!dev || !dev->hc || ep_addr == 0u) return false;
    bool ok = usb_control_transfer(dev, 0x02u, USB_REQ_CLEAR_FEATURE,
                                   USB_FEAT_ENDPOINT_HALT, (uint16_t)ep_addr, 0u,
                                   NULL, 0u);
    sprintf("[msc] clear_halt ep=0x%x ok=%d\n", (unsigned)ep_addr, (int)ok);
    return ok;
}


void hid_process_kbd_report(const uint8_t rpt[8]) {
    hid_process_kbd_report_ex(rpt, g_kbd_state.rpt_len ? g_kbd_state.rpt_len : 8u);
}

void hid_process_mouse_report(const uint8_t rpt[4]) {
    if (!rpt) return;
    uint8_t buttons = rpt[0];
    uint8_t newly_pressed = (uint8_t)(buttons & (uint8_t)~g_prev_mouse_buttons);
    g_prev_mouse_buttons = buttons;

    g_mouse_state.buttons = buttons;
    g_mouse_state.dx = (int8_t)rpt[1];
    g_mouse_state.dy = (int8_t)rpt[2];
    g_mouse_state.wheel = (int8_t)rpt[3];

    if (newly_pressed & 0x01u) {
        key_push('\n');
    }
}

bool msc_bulk_transfer(usb_device_t *dev, bool dir_in,
                       void *buf, phys_addr_t phys, uint32_t len) {
    (void)buf;
    if (!dev || !dev->hc || phys == 0u || len == 0u) {
        sprintf("[msc] bulk invalid args dev=%p hc=%p phys=0x%x len=%u\n",
                dev, dev ? dev->hc : NULL, (unsigned)phys, (unsigned)len);
        return false;
    }

    xhci_ring_t *ring = dir_in ? &dev->ep_in_ring : &dev->ep_out_ring;
    uint8_t dci = dir_in ? dev->ep_in_dci : dev->ep_out_dci;

    sprintf("[msc] bulk start dir=%s dci=%u phys=0x%x len=%u\n",
            dir_in ? "IN" : "OUT", (unsigned)dci, (unsigned)phys, (unsigned)len);

    io_barrier();
    ring_enqueue(ring, (uint64_t)phys, len, (TRB_NORMAL << 10) | (1u << 5));
    ring_doorbell(dev->hc, dev->slot_id, dci);

    xhci_trb_t evt;
    if (!xhci_wait_event(dev->hc, TRB_TRANSFER_EVT, &evt)) {
        sprintf("[msc] bulk timeout dir=%s dci=%u len=%u\n",
                dir_in ? "IN" : "OUT", (unsigned)dci, (unsigned)len);
        return false;
    }
    io_barrier();

    uint8_t cc = (uint8_t)((evt.status >> 24) & 0xFFu);
    uint32_t rem = evt.status & 0x00FFFFFFu;
    sprintf("[msc] bulk done dir=%s dci=%u cc=%u rem=%u\n",
            dir_in ? "IN" : "OUT", (unsigned)dci, (unsigned)cc, (unsigned)rem);

    if (cc == XHCI_CC_STALL_ERROR) {
        usb_clear_endpoint_halt(dev, msc_ep_addr_from_dci(dci, dir_in));
        return false;
    }
    return (cc == XHCI_CC_SUCCESS || cc == XHCI_CC_SHORT_PACKET);
}

bool msc_scsi_command(usb_device_t *dev, const uint8_t *cdb, uint8_t cdb_len,
                      bool data_in, void *data_buf, phys_addr_t data_phys, uint32_t data_len) {
    if (!dev || !cdb || cdb_len == 0u) return false;
    if (data_len > 0u && (!data_buf || data_phys == 0u)) return false;

    phys_addr_t cbw_phys = 0, csw_phys = 0;
    msc_cbw_t *cbw = (msc_cbw_t *)dma_alloc_pages(64u, &cbw_phys);
    msc_csw_t *csw = (msc_csw_t *)dma_alloc_pages(64u, &csw_phys);
    if (!cbw || !csw) {
        sprintf("[msc] cbw/csw alloc failed cbw=%p csw=%p\n", cbw, csw);
        if (cbw) dma_free_pages(cbw, 64u);
        if (csw) dma_free_pages(csw, 64u);
        return false;
    }

    memset(cbw, 0, 64u);
    cbw->signature = CBW_SIGNATURE;
    cbw->tag = ++dev->msc_tag;
    cbw->data_transfer_length = data_len;
    cbw->flags = (data_len > 0u && data_in) ? CBW_FLAG_IN : CBW_FLAG_OUT;
    cbw->lun = 0u;
    cbw->cb_length = (cdb_len > 16u) ? 16u : cdb_len;
    for (uint8_t i = 0; i < cbw->cb_length; i++) cbw->cb[i] = cdb[i];

    memset(csw, 0, 64u);

    sprintf("[msc] scsi op=0x%x tag=%u dlen=%u dir=%s\n",
            (unsigned)cdb[0], (unsigned)cbw->tag, (unsigned)data_len, data_in ? "IN" : "OUT");

    bool ok = msc_bulk_transfer(dev, false, cbw, cbw_phys, 31u);
    if (!ok) {
        sprintf("[msc] cbw stage failed op=0x%x\n", (unsigned)cdb[0]);
    }
    if (ok && data_len > 0u) {
        ok = msc_bulk_transfer(dev, data_in, data_buf, data_phys, data_len);
        if (!ok) {
            sprintf("[msc] data stage failed op=0x%x len=%u\n", (unsigned)cdb[0], (unsigned)data_len);
        }
    }
    if (ok) {
        ok = msc_bulk_transfer(dev, true, csw, csw_phys, 13u);
        if (!ok) {
            sprintf("[msc] csw stage failed op=0x%x\n", (unsigned)cdb[0]);
        }
    }
    if (ok && (csw->signature != CSW_SIGNATURE || csw->tag != cbw->tag || csw->status != 0u)) {
        sprintf("[msc] bad csw sig=0x%x tag=%u/%u status=%u res=%u\n",
                (unsigned)csw->signature, (unsigned)csw->tag, (unsigned)cbw->tag,
                (unsigned)csw->status, (unsigned)csw->data_residue);
        ok = false;
    }
    if (ok) {
        sprintf("[msc] scsi ok op=0x%x tag=%u\n", (unsigned)cdb[0], (unsigned)cbw->tag);
    }

    dma_free_pages(cbw, 64u);
    dma_free_pages(csw, 64u);
    return ok;
}

bool msc_init_device(usb_device_t *dev) {
    if (!dev || !dev->hc) return false;

    sprintf("[msc] init_device slot=%u in_dci=%u out_dci=%u\n",
            (unsigned)dev->slot_id, (unsigned)dev->ep_in_dci, (unsigned)dev->ep_out_dci);

    phys_addr_t in_phys = 0, out_phys = 0, cap_phys = 0;
    xhci_trb_t *in_buf = (xhci_trb_t *)dma_alloc_pages(RING_SIZE * sizeof(xhci_trb_t), &in_phys);
    xhci_trb_t *out_buf = (xhci_trb_t *)dma_alloc_pages(RING_SIZE * sizeof(xhci_trb_t), &out_phys);
    uint8_t *cap_buf = (uint8_t *)dma_alloc_pages(64u, &cap_phys);
    if (!in_buf || !out_buf || !cap_buf) {
        sprintf("[msc] init alloc failed in=%p out=%p cap=%p\n", in_buf, out_buf, cap_buf);
        if (in_buf) dma_free_pages(in_buf, RING_SIZE * sizeof(xhci_trb_t));
        if (out_buf) dma_free_pages(out_buf, RING_SIZE * sizeof(xhci_trb_t));
        if (cap_buf) dma_free_pages(cap_buf, 64u);
        return false;
    }
    memset(in_buf, 0, RING_SIZE * sizeof(xhci_trb_t));
    memset(out_buf, 0, RING_SIZE * sizeof(xhci_trb_t));
    memset(cap_buf, 0, 64u);

    ring_init(&dev->ep_in_ring, in_buf, in_phys);
    ring_init(&dev->ep_out_ring, out_buf, out_phys);
    if (!xhci_configure_msc_endpoints(dev)) {
        dma_free_pages(in_buf, RING_SIZE * sizeof(xhci_trb_t));
        dma_free_pages(out_buf, RING_SIZE * sizeof(xhci_trb_t));
        dma_free_pages(cap_buf, 64u);
        return false;
    }

    dev->role = DEV_ROLE_MSC;
    dev->block_size = BLOCK_SIZE;
    dev->block_count = 0u;

    uint8_t cdb_tur[6] = { SCSI_OP_TEST_UNIT_READY, 0, 0, 0, 0, 0 };
    for (int retry = 0; retry < 5; retry++) {
        sprintf("[msc] tur attempt %d\n", retry + 1);
        if (msc_scsi_command(dev, cdb_tur, 6u, false, NULL, 0u, 0u)) break;
        sleep_ms(20);
    }

    uint8_t cdb_read_cap[10] = { SCSI_OP_READ_CAP_10, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    if (msc_scsi_command(dev, cdb_read_cap, 10u, true, cap_buf, cap_phys, 8u)) {
        uint32_t last_lba = ((uint32_t)cap_buf[0] << 24) |
                          ((uint32_t)cap_buf[1] << 16) |
                          ((uint32_t)cap_buf[2] << 8)  |
                          ((uint32_t)cap_buf[3]);
        uint32_t blk_sz = ((uint32_t)cap_buf[4] << 24) |
                        ((uint32_t)cap_buf[5] << 16) |
                        ((uint32_t)cap_buf[6] << 8)  |
                        ((uint32_t)cap_buf[7]);
        sprintf("[msc] read_cap raw last_lba=%u blk_sz=%u\n", (unsigned)last_lba, (unsigned)blk_sz);
        if (blk_sz > 0u) {
            dev->block_size = blk_sz;
            dev->block_count = (uint64_t)last_lba + 1u;
        }
    } else {
        sprintf("[msc] read_cap failed\n");
    }

    dma_free_pages(cap_buf, 64u);
    g_msc_dev = *dev;
    g_msc_ready = true;
    sprintf("[msc] ready blocks=%u blk_sz=%u\n",
            (unsigned)g_msc_dev.block_count, (unsigned)g_msc_dev.block_size);
    return true;
}

bool usb_enumerate_slot(xhci_ctrl_t *hc, uint8_t port_id, usb_device_t *out_dev) {
    if (!hc || !out_dev || port_id == 0u) return false;

    sprintf("[usb] enum port=%u\n", (unsigned)port_id);

    ring_enqueue(&hc->cmd_ring, 0u, 0u, TRB_ENABLE_SLOT << 10);
    ring_doorbell(hc, 0u, 0u);

    xhci_trb_t cmd_evt;
    if (!xhci_wait_event(hc, TRB_CMD_COMP_EVT, &cmd_evt)) return false;
    uint8_t slot_id = (uint8_t)((cmd_evt.control >> 24) & 0xFFu);
    sprintf("[usb] enabled slot=%u\n", (unsigned)slot_id);
    if (slot_id == 0u) return false;

    *out_dev = (usb_device_t){0};
    out_dev->hc = hc;
    out_dev->slot_id = slot_id;
    out_dev->port_id = port_id;
    out_dev->ep_in_dci = 3u;
    out_dev->ep_out_dci = 2u;

    phys_addr_t ep0_phys = 0, dev_ctx_phys = 0, in_ctx_phys = 0;
    xhci_trb_t *ep0_buf = (xhci_trb_t *)dma_alloc_pages(RING_SIZE * sizeof(xhci_trb_t), &ep0_phys);
    void *dev_ctx = dma_alloc_pages(2048u, &dev_ctx_phys);
    uint32_t *in_ctx = (uint32_t *)dma_alloc_pages(2048u, &in_ctx_phys);
    if (!ep0_buf || !dev_ctx || !in_ctx) {
        if (ep0_buf) dma_free_pages(ep0_buf, RING_SIZE * sizeof(xhci_trb_t));
        if (dev_ctx) dma_free_pages(dev_ctx, 2048u);
        if (in_ctx) dma_free_pages(in_ctx, 2048u);
        return false;
    }
    memset(ep0_buf, 0, RING_SIZE * sizeof(xhci_trb_t));
    memset(dev_ctx, 0, 2048u);
    memset(in_ctx, 0, 2048u);

    ring_init(&out_dev->ep0_ring, ep0_buf, ep0_phys);
    hc->dcbaa[slot_id] = (uint64_t)dev_ctx_phys;

    uint32_t speed = xhci_port_speed(hc, port_id);
    uint16_t ep0_mps = xhci_default_ep0_mps(speed);
    sprintf("[usb] slot=%u speed=%u ep0_mps=%u\n", (unsigned)slot_id, (unsigned)speed, (unsigned)ep0_mps);
    uint32_t *in_slot = &in_ctx[8];
    uint32_t *in_ep0  = &in_ctx[16];

    in_ctx[0] = 0u;
    in_ctx[1] = (1u << 0) | (1u << 1);
    in_slot[0] = CTX_SLOT_DW0(0u, speed, 0u, 0u, 1u);
    in_slot[1] = CTX_SLOT_DW1(port_id, 0u);

    in_ep0[1] = CTX_EP_DW1(3u, 4u, 0u, 0u, ep0_mps);
    uint64_t ep0_deq = (uint64_t)ep0_phys | 1u;
    in_ep0[2] = (uint32_t)(ep0_deq & 0xFFFFFFFFu);
    in_ep0[3] = (uint32_t)(ep0_deq >> 32);
    in_ep0[4] = ep0_mps;

    io_barrier();
    ring_enqueue(&hc->cmd_ring, (uint64_t)in_ctx_phys, 0u,
                 (TRB_ADDRESS_DEV << 10) | ((uint32_t)slot_id << 24));
    ring_doorbell(hc, 0u, 0u);
    if (!xhci_wait_event(hc, TRB_CMD_COMP_EVT, &cmd_evt)) {
        sprintf("[usb] address_dev timeout slot=%u\n", (unsigned)slot_id);
        dma_free_pages(in_ctx, 2048u);
        dma_free_pages(ep0_buf, RING_SIZE * sizeof(xhci_trb_t));
        dma_free_pages(dev_ctx, 2048u);
        hc->dcbaa[slot_id] = 0u;
        return false;
    }
    dma_free_pages(in_ctx, 2048u);

    phys_addr_t desc_phys = 0;
    uint8_t *desc = (uint8_t *)dma_alloc_pages(4096u, &desc_phys);
    if (!desc) {
        dma_free_pages(ep0_buf, RING_SIZE * sizeof(xhci_trb_t));
        dma_free_pages(dev_ctx, 2048u);
        hc->dcbaa[slot_id] = 0u;
        return false;
    }

    if (!usb_control_transfer(out_dev, 0x80u, USB_REQ_GET_DESCRIPTOR,
                              (USB_DESC_DEVICE << 8) | 0u, 0u, 18u, desc, desc_phys)) {
        dma_free_pages(desc, 4096u);
        return false;
    }

    if (!usb_control_transfer(out_dev, 0x80u, USB_REQ_GET_DESCRIPTOR,
                              (USB_DESC_CONFIGURATION << 8) | 0u, 0u, 9u, desc, desc_phys)) {
        dma_free_pages(desc, 4096u);
        return false;
    }

    uint16_t total_len = (uint16_t)(desc[2] | (desc[3] << 8));
    if (total_len < 9u) total_len = 9u;
    if (total_len > 4096u) total_len = 4096u;
    sprintf("[usb] cfg total_len=%u\n", (unsigned)total_len);

    if (!usb_control_transfer(out_dev, 0x80u, USB_REQ_GET_DESCRIPTOR,
                              (USB_DESC_CONFIGURATION << 8) | 0u, 0u, total_len, desc, desc_phys)) {
        dma_free_pages(desc, 4096u);
        return false;
    }

    uint8_t cfg_val = desc[5];
    uint8_t if_num = 0u, if_class = 0u, if_subclass = 0u, if_proto = 0u;
    bool selected_iface = false;
    bool in_selected_iface = false;

    for (uint16_t i = 0; i + 1u < total_len; ) {
        uint8_t bLength = desc[i];
        uint8_t bType = desc[i + 1u];
        if (bLength == 0u || (uint16_t)(i + bLength) > total_len) break;

        if (bType == 4u && bLength >= 9u) {
            uint8_t cand_num   = desc[i + 2u];
            uint8_t cand_class = desc[i + 5u];
            uint8_t cand_sub   = desc[i + 6u];
            uint8_t cand_proto = desc[i + 7u];

            bool is_target_iface =
                (!selected_iface) &&
                ((cand_class == USB_CLASS_HID) ||
                 (cand_class == USB_CLASS_MSC && cand_sub == MSC_SUBCLASS_SCSI && cand_proto == MSC_PROTO_BOT) ||
                 (if_class == 0u));

            if (is_target_iface) {
                if_num = cand_num;
                if_class = cand_class;
                if_subclass = cand_sub;
                if_proto = cand_proto;
                in_selected_iface = true;
                if (cand_class == USB_CLASS_HID ||
                    (cand_class == USB_CLASS_MSC && cand_sub == MSC_SUBCLASS_SCSI && cand_proto == MSC_PROTO_BOT)) {
                    selected_iface = true;
                }
            } else {
                in_selected_iface = false;
            }
        } else if (bType == 5u && bLength >= 7u && in_selected_iface) {
            uint8_t ep_addr = desc[i + 2u];
            uint8_t ep_attr = desc[i + 3u] & 0x03u;
            uint16_t mps = (uint16_t)(desc[i + 4u] | (desc[i + 5u] << 8));
            uint8_t ep_num = ep_addr & 0x0Fu;
            if (ep_addr & 0x80u) {
                out_dev->ep_in_dci = (uint8_t)(ep_num * 2u + 1u);
                out_dev->ep_in_type = ep_attr;
                out_dev->ep_in_mps = mps;
            } else {
                out_dev->ep_out_dci = (uint8_t)(ep_num * 2u);
                out_dev->ep_out_type = ep_attr;
                out_dev->ep_out_mps = mps;
            }
        }
        i = (uint16_t)(i + bLength);
    }

    dma_free_pages(desc, 4096u);

    sprintf("[usb] selected if=%u class=0x%x sub=0x%x proto=0x%x in_dci=%u out_dci=%u\n",
            (unsigned)if_num, (unsigned)if_class, (unsigned)if_subclass, (unsigned)if_proto,
            (unsigned)out_dev->ep_in_dci, (unsigned)out_dev->ep_out_dci);

    if (!usb_control_transfer(out_dev, 0x00u, USB_REQ_SET_CONFIGURATION,
                              cfg_val, 0u, 0u, NULL, 0u)) {
        return false;
    }

    if (if_class == USB_CLASS_HID) {
        return hid_init_device(out_dev, if_subclass, if_proto, if_num);
    }
    if (if_class == USB_CLASS_MSC && if_subclass == MSC_SUBCLASS_SCSI && if_proto == MSC_PROTO_BOT) {
        return msc_init_device(out_dev);
    }

    out_dev->role = DEV_ROLE_UNKNOWN;
    return true;
}

bool xhci_find_controller(uint64_t *out_bar0_phys) {
    if (!out_bar0_phys) return false;
    for (uint16_t bus = 0; bus < 256u; bus++) {
        for (uint8_t dev = 0; dev < 32u; dev++) {
            uint32_t id = pci_read_32((uint8_t)bus, dev, 0u, 0x00u);
            if (id == 0xFFFFFFFFu) continue;
            uint32_t class_reg = pci_read_32((uint8_t)bus, dev, 0u, 0x08u);
            uint8_t base_class = (uint8_t)((class_reg >> 24) & 0xFFu);
            uint8_t sub_class  = (uint8_t)((class_reg >> 16) & 0xFFu);
            uint8_t prog_if    = (uint8_t)((class_reg >> 8)  & 0xFFu);
            if (base_class == 0x0Cu && sub_class == 0x03u && prog_if == 0x30u) {
                pci_enable_device((uint8_t)bus, dev, 0u);
                pci_bar_t bar0 = pci_get_bar((uint8_t)bus, dev, 0u, 0u);
                if (bar0.address != 0u) {
                    *out_bar0_phys = bar0.address;
                    sprintf("[xhci] found pci %u:%u bar0=0x%x\n",
                            (unsigned)bus, (unsigned)dev, (unsigned)bar0.address);
                    return true;
                }
            }
        }
    }
    sprintf("[xhci] controller not found\n");
    return false;
}

bool usb_msc_present(void) {
    return g_msc_ready;
}

uint64_t usb_msc_sector_count(void) {
    return g_msc_ready ? g_msc_dev.block_count : 0u;
}

bool usb_msc_ensure_bounce(void) {
    if (g_msc_bounce_buf != NULL) return true;
    g_msc_bounce_buf = (uint8_t *)dma_alloc_pages(PAGE_SIZE, &g_msc_bounce_phys);
    if (g_msc_bounce_buf != NULL) {
        memset(g_msc_bounce_buf, 0, PAGE_SIZE);
        sprintf("[msc] bounce alloc virt=%p phys=0x%x\n",
                g_msc_bounce_buf, (unsigned)g_msc_bounce_phys);
    }
    return g_msc_bounce_buf != NULL;
}

// read a sector
int usb_msc_read_sector(uint64_t lba, uint8_t *buffer) {
    sprintf("[msc] read_sector enter lba=%u buf=%p ready=%d\n",
            (unsigned)lba, buffer, (int)g_msc_ready);
    if (!g_msc_ready || !buffer || !usb_msc_ensure_bounce()) {
        sprintf("[msc] read_sector guard1 fail\n");
        return -1;
    }
    if (g_msc_dev.block_count > 0u && lba >= g_msc_dev.block_count) {
        sprintf("[msc] read_sector oob lba=%u count=%u\n",
                (unsigned)lba, (unsigned)g_msc_dev.block_count);
        return -1;
    }

    uint32_t xfer_len = g_msc_dev.block_size ? g_msc_dev.block_size : BLOCK_SIZE;
    if (xfer_len > PAGE_SIZE || xfer_len < BLOCK_SIZE) {
        sprintf("[msc] read_sector bad xfer_len=%u\n", (unsigned)xfer_len);
        return -1;
    }

    uint32_t lba32 = (uint32_t)lba;
    uint8_t cdb[10] = {
        SCSI_OP_READ_10, 0u,
        (uint8_t)(lba32 >> 24), (uint8_t)(lba32 >> 16),
        (uint8_t)(lba32 >> 8),  (uint8_t)(lba32),
        0u, 0u, 1u, 0u
    };

    if (!msc_scsi_command(&g_msc_dev, cdb, 10u, true,
                          g_msc_bounce_buf, g_msc_bounce_phys, xfer_len)) {
        sprintf("[msc] read_sector scsi fail lba=%u\n", (unsigned)lba);
        return -1;
    }
    for (uint32_t i = 0; i < BLOCK_SIZE; i++) buffer[i] = g_msc_bounce_buf[i];
    sprintf("[msc] read_sector ok lba=%u b0=0x%x\n", (unsigned)lba, (unsigned)buffer[0]);
    return 0;
}

// write a sector
int usb_msc_write_sector(uint64_t lba, const uint8_t *buffer) {
    sprintf("[msc] write_sector enter lba=%u buf=%p ready=%d\n",
            (unsigned)lba, buffer, (int)g_msc_ready);
    if (!g_msc_ready || !buffer || !usb_msc_ensure_bounce()) {
        sprintf("[msc] write_sector guard1 fail\n");
        return -1;
    }
    if (g_msc_dev.block_count > 0u && lba >= g_msc_dev.block_count) {
        sprintf("[msc] write_sector oob lba=%u count=%u\n",
                (unsigned)lba, (unsigned)g_msc_dev.block_count);
        return -1;
    }

    uint32_t xfer_len = g_msc_dev.block_size ? g_msc_dev.block_size : BLOCK_SIZE;
    if (xfer_len > PAGE_SIZE || xfer_len < BLOCK_SIZE) {
        sprintf("[msc] write_sector bad xfer_len=%u\n", (unsigned)xfer_len);
        return -1;
    }

    for (uint32_t i = 0; i < PAGE_SIZE; i++) g_msc_bounce_buf[i] = 0u;
    for (uint32_t i = 0; i < BLOCK_SIZE; i++) g_msc_bounce_buf[i] = buffer[i];

    uint32_t lba32 = (uint32_t)lba;
    uint8_t cdb[10] = {
        SCSI_OP_WRITE_10, 0u,
        (uint8_t)(lba32 >> 24), (uint8_t)(lba32 >> 16),
        (uint8_t)(lba32 >> 8),  (uint8_t)(lba32),
        0u, 0u, 1u, 0u
    };

    if (!msc_scsi_command(&g_msc_dev, cdb, 10u, false,
                          g_msc_bounce_buf, g_msc_bounce_phys, xfer_len)) {
        sprintf("[msc] write_sector scsi fail lba=%u\n", (unsigned)lba);
        return -1;
    }
    sprintf("[msc] write_sector ok lba=%u\n", (unsigned)lba);
    return 0;
}

void hid_poll_events(void) {
    xhci_trb_t evt;
    while (xhci_poll_once(&g_xhci, TRB_TRANSFER_EVT, &evt)) {
        uint8_t slot = (uint8_t)((evt.control >> 24) & 0xFFu);
        uint8_t ep_id = (uint8_t)((evt.control >> 16) & 0x1Fu);

        if (g_kbd_ready && slot == g_kbd_dev.slot_id && ep_id == g_kbd_dev.ep_in_dci) {
            hid_process_kbd_report(g_kbd_dev.kbd_rpt_buf);
            hid_queue_kbd_poll(&g_kbd_dev);
        } else if (g_mouse_ready && slot == g_mouse_dev.slot_id && ep_id == g_mouse_dev.ep_in_dci) {
            hid_process_mouse_report(g_mouse_dev.mouse_rpt_buf);
            hid_queue_mouse_poll(&g_mouse_dev);
        } else {
            pending_evt_push(&evt);
        }
    }
}

int init_keyboard(void) {
    uint64_t bar0_phys = 0;
    if (!xhci_find_controller(&bar0_phys)) return -1;

    void *bar0_virt = page_map_mmio(bar0_phys, 0x10000u);
    if (!bar0_virt) return -1;

    if (!xhci_init(&g_xhci, (volatile uint8_t *)bar0_virt)) return -1;

    g_key_head = 0;
    g_key_tail = 0;
    g_pending_head = 0;
    g_pending_tail = 0;
    for (int i = 0; i < 6; i++) g_prev_keys[i] = 0;
    g_prev_mouse_buttons = 0;
    g_kbd_state = (hid_kbd_state_t){0};
    g_mouse_state = (hid_mouse_state_t){0};

    for (int i = 0; i < 256; i++) {
        g_key_held[i] = false;
        g_key_repeat_tick[i] = 0;
    }

    for (uint32_t port = 1u; port <= g_xhci.max_ports; port++) {
        if (xhci_reset_port(&g_xhci, port)) {
            usb_device_t dev;
            usb_enumerate_slot(&g_xhci, (uint8_t)port, &dev);
        }
    }

    sprintf("[usb] scan done kbd=%d mouse=%d msc=%d\n",
            (int)g_kbd_ready, (int)g_mouse_ready, (int)g_msc_ready);
    return (g_kbd_ready || g_mouse_ready || g_msc_ready) ? 0 : -1;
}

char get_key(void) {
    char c = 0;
    if (key_pop(&c)) return c;

    hid_poll_events();

    if (key_pop(&c)) return c;
    return 0;
}

const xhci_msc_vtable xhci_msc_default_vtable = {
    .bulk_transfer = msc_bulk_transfer,
    .scsi_command = msc_scsi_command,
    .init_device = msc_init_device,
    .present = usb_msc_present,
    .sector_count = usb_msc_sector_count,
    .ensure_bounce = usb_msc_ensure_bounce,
    .read_sector = usb_msc_read_sector,
    .write_sector = usb_msc_write_sector,
};

const xhci_hid_vtable xhci_hid_default_vtable = {
    .init_device = hid_init_device,
    .queue_kbd_poll = hid_queue_kbd_poll,
    .queue_mouse_poll = hid_queue_mouse_poll,
    .poll_events = hid_poll_events,
    .process_kbd_report_ex = hid_process_kbd_report_ex,
    .process_kbd_report = hid_process_kbd_report,
    .process_mouse_report = hid_process_mouse_report,
    .set_fn_state = hid_set_fn_state,
    .toggle_fn_state = hid_toggle_fn_state,
    .get_fn_state = hid_get_fn_state,
    .usage_to_ascii_ex = hid_usage_to_ascii_ex,
    .usage_to_ascii = hid_usage_to_ascii,
    .key_push = key_push,
    .key_pop = key_pop,
    .init_keyboard = init_keyboard,
    .get_key = get_key,
};

const xhci_vtable xhci = {
    .dma_alloc_pages = dma_alloc_pages,
    .dma_free_pages = dma_free_pages,
    .ring_init = ring_init,
    .ring_enqueue = ring_enqueue,
    .ring_doorbell = ring_doorbell,
    .find_controller = xhci_find_controller,
    .init = xhci_init,
    .wait_event = xhci_wait_event,
    .port_speed = xhci_port_speed,
    .default_ep0_mps = xhci_default_ep0_mps,
    .reset_port = xhci_reset_port,
    .configure_ep_in = xhci_configure_ep_in,
    .configure_msc_endpoints = xhci_configure_msc_endpoints,
    .enumerate_slot = usb_enumerate_slot,
    .hid = &xhci_hid_default_vtable,
    .msc = &xhci_msc_default_vtable,
};