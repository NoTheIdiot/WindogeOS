#include <dogeio.h>
#include <io.h>
#include <string.h>

extern uintptr_t hhdm_offset;

static nvme_controller_t g_ctrls[NVME_MAX_CONTROLLERS];
static int               g_ctrl_count = 0;
static volatile uint64_t g_nvme_now_ms = 0;

static inline void *nvme_phys_to_virt(uint64_t phys)
{
    return (void *)(hhdm_offset + (uintptr_t)phys);
}

static void nvme_tick_ms_impl(void)
{
    g_nvme_now_ms++;
}

static void nvme_add_ms_impl(uint64_t ms)
{
    g_nvme_now_ms += ms;
}

static int wait_csts_rdy(nvme_controller_t *c, bool want_ready, uint32_t timeout_ms)
{
    uint64_t deadline = g_nvme_now_ms + timeout_ms;
    for (;;) {
        uint32_t csts = mmio_read32(c->bar0_virt + NVME_REG_CSTS);
        if (csts & NVME_CSTS_CFS) {
            return -1;
        }
        bool is_ready = (csts & NVME_CSTS_RDY) != 0;
        if (is_ready == want_ready) {
            return 0;
        }
        if (g_nvme_now_ms >= deadline) {
            return -2;
        }
        nop();
    }
}

static int nvme_queue_init(nvme_controller_t *c, nvme_queue_t *q, uint16_t qid, uint16_t depth)
{
    memset(q, 0, sizeof(*q));
    q->qid      = qid;
    q->depth    = depth;
    q->cq_phase = 1;
    q->next_cid = 1;

    q->sq_phys       = page_allocate();
    q->cq_phys       = page_allocate();
    q->prp_list_phys = page_allocate();
    if (!q->sq_phys || !q->cq_phys || !q->prp_list_phys) {
        return -1;
    }

    q->sq_virt       = (nvme_sqe_t *)nvme_phys_to_virt(q->sq_phys);
    q->cq_virt       = (nvme_cqe_t *)nvme_phys_to_virt(q->cq_phys);
    q->prp_list_virt = (uint64_t *)nvme_phys_to_virt(q->prp_list_phys);

    page_zero((uint8_t *)q->sq_virt);
    page_zero((uint8_t *)q->cq_virt);
    page_zero((uint8_t *)q->prp_list_virt);

    uintptr_t db_base = c->bar0_virt + NVME_REG_DBS;
    q->sq_db = db_base + (2ULL * qid) * c->db_stride_bytes;
    q->cq_db = db_base + (2ULL * qid + 1ULL) * c->db_stride_bytes;
    return 0;
}

static int nvme_build_prp_pages(nvme_queue_t *q, const uint64_t *page_phys, size_t num_pages,
                                size_t len, uint64_t *prp1, uint64_t *prp2)
{
    if (len == 0 || num_pages == 0) return -1;

    *prp1 = page_phys[0];
    *prp2 = 0;

    if (len <= NVME_PAGE_SIZE) {
        return 0;
    }

    if (num_pages == 2) {
        *prp2 = page_phys[1];
        return 0;
    }

    if (num_pages - 1u > NVME_PRP_ENTRIES) {
        return -1;
    }

    page_zero((uint8_t *)q->prp_list_virt);
    for (size_t i = 1; i < num_pages; i++) {
        q->prp_list_virt[i - 1u] = page_phys[i];
    }

    *prp2 = q->prp_list_phys;
    return 0;
}

static int nvme_reset_impl(nvme_controller_t *c)
{
    if (!c || !c->bar0_virt) return -1;
    uint32_t cc = mmio_read32(c->bar0_virt + NVME_REG_CC);
    mmio_write32(c->bar0_virt + NVME_REG_CC, cc & ~NVME_CC_EN);
    return wait_csts_rdy(c, false, c->timeout_ms_default);
}

