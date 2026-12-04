#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <io.h>
#include <limine.h>
#include <dogeio.h>

#ifndef BLOCK_SIZE
#define BLOCK_SIZE 512U
#endif

#ifndef NVME_CC_IOSQES_SHIFT
#define NVME_CC_IOSQES_SHIFT 16U
#endif

#ifndef NVME_CC_IOCQES_SHIFT
#define NVME_CC_IOCQES_SHIFT 20U
#endif

#ifndef NVME_SQE_SIZE_LOG2
#define NVME_SQE_SIZE_LOG2 6U /* 2^6 = 64 bytes */
#endif

#ifndef NVME_CQE_SIZE_LOG2
#define NVME_CQE_SIZE_LOG2 4U /* 2^4 = 16 bytes */
#endif

#ifndef NVME_MAX_PRPS_PER_PAGE
#define NVME_MAX_PRPS_PER_PAGE (PAGE_SIZE / sizeof(uint64_t))
#endif

typedef struct __attribute__((packed)) {
    uint32_t cdw0;
    uint32_t nsid;
    uint64_t rsvd2;
    uint64_t mptr;
    uint64_t prp1;
    uint64_t prp2;
    uint32_t cdw10;
    uint32_t cdw11;
    uint32_t cdw12;
    uint32_t cdw13;
    uint32_t cdw14;
    uint32_t cdw15;
} nvme_sqe_t;

typedef struct __attribute__((packed)) {
    uint32_t dw0;
    uint32_t dw1;
    uint16_t sq_head;
    uint16_t sq_id;
    uint16_t cid;
    uint16_t status;
} nvme_cqe_t;

typedef struct {
    volatile nvme_sqe_t *sq;
    uint64_t             sq_phys;
    volatile nvme_cqe_t *cq;
    uint64_t             cq_phys;
    uint16_t             q_depth;
    uint16_t             sq_tail;
    uint16_t             cq_head;
    uint8_t              cq_phase;
    uint16_t             cid_next;
    volatile uint32_t   *sq_db;
    volatile uint32_t   *cq_db;
} nvme_queue_t;

static volatile uint8_t *g_nvme_mmio = NULL;
static uint64_t          g_nvme_mmio_size = 0x4000U;
static uint32_t          g_db_stride_bytes = 4U;
static uint32_t          g_lba_bytes = BLOCK_SIZE;
static uint64_t          g_ns1_blocks = 0;
static bool              g_nvme_ready = false;

static nvme_queue_t      g_admin_q;
static nvme_queue_t      g_io_q;

static volatile uint64_t *g_prp_list_virt = NULL;
static uint64_t           g_prp_list_phys = 0ULL;

static inline uint32_t nvme_rd32(uint32_t off) {
    volatile uint32_t *reg = (volatile uint32_t *)(g_nvme_mmio + off);
    return *reg;
}

static inline void nvme_wr32(uint32_t off, uint32_t val) {
    volatile uint32_t *reg = (volatile uint32_t *)(g_nvme_mmio + off);
    *reg = val;
}

static inline uint64_t nvme_rd64(uint32_t off) {
    uint64_t lo = nvme_rd32(off);
    uint64_t hi = nvme_rd32(off + 4U);
    return lo | (hi << 32);
}

static inline void nvme_wr64(uint32_t off, uint64_t val) {
    nvme_wr32(off, (uint32_t)(val & 0xFFFFFFFFULL));
    nvme_wr32(off + 4U, (uint32_t)(val >> 32));
}

static inline void compiler_barrier(void) {
    __asm__ volatile ("" ::: "memory");
}

static void write_sqe_volatile(volatile nvme_sqe_t *dst, const nvme_sqe_t *src) {
    const volatile uint32_t *s = (const volatile uint32_t *)src;
    volatile uint32_t *d = (volatile uint32_t *)dst;
    for (size_t i = 0; i < (sizeof(nvme_sqe_t) / sizeof(uint32_t)); i++) {
        d[i] = s[i];
    }
}

