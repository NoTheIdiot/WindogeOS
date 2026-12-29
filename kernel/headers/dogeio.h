#ifndef DOGEIO_H
#define DOGEIO_H

#include <stdint.h>
#include <bool.h>
#include <stddef.h>

#define TERMINAL_COLS 320
#define TERMINAL_ROWS 60

#define COLOR_BACKGROUND            0x0C0C0C
#define COLOR_DARK_GRAY             0x404040
#define COLOR_GRAY                  0xCCCCCC
#define COLOR_BRIGHT_GRAY           0xE0E0E0
#define COLOR_CURSOR                0xFFFFFF

#define COLOR_DARK_BLACK            0x000000
#define COLOR_DARK_BLUE             0x001F82
#define COLOR_DARK_GREEN            0x0B5E08
#define COLOR_DARK_CYAN             0x21547A
#define COLOR_DARK_RED              0x6F0912
#define COLOR_DARK_PURPLE           0x4D0D56
#define COLOR_DARK_MAGENTA          0x4D0D56
#define COLOR_DARK_ORANGE           0x803700
#define COLOR_DARK_YELLOW           0x6E5900
#define COLOR_DARK_WHITE            0x999999

#define COLOR_BLACK                 0x0C0C0C
#define COLOR_BLUE                  0x0037DA
#define COLOR_GREEN                 0x13A10E
#define COLOR_CYAN                  0x3A96DD
#define COLOR_RED                   0xC50F1F
#define COLOR_PURPLE                0x881798
#define COLOR_MAGENTA               0x881798
#define COLOR_ORANGE                0xD85D00
#define COLOR_YELLOW                0xC19C00
#define COLOR_WHITE                 0xF0F0F0

#define COLOR_BRIGHT_BLACK          0x767676
#define COLOR_BRIGHT_BLUE           0x3B78FF
#define COLOR_BRIGHT_GREEN          0x16C60C
#define COLOR_BRIGHT_CYAN           0x61D6D6
#define COLOR_BRIGHT_RED            0xE74856
#define COLOR_BRIGHT_PURPLE         0xB4009E
#define COLOR_BRIGHT_MAGENTA        0xB4009E
#define COLOR_BRIGHT_ORANGE         0xFF8C3A
#define COLOR_BRIGHT_YELLOW         0xF9F1A5
#define COLOR_BRIGHT_WHITE          0xFFFFFF

typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type)   __builtin_va_arg(ap, type)
#define va_end(ap)         __builtin_va_end(ap)

void clear(void);
void set_font(const uint8_t *font);
void set_default_text_color(uint32_t color);
void putchar_at(char c, uint32_t x, uint32_t y);
void putchar(char c);
void vprintf(const char *fmt, va_list ap);
void printf(const char *fmt, ...);
void sprintf(const char *fmt, ...);
size_t input(char* prompt, char* buffer, size_t max);

// paging macros and functions
#define PAGE_PRESENT (1ULL << 0)
#define PAGE_WRITABLE (1ULL << 1)
#define PAGE_PWT (1ULL << 3)
#define PAGE_PCD (1ULL << 4)
#define PAGE_HUGE (1ULL << 7)
#define PAGE_CACHE_DISABLE (1ULL << 4)
#define PAGE_ADDRESS_MASK 0x000FFFFFFFFFF000ULL
#define PAGE_USER     (1ULL << 2)
#define PAGE_GET_ADDRESS(entry) ((entry) & PAGE_ADDRESS_MASK)
#define PAGE_SIZE 4096ULL

void page_zero(uint8_t *virt);
uint64_t page_allocate(void);
void page_reset_pool(void);
void *page_map_mmio(uint64_t phys_addr, size_t size);
void init_vmm(void);
void init_memory(void);
bool page_map(uintptr_t virt, uintptr_t phys, uint64_t flags);
uintptr_t page_create_table(void);
bool page_map_pml4(uintptr_t pml4_phys, uintptr_t virt, uintptr_t phys, uint64_t flags);
void *phys_to_virt(uintptr_t phys);
bool page_unmap_pml4(uintptr_t pml4_phys, uintptr_t virt);
bool page_unmap(uintptr_t virt);

// apic functions
bool init_apic(void);
bool init_apic_timer(uint8_t vector, uint32_t ms);
void sleep_ms(uint64_t ms);
void apic_record_tick(void);
void apic_tick(void);
uint64_t apic_ticks(void);

// inits
void init_gdt_tss(void);
void init_idt(void);
void init_pcie(void);
void init_syscalls(void);

// ahci and sata
extern uint64_t *ahci_start;
extern uint64_t *ahci_end;
extern uint64_t *ahci_start_virtual;
extern uint64_t *ahci_end_virtual;

