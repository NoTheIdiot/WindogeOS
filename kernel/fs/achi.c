#include <stdint.h>
#include <stddef.h>
#include <bool.h>
#include <string.h>
#include <dogeio.h>

#define SATA_SIG_ATA      0x00000101u
#define SATA_SIG_ATAPI    0xEB140101u
#define SATA_SIG_SEMB     0xC33C0101u
#define SATA_SIG_PM       0x96690101u
#define AHCI_DEV_NULL     0
#define AHCI_DEV_SATA     1
#define AHCI_DEV_SATAPI   4
#define AHCI_DEV_SEMB     2
#define AHCI_DEV_PM       3
#define PORT_DET_PRESENT  3u
#define PORT_IPM_ACTIVE   1u
#define AHCI_BASE         0x400000u
#define PxCMD_CR          (1u << 15)
#define PxCMD_FR          (1u << 14)
#define PxCMD_FRE         (1u << 4)
#define PxCMD_SUD         (1u << 1)
#define PxCMD_ST          (1u << 0)
#define ATA_DEV_BUSY      0x80u
#define ATA_DEV_DRQ       0x08u
#define PxIS_TFES         (1u << 30)
#define ATA_CMD_READ_DMA_EX   0x25u
#define ATA_CMD_WRITE_DMA_EX  0x35u

#ifndef GHC_AE
#define GHC_AE (1u << 31)
#endif
#ifndef GHC_IE
#define GHC_IE (1u << 1)
#endif

extern uint64_t hhdm_offset;

char test[20] = "6317065029";
HBA_MEM *abar = NULL;

void start_cmd(HBA_PORT *port);
void stop_cmd(HBA_PORT *port);

static inline void *ahci_phys_to_virt(uint64_t phys) {
    return (void *)(hhdm_offset + phys);
}

int find_cmdslot(HBA_PORT *port) {
    if (!port || !abar) {
        
        return -1;
    }
    uint32_t slots = (port->sact | port->ci);
    uint32_t num_slots = ((abar->cap >> 8) & 0x1Fu) + 1u;
    for (uint32_t i = 0u; i < num_slots; i++) {
        if ((slots & (1u << i)) == 0u) {
            
            return (int)i;
        }
    }
    
    return -1;
}