static volatile uint32_t *nvme_db_ptr(uint16_t qid, bool is_cq) {
    uint32_t idx = (uint32_t)qid * 2U + (is_cq ? 1U : 0U);
    uint32_t off = NVME_REG_DBS + idx * g_db_stride_bytes;
    return (volatile uint32_t *)(g_nvme_mmio + off);
}

static bool alloc_dma_page(void **out_virt, uint64_t *out_phys) {
    if (!out_virt || !out_phys) return false;
    uint64_t phys = alloc_page();
    if (!phys) return false;
    void *virt = map_kernel_mmio(phys, PAGE_SIZE);
    if (!virt) return false;
    memset(virt, 0, PAGE_SIZE);
    *out_virt = virt;
    *out_phys = phys;
    return true;
}

static bool nvme_queue_init(nvme_queue_t *q, uint16_t qid, uint16_t depth) {
    if (!q || depth < 2U) return false;

    void *sq_v = NULL, *cq_v = NULL;
    uint64_t sq_p = 0, cq_p = 0;

    if (!alloc_dma_page(&sq_v, &sq_p)) return false;
    if (!alloc_dma_page(&cq_v, &cq_p)) return false;

    memset(q, 0, sizeof(*q));
    q->sq = (volatile nvme_sqe_t *)sq_v;
    q->sq_phys = sq_p;
    q->cq = (volatile nvme_cqe_t *)cq_v;
    q->cq_phys = cq_p;
    q->q_depth = depth;
    q->sq_tail = 0;
    q->cq_head = 0;
    q->cq_phase = 1U;
    q->cid_next = 1U;
    q->sq_db = nvme_db_ptr(qid, false);
    q->cq_db = nvme_db_ptr(qid, true);
    return true;
}

static bool nvme_submit_sync(nvme_queue_t *q, nvme_sqe_t *cmd, uint32_t timeout_spins) {
    if (!q || !cmd || !q->sq || !q->cq || !q->sq_db || !q->cq_db) return false;

    uint16_t cid = q->cid_next++;
    if (q->cid_next == 0) q->cid_next = 1U;

    cmd->cdw0 = (cmd->cdw0 & 0x0000FFFFU) | ((uint32_t)cid << 16);

    uint16_t tail = q->sq_tail;
    write_sqe_volatile(&q->sq[tail], cmd);

    tail = (uint16_t)((tail + 1U) % q->q_depth);
    q->sq_tail = tail;

    compiler_barrier();
    *q->sq_db = (uint32_t)tail;

    for (uint32_t i = 0; i < timeout_spins; i++) {
        compiler_barrier();
        volatile nvme_cqe_t *cqe = &q->cq[q->cq_head];
        uint16_t raw_status = cqe->status;
        uint8_t phase = (uint8_t)(raw_status & 0x0001U);

        if (phase == q->cq_phase) {
            uint16_t sc = (uint16_t)((raw_status >> 1) & 0x07FFU);
            q->cq_head = (uint16_t)((q->cq_head + 1U) % q->q_depth);
            if (q->cq_head == 0) {
                q->cq_phase ^= 1U;
            }
            compiler_barrier();
            *q->cq_db = (uint32_t)q->cq_head;
            return sc == 0U;
        }
        __asm__ volatile ("pause");
    }

    return false;
}

static bool nvme_wait_csts_rdy(bool expected_rdy, uint32_t timeout_spins) {
    uint32_t target = expected_rdy ? NVME_CSTS_RDY : 0U;
    for (uint32_t i = 0; i < timeout_spins; i++) {
        uint32_t csts = nvme_rd32(NVME_REG_CSTS);
        if (csts & NVME_CSTS_CFS) return false;
        if ((csts & NVME_CSTS_RDY) == target) return true;
        __asm__ volatile ("pause");
    }
    return false;
}