typedef enum
{
    FIS_TYPE_REG_H2D = 0x27,
    FIS_TYPE_REG_D2H = 0x34,
    FIS_TYPE_DMA_ACT = 0x39,
    FIS_TYPE_DMA_SETUP = 0x41,
    FIS_TYPE_DATA = 0x46,
    FIS_TYPE_BIST = 0x58,
    FIS_TYPE_PIO_SETUP = 0x5F,
    FIS_TYPE_DEV_BITS = 0xA1,
} FIS_TYPE;

typedef struct tagFIS_REG_H2D
{
    uint8_t fis_type;
    uint8_t pmport :4;
    uint8_t rsv0 :3;
    uint8_t c :1;
    uint8_t command;
    uint8_t featurel;
    uint8_t lba0;
    uint8_t lba1;
    uint8_t lba2;
    uint8_t device;
    uint8_t lba3;
    uint8_t lba4;
    uint8_t lba5;
    uint8_t featureh;
    uint8_t countl;
    uint8_t counth;
    uint8_t icc;
    uint8_t control;
    uint8_t rsv1[4];
} FIS_REG_H2D;

typedef struct tagFIS_REG_D2H
{
    uint8_t fis_type;
    uint8_t pmport :4;
    uint8_t rsv0 :2;
    uint8_t i :1;
    uint8_t rsv1 :1;
    uint8_t status;
    uint8_t error;
    uint8_t lba0;
    uint8_t lba1;
    uint8_t lba2;
    uint8_t device;
    uint8_t lba3;
    uint8_t lba4;
    uint8_t lba5;
    uint8_t rsv2;
    uint8_t countl;
    uint8_t counth;
    uint8_t rsv3[2];
    uint8_t rsv4[4];
} FIS_REG_D2H;

typedef struct tagFIS_DATA
{
    uint8_t fis_type;
    uint8_t pmport :4;
    uint8_t rsv0 :4;
    uint8_t rsv1[2];
    uint32_t data[1];
} FIS_DATA;

typedef struct tagFIS_PIO_SETUP
{
    uint8_t fis_type;
    uint8_t pmport :4;
    uint8_t rsv0 :1;
    uint8_t d :1;
    uint8_t i :1;
    uint8_t rsv1 :1;
    uint8_t status;
    uint8_t error;
    uint8_t lba0;
    uint8_t lba1;
    uint8_t lba2;
    uint8_t device;
    uint8_t lba3;
    uint8_t lba4;
    uint8_t lba5;
    uint8_t rsv2;
    uint8_t countl;
    uint8_t counth;
    uint8_t rsv3;
    uint8_t e_status;
    uint16_t tc;
    uint8_t rsv4[2];
} FIS_PIO_SETUP;

typedef struct tagFIS_DMA_SETUP
{
    uint8_t fis_type;
    uint8_t pmport :4;
    uint8_t rsv0 :1;
    uint8_t d :1;
    uint8_t i :1;
    uint8_t a :1;
    uint8_t rsved[2];
    uint64_t DMAbufferID;
    uint32_t rsvd;
    uint32_t DMAbufOffset;
    uint32_t TransferCount;
    uint32_t resvd;
} FIS_DMA_SETUP;

typedef volatile struct tagHBA_PORT
{
    uint32_t clb;
    uint32_t clbu;
    uint32_t fb;
    uint32_t fbu;
    uint32_t is;
    uint32_t ie;
    uint32_t cmd;
    uint32_t rsv0;
    uint32_t tfd;
    uint32_t sig;
    uint32_t ssts;
    uint32_t sctl;
    uint32_t serr;
    uint32_t sact;
    uint32_t ci;
    uint32_t sntf;
    uint32_t fbs;
    uint32_t rsv1[11];
    uint32_t vendor[4];
} HBA_PORT;

typedef volatile struct tagHBA_MEM
{
    uint32_t cap;
    uint32_t ghc;
    uint32_t is;
    uint32_t pi;
    uint32_t vs;
    uint32_t ccc_ctl;
    uint32_t ccc_pts;
    uint32_t em_loc;
    uint32_t em_ctl;
    uint32_t cap2;
    uint32_t bohc;
    uint8_t rsv[0xA0 - 0x2C];
    uint8_t vendor[0x100 - 0xA0];
    HBA_PORT ports[1];
} HBA_MEM;

typedef struct tagHBA_CMD_HEADER
{
    uint8_t cfl :5;
    uint8_t a :1;
    uint8_t w :1;
    uint8_t p :1;
    uint8_t r :1;
    uint8_t b :1;
    uint8_t c :1;
    uint8_t rsv0 :1;
    uint8_t pmp :4;
    uint16_t prdtl;
    volatile uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t rsv1[4];
} HBA_CMD_HEADER;

void probe_port(HBA_MEM *abar);