static int nvme_submit_impl(nvme_controller_t *c, nvme_queue_t *q, const nvme_sqe_t *cmd_in,
                            uint32_t timeout_ms, nvme_cqe_t *cqe_out)
{
    (void)c;
    if (!q || !cmd_in) return -1;

    uint16_t tail = q->sq_tail;
    uint16_t cid  = q->next_cid++;
    if (q->next_cid == 0) q->next_cid = 1;

    nvme_sqe_t *slot = &q->sq_virt[tail];
    *slot = *cmd_in;
    slot->cdw0 = (slot->cdw0 & 0x0000FFFFu) | ((uint32_t)cid << 16);

    io_barrier();
    q->sq_tail = (uint16_t)((tail + 1u) % q->depth);
    mmio_write32(q->sq_db, q->sq_tail);

    uint64_t deadline = g_nvme_now_ms + timeout_ms;
    for (;;) {
        nvme_cqe_t *cqe = &q->cq_virt[q->cq_head];
        io_barrier();
        uint16_t sp = cqe->status_phase;

        uint8_t phase = (uint8_t)(sp & 0x1u);
        if (phase == q->cq_phase) {
            uint16_t status_code = (uint16_t)(sp >> 1);
            uint16_t matched_cid = cqe->cmd_id;

            if (cqe_out) *cqe_out = *cqe;

            q->cq_head = (uint16_t)((q->cq_head + 1u) % q->depth);
            if (q->cq_head == 0) {
                q->cq_phase ^= 1u;
            }
            mmio_write32(q->cq_db, q->cq_head);

            if (matched_cid != cid) {
                return -3;
            }
            if (status_code != 0) {
                return -4;
            }
            return 0;
        }

        if (g_nvme_now_ms >= deadline) {
            return -2;
        }
        nop();
    }
}

static void nvme_shutdown_ctrl_impl(nvme_controller_t *c)
{
    if (!c || !c->initialized || !c->bar0_virt) return;

    uint32_t cc = mmio_read32(c->bar0_virt + NVME_REG_CC);
    cc &= ~(0x3u << 14);
    cc |= NVME_CC_SHN_NORMAL;
    mmio_write32(c->bar0_virt + NVME_REG_CC, cc);

    uint64_t deadline = g_nvme_now_ms + 3000u;
    while (g_nvme_now_ms < deadline) {
        uint32_t csts = mmio_read32(c->bar0_virt + NVME_REG_CSTS);
        if ((csts & NVME_CSTS_SHST_MASK) == NVME_CSTS_SHST_DONE) break;
        nop();
    }
}

static int nvme_rw_chunk(nvme_block_dev_t *dev, bool is_write, uint64_t lba, uint32_t blocks, void *buf)
{
    if (!dev || !dev->ctrl || !buf || blocks == 0) return -1;

    nvme_controller_t *c = dev->ctrl;
    size_t bytes = (size_t)blocks * (size_t)dev->block_size;
    size_t pages = (bytes + (size_t)NVME_PAGE_SIZE - 1u) / (size_t)NVME_PAGE_SIZE;
    if (pages == 0 || pages > NVME_MAX_CHUNK_PAGES) return -1;

    uint64_t dma_pages[NVME_MAX_CHUNK_PAGES];
    for (size_t i = 0; i < pages; i++) {
        dma_pages[i] = page_allocate();
        if (!dma_pages[i]) return -1;
        page_zero((uint8_t *)nvme_phys_to_virt(dma_pages[i]));
    }

    if (is_write) {
        uint8_t *src_p = (uint8_t *)buf;
        size_t rem = bytes;
        for (size_t i = 0; i < pages; i++) {
            size_t n = (rem < (size_t)NVME_PAGE_SIZE) ? rem : (size_t)NVME_PAGE_SIZE;
            memcpy(nvme_phys_to_virt(dma_pages[i]), src_p, n);
            src_p += n;
            rem -= n;
        }
    }

    uint64_t prp1 = 0, prp2 = 0;
    if (nvme_build_prp_pages(&c->io_q, dma_pages, pages, bytes, &prp1, &prp2) != 0) {
        return -1;
    }

    nvme_sqe_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = is_write ? NVME_NVM_WRITE : NVME_NVM_READ;
    cmd.nsid  = dev->nsid;
    cmd.prp1  = prp1;
    cmd.prp2  = prp2;
    cmd.cdw10 = (uint32_t)(lba & 0xFFFFFFFFULL);
    cmd.cdw11 = (uint32_t)(lba >> 32);
    cmd.cdw12 = (blocks - 1u) & 0xFFFFu;

    io_barrier();
    int rc = nvme_submit_impl(c, &c->io_q, &cmd, c->timeout_ms_default, NULL);
    if (rc == 0 && !is_write) {
        uint8_t *dst_p = (uint8_t *)buf;
        size_t rem = bytes;
        for (size_t i = 0; i < pages; i++) {
            size_t n = (rem < (size_t)NVME_PAGE_SIZE) ? rem : (size_t)NVME_PAGE_SIZE;
            memcpy(dst_p, nvme_phys_to_virt(dma_pages[i]), n);
            dst_p += n;
            rem -= n;
        }
    }

    return rc;
}