int ahci_read(HBA_PORT *port, uint32_t startl, uint32_t starth, uint32_t count,
              uint64_t buf)
{
    if (!port || count == 0u) {
        return 0;
    }

    uint64_t lba = (((uint64_t)starth) << 32) | (uint64_t)startl;

    port->is = 0xFFFFFFFFu;

    int slot = find_cmdslot(port);
    if (slot < 0) {
        
        return 0;
    }

    uint64_t clb_phys = (((uint64_t)port->clbu) << 32) | (uint64_t)port->clb;
    HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER *)ahci_phys_to_virt(clb_phys);
    cmdheader += slot;

    uint16_t prdtl = (uint16_t)(((count - 1u) >> 4) + 1u);
    cmdheader->cfl = (uint8_t)(sizeof(FIS_REG_H2D) / sizeof(uint32_t));
    cmdheader->w = 0u;
    cmdheader->c = 1u;
    cmdheader->p = 1u;
    cmdheader->prdtl = prdtl;
    cmdheader->prdbc = 0u;

    uint64_t ct_phys = (((uint64_t)cmdheader->ctbau) << 32) | (uint64_t)cmdheader->ctba;
    HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL *)ahci_phys_to_virt(ct_phys);

    uint32_t rem_sectors = count;
    uint64_t cur_buf = buf;
    uint32_t full_entries = (prdtl > 0u) ? ((uint32_t)prdtl - 1u) : 0u;

    for (uint32_t i = 0u; i < full_entries; i++) {
        cmdtbl->prdt_entry[i].dba = (uint32_t)(cur_buf & 0xFFFFFFFFu);
        cmdtbl->prdt_entry[i].dbau = (uint32_t)(cur_buf >> 32);
        cmdtbl->prdt_entry[i].dbc = (8u * 1024u) - 1u;
        cmdtbl->prdt_entry[i].i = 0u;
        cur_buf += 8u * 1024u;
        rem_sectors -= 16u;
    }

    uint32_t last = (uint32_t)prdtl - 1u;
    cmdtbl->prdt_entry[last].dba = (uint32_t)(cur_buf & 0xFFFFFFFFu);
    cmdtbl->prdt_entry[last].dbau = (uint32_t)(cur_buf >> 32);
    cmdtbl->prdt_entry[last].dbc = (rem_sectors * 512u) - 1u;
    cmdtbl->prdt_entry[last].i = 0u;

    FIS_REG_H2D *cmdfis = (FIS_REG_H2D *)(&cmdtbl->cfis);
    memset((void *)cmdfis, 0, sizeof(FIS_REG_H2D));
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1u;
    cmdfis->command = ATA_CMD_READ_DMA_EX;
    cmdfis->lba0 = (uint8_t)(startl & 0xFFu);
    cmdfis->lba1 = (uint8_t)((startl >> 8) & 0xFFu);
    cmdfis->lba2 = (uint8_t)((startl >> 16) & 0xFFu);
    cmdfis->device = (1u << 6);
    cmdfis->lba3 = (uint8_t)((startl >> 24) & 0xFFu);
    cmdfis->lba4 = (uint8_t)(starth & 0xFFu);
    cmdfis->lba5 = (uint8_t)((starth >> 8) & 0xFFu);
    cmdfis->countl = (uint8_t)(count & 0xFFu);
    cmdfis->counth = (uint8_t)((count >> 8) & 0xFFu);

    uint32_t slot_bit = (1u << (uint32_t)slot);
    
    port->ci = slot_bit;

    while ((port->ci & slot_bit) != 0u) {
        if ((port->is & PxIS_TFES) != 0u) {
            port->is = 0xFFFFFFFFu;
            port->serr = 0xFFFFFFFFu;
            return 0;
        }
    }

    if ((port->is & PxIS_TFES) != 0u) {
        port->is = 0xFFFFFFFFu;
        port->serr = 0xFFFFFFFFu;
        return 0;
    }

    port->is = 0xFFFFFFFFu;
    return 1;
}