typedef struct tagHBA_PRDT_ENTRY
{
    uint32_t dba;
    uint32_t dbau;
    uint32_t rsv0;
    uint32_t dbc :22;
    uint32_t rsv1 :9;
    uint32_t i :1;
} HBA_PRDT_ENTRY;

typedef struct tagHBA_CMD_TBL
{
    uint8_t cfis[64];
    uint8_t acmd[16];
    uint8_t rsv[48];
    HBA_PRDT_ENTRY prdt_entry[1];
} HBA_CMD_TBL;

extern HBA_MEM *abar;
extern uint64_t *ahci_start;
void handler_ahci_routine();
int ahci_read(HBA_PORT *port, uint32_t startl, uint32_t starth, uint32_t count,uint64_t buf);
int ahci_write(HBA_PORT* port, uint32_t startl, uint32_t starth, uint32_t num, uint64_t buf);
int ahci_init(void *abar_virt, uint64_t dma_phys_base, HBA_PORT **out_port);
int sata_write(uint8_t drive, uint64_t lba, const uint8_t *buffer);
int sata_read(uint8_t drive, uint64_t lba, uint8_t *buffer);
void sata_register_drive(uint8_t drive, HBA_PORT *port, uint8_t *bounce_virt, uint64_t bounce_phys);

// pcie
uint32_t pci_read_32(uint8_t bus, uint8_t device, uint8_t function, uint16_t reg_offset);
void pcie_write_32(uint8_t bus, uint8_t device, uint8_t function, uint16_t reg_offset, uint32_t value);

// exfat and vfs
// exfat boot sector struct
// unusually huge
typedef struct __attribute__((packed)) {
    uint8_t  jump_boot[3];  // is 0xEb, 0x76, and 0x90
    char     name[8];       // is "EXFAT   ", kinda dumb ngl
    uint8_t  nothing[53];   // wowwwww nothing but zeros again
    uint64_t random_offset; // boom random offset
    uint64_t volume_length; // volume length, in unit of sector
    uint32_t fat_offset;    // offset of the fat area origin
    uint32_t fat_length;    // length of the fats, caseoh has 500MB
    uint32_t heap_offset;   
    uint32_t cluster_count;
    uint32_t first_cluster;
    uint32_t serial_numer;
    uint16_t revision;
    uint16_t flags;             // wat is this
    uint8_t  bytes_per_sector;  // set to 512
    uint8_t  sectors_per_cluster;
    uint8_t  fats;
    uint8_t  drive_selected;    // drive like C:/ or D:/
    uint8_t  in_used;
    uint8_t  nothing_again[7];
    uint8_t  boot_code[390];
    uint16_t boot_sig;
} exfat_boot;

enum {
    EXFAT_FAT_FREE         = 0x00000000U,
    EXFAT_FAT_MEDIA_TYPE   = 0xFFFFFFF8U, 
    EXFAT_FAT_BAD_CLUSTER  = 0xFFFFFFF7U,
    EXFAT_FAT_END_OF_CHAIN = 0xFFFFFFFFU
};

enum {
    ENTRY_EOD           = 0x00,
    ENTRY_ALLOCATION    = 0x81,
    ENTRY_UPCASE_TABLE  = 0x82,
    ENTRY_VOLUME_LABEL  = 0x83,
    ENTRY_FS_OR_DIR     = 0x85,
    ENTRY_EXTENSION     = 0xC0,
    ENTRY_FILENAME      = 0xC1,
    ENTRY_GUID          = 0xA0,
    ENTRY_TEXFAT_PAD    = 0xA1,
};

typedef struct __attribute__((packed)) {
    uint8_t entry_type;
    uint8_t flags;
    uint8_t nothing[18];
    uint32_t first_cluster;
    uint64_t data_length;
} bitmap_entry;

typedef struct __attribute__((packed)) {
    uint8_t  entry;
    uint8_t  secondary_count;
    uint16_t checksum;
    uint16_t attribute;
    uint16_t reserved1;
    uint32_t created_timestamp;
    uint32_t last_modified_timestamp;
    uint32_t last_accessed_timestamp;
    uint8_t  created_10ms;
    uint8_t  last_modified_10ms;
    uint8_t  created_tz_offset;
    uint8_t  last_modified_tz;
    uint8_t  last_accessed_tz;
    uint8_t  reserved2[7];
} file_entry;

typedef struct __attribute__((packed)) {
    uint8_t entry;      // 0xC0
    uint8_t secondary_flags;
    uint8_t nothing;
    uint8_t name_len;   // length of the filename, maxes at 255
    uint16_t name_hash; // filename hash
    uint16_t nothing_again;
    uint64_t valid_data_length;
    uint32_t nothing_for_fuck_sake;
    uint32_t first_cluster;
    uint64_t data_length;
} stream_extension;