static int nvme_flush_impl(nvme_block_dev_t *dev)
{
    if (!dev || !dev->present || !dev->ctrl || !dev->ctrl->initialized) return -1;
    nvme_sqe_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = NVME_NVM_FLUSH;
    cmd.nsid = dev->nsid;
    return nvme_submit_impl(dev->ctrl, &dev->ctrl->io_q, &cmd, dev->ctrl->timeout_ms_default, NULL);
}

static int nvme_identify_and_setup_ns(nvme_controller_t *c)
{
    uint64_t id_phys = page_allocate();
    if (!id_phys) return -1;
    nvme_id_ctrl_t *id_ctrl = (nvme_id_ctrl_t *)nvme_phys_to_virt(id_phys);
    page_zero((uint8_t *)id_ctrl);

    nvme_sqe_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_IDENTIFY;
    cmd.prp1  = id_phys;
    cmd.cdw10 = NVME_CNS_CONTROLLER;

    int rc = nvme_submit_impl(c, &c->admin_q, &cmd, c->timeout_ms_default, NULL);
    if (rc != 0) {
        return rc;
    }

    uint32_t max_mdts_bytes = (id_ctrl->mdts == 0)
        ? (uint32_t)(NVME_MAX_CHUNK_PAGES * NVME_PAGE_SIZE)
        : (c->mps_bytes * (1u << id_ctrl->mdts));

    uint32_t chunk_cap = (uint32_t)(NVME_MAX_CHUNK_PAGES * NVME_PAGE_SIZE);
    c->max_xfer_bytes = (max_mdts_bytes < chunk_cap) ? max_mdts_bytes : chunk_cap;
    if (c->max_xfer_bytes < c->mps_bytes) {
        c->max_xfer_bytes = c->mps_bytes;
    }

    page_zero((uint8_t *)id_ctrl);
    nvme_id_ns_t *id_ns = (nvme_id_ns_t *)id_ctrl;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_IDENTIFY;
    cmd.nsid  = 1u;
    cmd.prp1  = id_phys;
    cmd.cdw10 = NVME_CNS_NAMESPACE;

    rc = nvme_submit_impl(c, &c->admin_q, &cmd, c->timeout_ms_default, NULL);
    if (rc == 0 && id_ns->nsze > 0) {
        uint8_t flbas_idx = (uint8_t)(id_ns->flbas & 0x0Fu);
        uint8_t ds        = id_ns->lbaf[flbas_idx].ds;
        if (ds >= 9 && ds <= 16) {
            c->ns[0].ctrl        = c;
            c->ns[0].nsid        = 1u;
            c->ns[0].block_size  = 1u << ds;
            c->ns[0].block_count = id_ns->nsze;
            c->ns[0].present     = true;
            c->num_ns            = 1u;
        }
    }

    return 0;
}