int ahci_write(HBA_PORT *port, uint32_t startl, uint32_t starth, uint32_t num, uint64_t buf) {
    if (!port || num == 0u) {
        return 0;
    }

    uint64_t lba = (((uint64_t)starth) << 32) | (uint64_t)startl;

    port->is = 0xFFFFFFFFu;

    int slot = find_cmdslot(port);
    if (slot < 0) {  
        return 0;
    }

    uint64_t clb_phys = (((uint64_t)port->clbu) << 32) | (uint64_t)port->clb;
    HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER *)ahci_phys_to_virt(clb_phys);
    cmdheader += slot;

    uint16_t prdtl = (uint16_t)(((num - 1u) >> 4) + 1u);
    cmdheader->cfl = (uint8_t)(sizeof(FIS_REG_H2D) / sizeof(uint32_t));
    cmdheader->w = 1u;
    cmdheader->c = 1u;
    cmdheader->p = 1u;
    cmdheader->prdtl = prdtl;
    cmdheader->prdbc = 0u;

    uint64_t ct_phys = (((uint64_t)cmdheader->ctbau) << 32) | (uint64_t)cmdheader->ctba;
    HBA_CMD_TBL *cmdtbl = (HBA_CMD_TBL *)ahci_phys_to_virt(ct_phys);

    uint32_t rem_sectors = num;
    uint64_t cur_buf = buf;
    uint32_t full_entries = (prdtl > 0u) ? ((uint32_t)prdtl - 1u) : 0u;

    for (uint32_t i = 0u; i < full_entries; i++) {
        cmdtbl->prdt_entry[i].dba = (uint32_t)(cur_buf & 0xFFFFFFFFu);
        cmdtbl->prdt_entry[i].dbau = (uint32_t)(cur_buf >> 32);
        cmdtbl->prdt_entry[i].dbc = (8u * 1024u) - 1u;
        cmdtbl->prdt_entry[i].i = 0u;
        cur_buf += 8u * 1024u;
        rem_sectors -= 16u;
    }

    uint32_t last = (uint32_t)prdtl - 1u;
    cmdtbl->prdt_entry[last].dba = (uint32_t)(cur_buf & 0xFFFFFFFFu);
    cmdtbl->prdt_entry[last].dbau = (uint32_t)(cur_buf >> 32);
    cmdtbl->prdt_entry[last].dbc = (rem_sectors * 512u) - 1u;
    cmdtbl->prdt_entry[last].i = 0u;

    FIS_REG_H2D *cmdfis = (FIS_REG_H2D *)(&cmdtbl->cfis);
    memset((void *)cmdfis, 0, sizeof(FIS_REG_H2D));
    cmdfis->fis_type = FIS_TYPE_REG_H2D;
    cmdfis->c = 1u;
    cmdfis->command = ATA_CMD_WRITE_DMA_EX;
    cmdfis->lba0 = (uint8_t)(startl & 0xFFu);
    cmdfis->lba1 = (uint8_t)((startl >> 8) & 0xFFu);
    cmdfis->lba2 = (uint8_t)((startl >> 16) & 0xFFu);
    cmdfis->device = (1u << 6);
    cmdfis->lba3 = (uint8_t)((startl >> 24) & 0xFFu);
    cmdfis->lba4 = (uint8_t)(starth & 0xFFu);
    cmdfis->lba5 = (uint8_t)((starth >> 8) & 0xFFu);
    cmdfis->countl = (uint8_t)(num & 0xFFu);
    cmdfis->counth = (uint8_t)((num >> 8) & 0xFFu);

    uint32_t slot_bit = (1u << (uint32_t)slot);
    
    port->ci = slot_bit;

    while ((port->ci & slot_bit) != 0u) {
        if ((port->is & PxIS_TFES) != 0u) {
            port->is = 0xFFFFFFFFu;
            port->serr = 0xFFFFFFFFu;
            return 0;
        }
    }

    if ((port->is & PxIS_TFES) != 0u) {
        port->is = 0xFFFFFFFFu;
        port->serr = 0xFFFFFFFFu;
        return 0;
    }

    port->is = 0xFFFFFFFFu;
    return 1;
}

void start_cmd(HBA_PORT *port)
{
    if (!port) {
        
        return;
    }
    while ((port->cmd & PxCMD_CR) != 0u) {
    }
    port->cmd |= PxCMD_FRE;
    port->cmd |= PxCMD_ST;
}

void stop_cmd(HBA_PORT *port)
{
    if (!port) {
        
        return;
    }
    
    port->cmd &= ~PxCMD_ST;
    port->cmd &= ~PxCMD_FRE;

    while (((port->cmd & PxCMD_FR) != 0u) ||
           ((port->cmd & PxCMD_CR) != 0u)) {
    }
    
}