typedef struct __attribute__((packed)) {
    uint8_t entry;      // 0xC1
    uint8_t secondary_flags;
    uint16_t filename[15];
} filename_entry;

// exfat partition or drive
typedef struct __attribute__((packed)) {
    uint8_t drive;
    uint64_t starting_lba;
    exfat_boot boot;

    uint32_t bytes_per_sector;      // should be 512
    uint32_t sectors_per_cluster;   // idk this one
    uint32_t bytes_per_cluster;     // im sure that math can do this one 

    uint32_t bitmap_first_cluster;
    uint64_t bitmap_size;
    uint8_t* bitmap_cahce;          // optional

    uint16_t upcase_table[65536];   // 128 KB (131072 B)
} exfat_vol;

typedef struct __attribute__((packed)) {
    uint8_t  entry;          // 0x82
    uint8_t  nothing1[3];
    uint32_t checksum;
    uint8_t  nothing2[12];
    uint32_t first_cluster;
    uint64_t data_length;
} upcase_entry;

typedef struct __attribute__((packed)) {
    uint16_t year;   // e.g., 2026
    uint8_t  month;  // 1-12
    uint8_t  day;    // 1-31
    uint8_t  hour;   // 0-23
    uint8_t  minute; // 0-59
    uint8_t  second; // 0-59 (combines 2-sec resolution + 10ms increment)
} exfat_datetime;

typedef struct __attribute__((packed)) {
    uint8_t entry_type;
    uint8_t payload[31];
} dir_slot;

typedef struct __attribute__((packed)) {
    const exfat_vol *vol;
    uint32_t curr_cluster;
    uint32_t curr_sector;
    size_t   slot_in_sector;
    bool     no_fat_chain;
    uint8_t  sec_buf[4096];
    bool     sector_loaded;
} dir_cursor;

typedef struct {
    char     name[256];
    uint64_t size;
    uint16_t attr;
} file;

typedef struct {
    int (*mount)(exfat_vol* vol, uint64_t lba);
    int (*read)(exfat_vol* vol, char* filename, void* out, size_t max);
    int (*write)(exfat_vol* vol, const char* filename, const void* data, size_t len);
    int (*create)(exfat_vol* vol, const char* filename);
    int (*mkdir)(exfat_vol* vol, const char* path);
    int (*chdir)(exfat_vol* vol, const char* path);
    int (*list_dir)(exfat_vol* vol, const char* dir_path, file* out_entries, size_t max_entries);
    int (*delete)(exfat_vol *vol, const char *filename);
    int (*append)(exfat_vol *vol, const char *filename, const void *data, size_t len);
    bool (*exists)(exfat_vol *vol, const char *filename);
} exfat_vtable;
extern const exfat_vtable exfat;

typedef struct {
    int (*create)(char* filename);
    int (*read)(char* filename, void* buffer, size_t size);
    int (*write)(char* filename, void* buffer, size_t size);
    int (*delete)(char* filename);
    int (*mkdir)(const char* path);
    int (*chdir)(const char* path);
    bool (*exists)(char* filename);
} vfs_vtable;
extern const vfs_vtable fs;

#define NVME_PAGE_SIZE          4096ULL
#define NVME_PRP_ENTRIES        (NVME_PAGE_SIZE / sizeof(uint64_t))
#define NVME_ADMIN_QUEUE_DEPTH  64u
#define NVME_IO_QUEUE_DEPTH     128u
#define NVME_MAX_CONTROLLERS    8
#define NVME_MAX_NAMESPACES     16

#define PCI_CFG_COMMAND         0x04u
#define PCI_CMD_MEM_SPACE       (1u << 1)
#define PCI_CMD_BUS_MASTER      (1u << 2)
#define PCI_CFG_BAR0            0x10u

#define NVME_REG_CAP            0x0000ULL
#define NVME_REG_VS             0x0008ULL
#define NVME_REG_INTMS          0x000CULL
#define NVME_REG_INTMC          0x0010ULL
#define NVME_REG_CC             0x0014ULL
#define NVME_REG_CSTS           0x001CULL
#define NVME_REG_AQA            0x0024ULL
#define NVME_REG_ASQ            0x0028ULL
#define NVME_REG_ACQ            0x0030ULL
#define NVME_REG_DBS            0x1000ULL

#define NVME_CC_EN              (1u << 0)
#define NVME_CC_SHN_NORMAL      (1u << 14)
#define NVME_CC_IOSQES_SHIFT    16u
#define NVME_CC_IOCQES_SHIFT    20u

#define NVME_CSTS_RDY           (1u << 0)
#define NVME_CSTS_CFS           (1u << 1)
#define NVME_CSTS_SHST_MASK     (0x3u << 2)
#define NVME_CSTS_SHST_DONE     (0x2u << 2)