static bool nvme_admin_identify_ns1(uint64_t *out_blocks, uint32_t *out_lba_bytes) {
    void *id_v = NULL;
    uint64_t id_p = 0;
    if (!alloc_dma_page(&id_v, &id_p)) return false;

    nvme_sqe_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = NVME_ADMIN_IDENTIFY;
    cmd.nsid = 1U;
    cmd.prp1 = id_p;
    cmd.cdw10 = 0U;

    bool ok = nvme_submit_sync(&g_admin_q, &cmd, 10000000U);
    if (!ok) return false;

    const uint8_t *ns = (const uint8_t *)id_v;
    uint64_t nsze = 0;
    memcpy(&nsze, ns + 0, sizeof(nsze));

    uint8_t flbas = ns[26];
    uint8_t lbaf_idx = (uint8_t)(flbas & 0x0FU);
    uint32_t lbaf = 0;
    memcpy(&lbaf, ns + 128U + (uint32_t)lbaf_idx * 4U, sizeof(lbaf));
    uint8_t lba_ds = (uint8_t)((lbaf >> 16) & 0xFFU);

    if (out_blocks) *out_blocks = nsze;
    if (out_lba_bytes) {
        *out_lba_bytes = (lba_ds >= 9U && lba_ds <= 16U) ? (1U << lba_ds) : BLOCK_SIZE;
    }
    return nsze > 0ULL;
}

static bool nvme_setup_io_queue_pair(void) {
    if (!nvme_queue_init(&g_io_q, 1U, NVME_Q_DEPTH)) return false;

    nvme_sqe_t cq_cmd;
    memset(&cq_cmd, 0, sizeof(cq_cmd));
    cq_cmd.cdw0 = NVME_ADMIN_CREATE_IOCQ;
    cq_cmd.prp1 = g_io_q.cq_phys;
    cq_cmd.cdw10 = (((uint32_t)(g_io_q.q_depth - 1U)) << 16) | 1U;
    cq_cmd.cdw11 = 1U;
    if (!nvme_submit_sync(&g_admin_q, &cq_cmd, 10000000U)) return false;

    nvme_sqe_t sq_cmd;
    memset(&sq_cmd, 0, sizeof(sq_cmd));
    sq_cmd.cdw0 = NVME_ADMIN_CREATE_IOSQ;
    sq_cmd.prp1 = g_io_q.sq_phys;
    sq_cmd.cdw10 = (((uint32_t)(g_io_q.q_depth - 1U)) << 16) | 1U;
    sq_cmd.cdw11 = (1U << 16) | 1U;
    if (!nvme_submit_sync(&g_admin_q, &sq_cmd, 10000000U)) return false;

    return true;
}

int init_nvme(uint64_t nvme_bar0, uint64_t nvme_bar1) {
    (void)nvme_bar1;
    g_nvme_ready = false;

    if (nvme_bar0 == 0ULL) return -1;

    void *mmio = map_kernel_mmio(nvme_bar0, g_nvme_mmio_size);
    if (!mmio) return -1;
    g_nvme_mmio = (volatile uint8_t *)mmio;

    uint64_t cap = nvme_rd64(NVME_REG_CAP);
    uint32_t dstrd = (uint32_t)((cap >> 32) & 0x0FU);
    g_db_stride_bytes = 4U << dstrd;

    uint32_t cc = nvme_rd32(NVME_REG_CC);
    if (cc & NVME_CC_EN) {
        cc &= ~NVME_CC_EN;
        nvme_wr32(NVME_REG_CC, cc);
        if (!nvme_wait_csts_rdy(false, 10000000U)) return -1;
    }

    if (!nvme_queue_init(&g_admin_q, 0U, NVME_Q_DEPTH)) return -1;

    if (!g_prp_list_virt) {
        void *prp_v = NULL;
        uint64_t prp_p = 0ULL;
        if (!alloc_dma_page(&prp_v, &prp_p)) return -1;
        g_prp_list_virt = (volatile uint64_t *)prp_v;
        g_prp_list_phys = prp_p;
    }

    uint32_t aqa = (((uint32_t)(g_admin_q.q_depth - 1U)) << 16) |
                   ((uint32_t)(g_admin_q.q_depth - 1U));
    nvme_wr32(NVME_REG_AQA, aqa);
    nvme_wr64(NVME_REG_ASQ, g_admin_q.sq_phys);
    nvme_wr64(NVME_REG_ACQ, g_admin_q.cq_phys);

    uint32_t new_cc = NVME_CC_EN |
                      (NVME_SQE_SIZE_LOG2 << NVME_CC_IOSQES_SHIFT) |
                      (NVME_CQE_SIZE_LOG2 << NVME_CC_IOCQES_SHIFT);
    nvme_wr32(NVME_REG_CC, new_cc);

    if (!nvme_wait_csts_rdy(true, 10000000U)) return -1;

    if (!nvme_setup_io_queue_pair()) return -1;

    if (!nvme_admin_identify_ns1(&g_ns1_blocks, &g_lba_bytes)) return -1;

    g_nvme_ready = true;
    return 0;
}