static int nvme_probe_impl(uint8_t bus, uint8_t dev, uint8_t func)
{
    if (g_ctrl_count >= NVME_MAX_CONTROLLERS) return -1;

    uint32_t cmd_reg = pci_read_32(bus, dev, func, PCI_CFG_COMMAND);
    cmd_reg |= (PCI_CMD_MEM_SPACE | PCI_CMD_BUS_MASTER);
    cmd_reg &= ~(1u << 10);
    pci_write_32(bus, dev, func, PCI_CFG_COMMAND, cmd_reg);

    uint32_t bar0_lo = pci_read_32(bus, dev, func, PCI_CFG_BAR0);
    if (bar0_lo & 0x1u) return -1;

    uint64_t bar0_phys = (uint64_t)(bar0_lo & ~0xFu);
    uint32_t bar_type  = (bar0_lo >> 1) & 0x3u;
    if (bar_type == 0x2u) {
        uint64_t bar0_hi = pci_read_32(bus, dev, func, PCI_CFG_BAR0 + 4u);
        bar0_phys |= (bar0_hi << 32);
    }

    size_t bar_map_size = 64u * 1024u;
    void  *bar_virt     = page_map_mmio(bar0_phys, bar_map_size);
    if (!bar_virt) return -1;

    nvme_controller_t *c = &g_ctrls[g_ctrl_count];
    memset(c, 0, sizeof(*c));
    c->bus       = bus;
    c->dev       = dev;
    c->func      = func;
    c->bar0_phys = bar0_phys;
    c->bar0_size = bar_map_size;
    c->bar0_virt = (uintptr_t)bar_virt;

    uint64_t cap = mmio_read64(c->bar0_virt + NVME_REG_CAP);
    uint8_t  to_units = (uint8_t)((cap >> 24) & 0xFFu);
    c->timeout_ms_default = (to_units ? (uint32_t)to_units * 500u : 5000u);

    uint8_t dstrd = (uint8_t)((cap >> 32) & 0xFu);
    c->db_stride_bytes = 4u << dstrd;

    uint8_t mpsmin = (uint8_t)((cap >> 48) & 0xFu);
    c->mps_bytes = 1u << (12u + mpsmin);
    if (c->mps_bytes != NVME_PAGE_SIZE) {
        return -1;
    }

    if (nvme_reset_impl(c) != 0) {
        return -1;
    }

    if (nvme_queue_init(c, &c->admin_q, 0, NVME_ADMIN_QUEUE_DEPTH) != 0) {
        return -1;
    }

    uint32_t aqa = ((NVME_ADMIN_QUEUE_DEPTH - 1u) << 16) | (NVME_ADMIN_QUEUE_DEPTH - 1u);
    mmio_write32(c->bar0_virt + NVME_REG_AQA, aqa);
    mmio_write64(c->bar0_virt + NVME_REG_ASQ, c->admin_q.sq_phys);
    mmio_write64(c->bar0_virt + NVME_REG_ACQ, c->admin_q.cq_phys);

    uint32_t cc_enable = NVME_CC_EN | (6u << NVME_CC_IOSQES_SHIFT) | (4u << NVME_CC_IOCQES_SHIFT);
    mmio_write32(c->bar0_virt + NVME_REG_CC, cc_enable);
    if (wait_csts_rdy(c, true, c->timeout_ms_default) != 0) {
        return -1;
    }

    nvme_sqe_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_SET_FEATURES;
    cmd.cdw10 = NVME_FEAT_NUM_QUEUES;
    cmd.cdw11 = 0u;
    if (nvme_submit_impl(c, &c->admin_q, &cmd, c->timeout_ms_default, NULL) != 0) {
        return -1;
    }

    if (nvme_queue_init(c, &c->io_q, 1, NVME_IO_QUEUE_DEPTH) != 0) {
        return -1;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_CREATE_IO_CQ;
    cmd.prp1  = c->io_q.cq_phys;
    cmd.cdw10 = ((uint32_t)(NVME_IO_QUEUE_DEPTH - 1u) << 16) | 1u;
    cmd.cdw11 = 0x1u;
    if (nvme_submit_impl(c, &c->admin_q, &cmd, c->timeout_ms_default, NULL) != 0) {
        return -1;
    }

    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0  = NVME_ADMIN_CREATE_IO_SQ;
    cmd.prp1  = c->io_q.sq_phys;
    cmd.cdw10 = ((uint32_t)(NVME_IO_QUEUE_DEPTH - 1u) << 16) | 1u;
    cmd.cdw11 = (1u << 16) | 0x1u;
    if (nvme_submit_impl(c, &c->admin_q, &cmd, c->timeout_ms_default, NULL) != 0) {
        return -1;
    }

    if (nvme_identify_and_setup_ns(c) != 0) {
        return -1;
    }

    c->initialized = true;
    g_ctrl_count++;
    return 0;
}

static nvme_block_dev_t *nvme_get_block_dev_impl(int ctrl_idx, uint32_t ns_idx)
{
    if (ctrl_idx < 0 || ctrl_idx >= g_ctrl_count) return NULL;
    nvme_controller_t *c = &g_ctrls[ctrl_idx];
    if (!c->initialized || ns_idx >= c->num_ns) return NULL;
    if (!c->ns[ns_idx].present) return NULL;
    return &c->ns[ns_idx];
}

static void nvme_shutdown_all_impl(void)
{
    for (int i = 0; i < g_ctrl_count; i++) {
        nvme_shutdown_ctrl_impl(&g_ctrls[i]);
    }
}

static nvme_block_dev_t *nvme_resolve_drive(uint8_t drive)
{
    if ((int)drive >= g_ctrl_count) {
        return NULL;
    }

    nvme_controller_t *c = &g_ctrls[drive];
    if (!c->initialized || c->num_ns == 0 || !c->ns[0].present) {
        return NULL;
    }

    return &c->ns[0];
}

static int nvme_read_sector_impl(uint8_t drive, uint64_t lba, uint8_t *buffer)
{
    nvme_block_dev_t *dev = nvme_resolve_drive(drive);
    if (!dev || !buffer) {
        return -1;
    }
    if (lba >= dev->block_count) {
        return -1;
    }
    if ((uint64_t)dev->block_size > (uint64_t)NVME_MAX_CHUNK_PAGES * NVME_PAGE_SIZE) {
        return -1;
    }

    return nvme_rw_chunk(dev, false, lba, 1u, buffer);
}

static int nvme_write_sector_impl(uint8_t drive, uint64_t lba, const uint8_t *buffer)
{
    nvme_block_dev_t *dev = nvme_resolve_drive(drive);
    if (!dev || !buffer) {
        return -1;
    }
    if (lba >= dev->block_count) {
        return -1;
    }
    if ((uint64_t)dev->block_size > (uint64_t)NVME_MAX_CHUNK_PAGES * NVME_PAGE_SIZE) {
        return -1;
    }

    return nvme_rw_chunk(dev, true, lba, 1u, (void *)(uintptr_t)buffer);
}

const nvme_vtable_t nvme = {
    .probe         = nvme_probe_impl,
    .reset         = nvme_reset_impl,
    .submit        = nvme_submit_impl,
    .get_block_dev = nvme_get_block_dev_impl,
    .read          = nvme_read_sector_impl,
    .write         = nvme_write_sector_impl,
    .flush         = nvme_flush_impl,
    .shutdown_ctrl = nvme_shutdown_ctrl_impl,
    .shutdown_all  = nvme_shutdown_all_impl,
    .tick_ms       = nvme_tick_ms_impl,
    .add_ms        = nvme_add_ms_impl,
};