#define NVME_ADMIN_DELETE_IO_SQ 0x00u
#define NVME_ADMIN_CREATE_IO_SQ 0x01u
#define NVME_ADMIN_DELETE_IO_CQ 0x04u
#define NVME_ADMIN_CREATE_IO_CQ 0x05u
#define NVME_ADMIN_IDENTIFY     0x06u
#define NVME_ADMIN_SET_FEATURES 0x09u
#define NVME_ADMIN_GET_FEATURES 0x0Au

#define NVME_NVM_FLUSH          0x00u
#define NVME_NVM_WRITE          0x01u
#define NVME_NVM_READ           0x02u

#define NVME_CNS_NAMESPACE      0x00u
#define NVME_CNS_CONTROLLER     0x01u

#define NVME_FEAT_NUM_QUEUES    0x07u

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
    uint16_t cmd_id;
    uint16_t status_phase;
} nvme_cqe_t;

typedef struct __attribute__((packed)) {
    uint16_t ms;
    uint8_t  ds;
    uint8_t  rp;
} nvme_lbaf_t;

typedef struct __attribute__((packed)) {
    uint64_t    nsze;
    uint64_t    ncap;
    uint64_t    nuse;
    uint8_t     nsfeat;
    uint8_t     nlbaf;
    uint8_t     flbas;
    uint8_t     rsvd_11_25[15];
    uint8_t     rsvd_26_127[102];
    nvme_lbaf_t lbaf[16];
    uint8_t     rsvd_192_4095[3904];
} nvme_id_ns_t;

typedef struct __attribute__((packed)) {
    uint16_t vid;
    uint16_t ssvid;
    char     sn[20];
    char     mn[40];
    char     fr[8];
    uint8_t  rab;
    uint8_t  ieee[3];
    uint8_t  cmic;
    uint8_t  mdts;
    uint8_t  rsvd_78_255[178];
    uint8_t  rsvd_256_511[256];
    uint8_t  rsvd_512_4095[3584];
} nvme_id_ctrl_t;

typedef struct {
    uint16_t  qid;
    uint16_t  depth;
    uint16_t  sq_tail;
    uint16_t  cq_head;
    uint16_t  next_cid;
    uint8_t   cq_phase;
    uint64_t  sq_phys;
    nvme_sqe_t *sq_virt;
    uint64_t  cq_phys;
    nvme_cqe_t *cq_virt;
    uint64_t  prp_list_phys;
    uint64_t *prp_list_virt;
    uintptr_t sq_db;
    uintptr_t cq_db;
} nvme_queue_t;

typedef struct nvme_controller nvme_controller_t;
typedef struct nvme_block_dev  nvme_block_dev_t;

typedef struct {
    int  (*read)(nvme_block_dev_t *dev, uint64_t lba, uint32_t count, void *dst);
    int  (*write)(nvme_block_dev_t *dev, uint64_t lba, uint32_t count, const void *src);
    int  (*flush)(nvme_block_dev_t *dev);
} nvme_block_ops_t;

typedef struct {
    int  (*reset)(nvme_controller_t *ctrl);
    int  (*submit)(nvme_controller_t *ctrl, nvme_queue_t *q, const nvme_sqe_t *cmd,
                   uint32_t timeout_ms, nvme_cqe_t *cqe_out);
    void (*shutdown)(nvme_controller_t *ctrl);
} nvme_ctrl_ops_t;

struct nvme_block_dev {
    const nvme_block_ops_t *ops;
    nvme_controller_t      *ctrl;
    uint32_t                nsid;
    uint32_t                block_size;
    uint64_t                block_count;
    bool                    present;
};

struct nvme_controller {
    const nvme_ctrl_ops_t  *ops;
    bool                    initialized;
    uint8_t                 bus;
    uint8_t                 dev;
    uint8_t                 func;
    uintptr_t               bar0_virt;
    uint64_t                bar0_phys;
    size_t                  bar0_size;
    uint32_t                db_stride_bytes;
    uint32_t                mps_bytes;
    uint32_t                max_xfer_bytes;
    uint32_t                timeout_ms_default;
    nvme_queue_t            admin_q;
    nvme_queue_t            io_q;
    uint32_t                num_ns;
    nvme_block_dev_t        ns[NVME_MAX_NAMESPACES];
};