static bool nvme_rw_blocks(bool is_write, uint64_t lba, uint32_t blocks, uint64_t phys_addr) {
    if (!g_nvme_ready || blocks == 0U || blocks > 65536U || phys_addr == 0ULL) {
        return false;
    }

    if (g_ns1_blocks > 0ULL) {
        if (lba >= g_ns1_blocks || (uint64_t)blocks > (g_ns1_blocks - lba)) {
            return false;
        }
    }

    if (g_lba_bytes == 0U || g_lba_bytes > (UINT64_MAX / (uint64_t)blocks)) {
        return false;
    }
    uint64_t total_bytes = (uint64_t)blocks * (uint64_t)g_lba_bytes;

    /* For multi-page transfers, PRP1 must be page-aligned and PRP entries must be page-aligned */
    if (total_bytes > PAGE_SIZE && ((phys_addr & (PAGE_SIZE - 1ULL)) != 0ULL)) {
        return false;
    }

    uint64_t prp2 = 0ULL;

    if (total_bytes > PAGE_SIZE) {
        uint64_t extra_bytes = total_bytes - PAGE_SIZE;
        uint64_t extra_pages = (extra_bytes + PAGE_SIZE - 1ULL) / PAGE_SIZE;

        if (extra_pages == 1ULL) {
            prp2 = phys_addr + PAGE_SIZE;
        } else {
            if (!g_prp_list_virt || g_prp_list_phys == 0ULL) return false;
            if (extra_pages > NVME_MAX_PRPS_PER_PAGE) return false;

            uint64_t cur_phys = phys_addr + PAGE_SIZE;
            for (uint64_t i = 0; i < extra_pages; i++) {
                g_prp_list_virt[i] = cur_phys;
                cur_phys += PAGE_SIZE;
            }
            compiler_barrier();
            prp2 = g_prp_list_phys;
        }
    }

    nvme_sqe_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdw0 = is_write ? NVME_IO_WRITE : NVME_IO_READ;
    cmd.nsid = 1U;
    cmd.prp1 = phys_addr;
    cmd.prp2 = prp2;
    cmd.cdw10 = (uint32_t)(lba & 0xFFFFFFFFULL);
    cmd.cdw11 = (uint32_t)(lba >> 32);
    cmd.cdw12 = (blocks - 1U) & 0xFFFFU;

    return nvme_submit_sync(&g_io_q, &cmd, 10000000U);
}

bool nvme_read(uint64_t lba, uint32_t blocks, uint64_t phys_addr) {
    return nvme_rw_blocks(false, lba, blocks, phys_addr);
}

bool nvme_write(uint64_t lba, uint32_t blocks, uint64_t phys_addr) {
    return nvme_rw_blocks(true, lba, blocks, phys_addr);
}