static int ahci_has_sata_device(volatile HBA_PORT *port)
{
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

int ahci_init(void *abar_virt, uint64_t dma_phys_base, HBA_PORT **out_port)
{

    if (!abar_virt || dma_phys_base == 0u) {
        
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

        
        volatile HBA_PORT *vport = &hba->ports[port_no];
        if (!ahci_has_sata_device(vport)) {
            continue;
        }

        
        HBA_PORT *port = (HBA_PORT *)vport;
        stop_cmd(port);

        uint64_t clb_phys = dma_phys_base;
        uint64_t fb_phys  = dma_phys_base + 0x8000ULL;

        port->clb  = (uint32_t)(clb_phys & 0xFFFFFFFFu);
        port->clbu = (uint32_t)(clb_phys >> 32);
        port->fb   = (uint32_t)(fb_phys & 0xFFFFFFFFu);
        port->fbu  = (uint32_t)(fb_phys >> 32);

        port->serr = 0xFFFFFFFFu;
        port->is   = 0xFFFFFFFFu;
        port->ie   = 0u;

        void *clb_virt = ahci_phys_to_virt(clb_phys);
        void *fb_virt  = ahci_phys_to_virt(fb_phys);

        memset(clb_virt, 0, 1024);
        memset(fb_virt,  0, 256);

        HBA_CMD_HEADER *cmdheader = (HBA_CMD_HEADER *)clb_virt;
        for (uint32_t slot = 0u; slot < 32u; slot++) {
            uint64_t ct_phys = dma_phys_base + 0xA000ULL + ((uint64_t)slot * 256ULL);
            cmdheader[slot].prdtl = 8u;
            cmdheader[slot].ctba  = (uint32_t)(ct_phys & 0xFFFFFFFFu);
            cmdheader[slot].ctbau = (uint32_t)(ct_phys >> 32);
            memset(ahci_phys_to_virt(ct_phys), 0, 256);
        }

        start_cmd(port);

        port->is = 0xFFFFFFFFu;
        port->ie = 0xFFFFFFFFu;

        if (out_port) {
            *out_port = port;
        }
        
        return 0;
    }

    
    return -1;
}

#define MAX_SATA_DRIVES 32

typedef struct {
    HBA_PORT *port;
    uint8_t  *bounce_virt; 
    uint64_t  bounce_phys;
} sata_drive_t;

static sata_drive_t g_drives[MAX_SATA_DRIVES];

void sata_register_drive(uint8_t drive, HBA_PORT *port, uint8_t *bounce_virt, uint64_t bounce_phys) {
    if (drive < MAX_SATA_DRIVES) {
        g_drives[drive].port = port;
        g_drives[drive].bounce_virt = bounce_virt;
        g_drives[drive].bounce_phys = bounce_phys;
    }
}

static uint64_t resolve_dma_phys(const sata_drive_t *d, const void *buf, bool *used_bounce) {
    uint64_t v = (uint64_t)(uintptr_t)buf;
    if (v >= hhdm_offset && v < 0xffffffff80000000ULL) {
        *used_bounce = false;
        return v - hhdm_offset;
    }
    *used_bounce = true;
    return d->bounce_phys;
}


int sata_write(uint8_t drive, uint64_t lba, const uint8_t *buffer) {
    if (drive >= MAX_SATA_DRIVES || !g_drives[drive].port || !buffer) {
        return -1;
    }

    sata_drive_t *d = &g_drives[drive];
    bool used_bounce = false;
    uint64_t phys = resolve_dma_phys(d, buffer, &used_bounce);

    if (used_bounce) {
        if (!d->bounce_virt) return -1;
        memcpy(d->bounce_virt, buffer, 512u);
    }

    uint32_t startl = (uint32_t)(lba & 0xFFFFFFFFu);
    uint32_t starth = (uint32_t)(lba >> 32);

    return ahci_write(d->port, startl, starth, 1u, phys) ? 0 : -1;
}

int sata_read(uint8_t drive, uint64_t lba, uint8_t *buffer) {
    if (drive >= MAX_SATA_DRIVES || !g_drives[drive].port || !buffer) {
        return -1;
    }

    sata_drive_t *d = &g_drives[drive];
    bool used_bounce = false;
    uint64_t phys = resolve_dma_phys(d, buffer, &used_bounce);

    if (used_bounce && !d->bounce_virt) {
        return -1;
    }

    uint32_t startl = (uint32_t)(lba & 0xFFFFFFFFu);
    uint32_t starth = (uint32_t)(lba >> 32);

    if (!ahci_read(d->port, startl, starth, 1u, phys)) {
        return -1;
    }

    if (used_bounce) {
        memcpy(buffer, d->bounce_virt, 512u);
    }
    return 0;
}