extern const nvme_ctrl_ops_t  nvme_default_ctrl_ops;
extern const nvme_block_ops_t nvme_default_block_ops;
typedef struct {
    int               (*probe)(uint8_t bus, uint8_t dev, uint8_t func);
    int               (*reset)(nvme_controller_t *ctrl);
    int               (*submit)(nvme_controller_t *ctrl, nvme_queue_t *q, const nvme_sqe_t *cmd,
                                uint32_t timeout_ms, nvme_cqe_t *cqe_out);
    nvme_block_dev_t *(*get_block_dev)(int ctrl_idx, uint32_t ns_idx);
    int               (*read)(uint8_t drive, uint64_t lba, uint8_t *buffer);
    int               (*write)(uint8_t drive, uint64_t lba, const uint8_t *buffer);
    int               (*flush)(nvme_block_dev_t *dev);
    void              (*shutdown_ctrl)(nvme_controller_t *ctrl);
    void              (*shutdown_all)(void);
    void              (*tick_ms)(void);
    void              (*add_ms)(uint64_t ms);
} nvme_vtable_t;
extern const nvme_vtable_t nvme;

typedef struct {
    int (*read)(uint8_t drive, uint64_t lba, uint8_t *buffer);
    int (*write)(uint8_t drive, uint64_t lba, const uint8_t *buffer);
} disk_vtable_t;

extern const disk_vtable_t disk;

#define NVME_PAGE_SIZE          4096ULL
#define NVME_MAX_CHUNK_PAGES    16u
#define NVME_PRP_ENTRIES        (NVME_PAGE_SIZE / sizeof(uint64_t))

// copied everyrrthing in my old driver lol
#define XHCI_USBCMD               0x00u
#define XHCI_USBSTS               0x04u
#define XHCI_CRCR                 0x18u
#define XHCI_DCBAAP               0x30u
#define XHCI_CONFIG               0x38u
#define XHCI_PORTSC_BASE          0x400u

#define USBCMD_RUN                (1u << 0)
#define USBCMD_HCRST              (1u << 1)
#define USBCMD_INTE               (1u << 2)

#define USBSTS_HCH                (1u << 0)
#define USBSTS_EINT               (1u << 3)

#define PORTSC_CCS                (1u << 0)
#define PORTSC_PED                (1u << 1)
#define PORTSC_PR                 (1u << 4)
#define PORTSC_PP                 (1u << 9)
#define PORTSC_CSC                (1u << 17)
#define PORTSC_PRC                (1u << 21)

#define TRB_NORMAL                1u
#define TRB_SETUP_STAGE           2u
#define TRB_DATA_STAGE            3u
#define TRB_STATUS_STAGE          4u
#define TRB_LINK                  6u
#define TRB_ENABLE_SLOT           9u
#define TRB_ADDRESS_DEV           11u
#define TRB_CONFIG_EP             12u
#define TRB_TRANSFER_EVT          32u
#define TRB_CMD_COMP_EVT          33u

#define RING_SIZE                 64u
#define KEY_BUF_SIZE              128u

#define USB_REQ_CLEAR_FEATURE   1u
#define USB_FEAT_ENDPOINT_HALT  0u
#define USB_REQ_GET_DESCRIPTOR    0x06u
#define USB_REQ_SET_CONFIGURATION 0x09u
#define USB_DESC_DEVICE           0x01u
#define USB_DESC_CONFIGURATION    0x02u

#define USB_CLASS_HID             0x03u
#define USB_SUBCLASS_BOOT         0x01u
#define USB_PROTO_KEYBOARD        0x01u
#define USB_PROTO_MOUSE           0x02u
#define HID_REQ_SET_IDLE          0x0Au
#define HID_REQ_SET_PROTOCOL      0x0Bu
#define HID_PROTO_BOOT            0x00u

#define USB_CLASS_MSC             0x08u
#define MSC_SUBCLASS_SCSI         0x06u
#define MSC_PROTO_BOT             0x50u

#define CBW_SIGNATURE             0x43425355u
#define CSW_SIGNATURE             0x53425355u
#define CBW_FLAG_IN               0x80u
#define CBW_FLAG_OUT              0x00u

#define SCSI_OP_TEST_UNIT_READY   0x00u
#define SCSI_OP_REQUEST_SENSE     0x03u
#define SCSI_OP_INQUIRY           0x12u
#define SCSI_OP_READ_CAP_10       0x25u
#define SCSI_OP_READ_10           0x28u
#define SCSI_OP_WRITE_10          0x2Au

#define XHCI_CC_SUCCESS           1u
#define XHCI_CC_STALL_ERROR       6u
#define XHCI_CC_SHORT_PACKET      13u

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
#define KEY_RIGHT   0x92
#define KEY_LEFT    0x93
#define KEY_DOWN    0x94
#define KEY_UP      0x95

#define ALIGN_UP(x, align)   (((x) + ((align) - 1)) & ~((align) - 1))
#define ALIGN_DOWN(x, align) ((x) & ~((align) - 1))

#define CTX_SLOT_DW0(route, speed, mtt, hub, entries) \
    (((uint32_t)(route) & 0xFFFFFu) | (((uint32_t)(speed) & 0xFu) << 20) | \
     (((uint32_t)(mtt) & 1u) << 25) | (((uint32_t)(hub) & 1u) << 26) | \
     (((uint32_t)(entries) & 0x1Fu) << 27))

#define CTX_SLOT_DW1(rh_port, num_ports) \
    ((((uint32_t)(rh_port) & 0xFFu) << 16) | (((uint32_t)(num_ports) & 0xFFu) << 24))

typedef uint64_t phys_addr_t;

typedef struct __attribute__((aligned(16))) {
    uint64_t param;
    uint32_t status;
    uint32_t control;
} xhci_trb_t;

typedef struct {
    xhci_trb_t *trbs;
    phys_addr_t phys;
    uint32_t    enqueue;
    uint8_t     pcs;
} xhci_ring_t;

typedef struct {
    volatile uint8_t  *cap_base;
    volatile uint8_t  *op_base;
    volatile uint8_t  *rt_base;
    volatile uint32_t *db_base;
    uint32_t           max_slots;
    uint32_t           max_ports;

    uint64_t          *dcbaa;
    phys_addr_t        dcbaa_phys;

    xhci_ring_t        cmd_ring;
    xhci_trb_t        *evt_ring;
    phys_addr_t        evt_ring_phys;
    uint32_t           evt_dequeue;
    uint8_t            evt_ccs;
} xhci_ctrl_t;

typedef struct __attribute__((packed)) {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_transfer_length;
    uint8_t  flags;
    uint8_t  lun;
    uint8_t  cb_length;
    uint8_t  cb[16];
} msc_cbw_t;

typedef struct __attribute__((packed)) {
    uint32_t signature;
    uint32_t tag;
    uint32_t data_residue;
    uint8_t  status;
} msc_csw_t;

typedef enum {
    DEV_ROLE_UNKNOWN = 0,
    DEV_ROLE_HID_KBD,
    DEV_ROLE_HID_MOUSE,
    DEV_ROLE_MSC
} usb_dev_role_t;

typedef struct {
    xhci_ctrl_t   *hc;
    uint8_t        slot_id;
    uint8_t        port_id;
    usb_dev_role_t role;

    uint8_t        ep_in_dci;
    uint8_t        ep_out_dci;
    uint16_t       ep_in_mps;
    uint16_t       ep_out_mps;
    uint8_t        ep_in_type;
    uint8_t        ep_out_type;

    xhci_ring_t    ep0_ring;
    xhci_ring_t    ep_in_ring;
    xhci_ring_t    ep_out_ring;

    uint8_t       *kbd_rpt_buf;
    phys_addr_t    kbd_rpt_phys;
    uint8_t       *mouse_rpt_buf;
    phys_addr_t    mouse_rpt_phys;

    uint32_t       msc_tag;
    uint32_t       block_size;
    uint64_t       block_count;
} usb_device_t;

extern xhci_ctrl_t  g_xhci;
extern usb_device_t g_kbd_dev;
extern usb_device_t g_mouse_dev;
extern usb_device_t g_msc_dev;
extern bool         g_kbd_ready;
extern bool         g_mouse_ready;
extern bool         g_msc_ready;

extern char         g_key_ring[KEY_BUF_SIZE];
extern size_t       g_key_head;
extern size_t       g_key_tail;
extern uint8_t      g_prev_keys[6];
extern uint8_t      g_prev_mouse_buttons;

#define BLOCK_SIZE 512
extern uint8_t     *g_msc_bounce_buf;
extern phys_addr_t  g_msc_bounce_phys;

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    bool (*bulk_transfer)(usb_device_t *dev, bool dir_in,
                          void *buf, phys_addr_t phys, uint32_t len);
    bool (*scsi_command)(usb_device_t *dev, const uint8_t *cdb, uint8_t cdb_len,
                         bool data_in, void *data_buf, phys_addr_t data_phys,
                         uint32_t data_len);
    bool (*init_device)(usb_device_t *dev);
    bool (*present)(void);
    uint64_t (*sector_count)(void);
    bool (*ensure_bounce)(void);
    int (*read_sector)(uint64_t lba, uint8_t *buffer);
    int (*write_sector)(uint64_t lba, const uint8_t *buffer);
} xhci_msc_vtable;

typedef struct {
    bool (*init_device)(usb_device_t *dev, uint8_t iface_subclass,
                        uint8_t iface_proto, uint8_t iface_num);
    void (*queue_kbd_poll)(usb_device_t *dev);
    void (*queue_mouse_poll)(usb_device_t *dev);
    void (*poll_events)(void);
    void (*process_kbd_report_ex)(const uint8_t *rpt, uint16_t len);
    void (*process_kbd_report)(const uint8_t rpt[8]);
    void (*process_mouse_report)(const uint8_t rpt[4]);
    void (*set_fn_state)(bool pressed);
    void (*toggle_fn_state)(void);
    bool (*get_fn_state)(void);
    char (*usage_to_ascii_ex)(uint8_t usage, bool shift, bool caps_lock);
    char (*usage_to_ascii)(uint8_t usage, bool shift);
    void (*key_push)(char c);
    bool (*key_pop)(char *out);
    int (*init_keyboard)(void);
    char (*get_key)(void);
} xhci_hid_vtable;

typedef struct {
    void *(*dma_alloc_pages)(size_t size, phys_addr_t *out_phys);
    void (*dma_free_pages)(void *virt, size_t size);
    void (*ring_init)(xhci_ring_t *r, xhci_trb_t *buf, phys_addr_t phys);
    void (*ring_enqueue)(xhci_ring_t *r, uint64_t param, uint32_t status,
                       uint32_t ctrl_no_cycle);
    void (*ring_doorbell)(xhci_ctrl_t *hc, uint32_t slot_id, uint32_t target);
    bool (*find_controller)(uint64_t *out_bar0_phys);
    bool (*init)(xhci_ctrl_t *hc, volatile uint8_t *mmio_base);
    bool (*wait_event)(xhci_ctrl_t *hc, uint32_t expected_type,
                       xhci_trb_t *out_evt);
    uint32_t (*port_speed)(xhci_ctrl_t *hc, uint32_t port_id);
    uint16_t (*default_ep0_mps)(uint32_t speed);
    bool (*reset_port)(xhci_ctrl_t *hc, uint32_t port_id);
    bool (*configure_ep_in)(usb_device_t *dev, uint8_t interval_exp);
    bool (*configure_msc_endpoints)(usb_device_t *dev);
    bool (*enumerate_slot)(xhci_ctrl_t *hc, uint8_t port_id,
                         usb_device_t *out_dev);
    bool (*control_transfer)(usb_device_t *dev,
                             uint8_t bmRequestType, uint8_t bRequest,
                             uint16_t wValue, uint16_t wIndex, uint16_t wLength,
                             void *data_buf, phys_addr_t data_phys);
    const xhci_hid_vtable *hid;
    const xhci_msc_vtable *msc;
} xhci_vtable;

extern const xhci_vtable xhci;

#define MAX_CPUS 256

typedef struct {
    uint32_t cpu_index;
    uint32_t lapic_id;
    uint8_t  is_bsp;
    volatile uint8_t online;
    volatile uint64_t ticks;
    void    *stack_top;
} cpu_local_t;

typedef struct {
    volatile uint32_t locked;
} spinlock_t;

void         init_smp(void);
uint32_t     smp_cpu_count(void);
uint32_t     smp_current_cpu_index(void);
cpu_local_t *smp_current_cpu(void);
void         smp_send_ipi(uint32_t target_lapic_id, uint8_t vector);
void         spin_lock(spinlock_t *lock);

int run(char* filename, size_t size, int argc, char** argv);
void* kmalloc(size_t size);
void kfree(void* ptr);

// acpi functions
typedef struct {
    void (*reboot)(void);
    void (*shutdown)(void);
} acpi_table;

extern const acpi_table acpi;

// rtc time
typedef struct {
    uint8_t  second;
    uint8_t  minutes;
    uint8_t  hour;
    uint8_t  day;
    uint8_t  month;
    uint16_t year;
    uint8_t  weekday;
} rtc_t;

struct rtc_device;

typedef struct {
    rtc_t       (*get_time)(struct rtc_device *dev);
    const char *(*get_weekday_name)(uint8_t weekday);
    const char *(*get_month_name)(uint8_t month);
    void        (*date_to_str)(struct rtc_device *dev, const rtc_t *time, char *buf);
    void        (*time_to_str)(struct rtc_device *dev, const rtc_t *time, char *buf);
    void        (*to_str)(struct rtc_device *dev, const rtc_t *time, char *buf);
} rtc_ops_t;

typedef struct rtc_device {
    const rtc_ops_t *ops;
    uint16_t         addr_port;
    uint16_t         data_port;
} rtc_device_t;

static inline rtc_t rtc_get_time(rtc_device_t *dev) {
    return dev->ops->get_time(dev);
}

static inline void rtc_to_str(rtc_device_t *dev, const rtc_t *time, char *buf) {
    dev->ops->to_str(dev, time, buf);
}

extern const rtc_ops_t rtc;
extern rtc_device_t rtc_dev;

// pc speaker;
typedef struct {
    void (*play)(uint32_t freq);
    void (*stop)(void);
    void (*beep)(uint32_t freq, uint32_t ms);
} pcspk_driver_t;

extern const pcspk_driver_t pcspk;

#endif