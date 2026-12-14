#ifndef DOGEIO_H
#define DOGEIO_H

#include <stdint.h>
#include <bool.h>
#include <stddef.h>

#define TERMINAL_COLS 160
#define TERMINAL_ROWS 67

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

typedef enum {
    DRIVE_NONE = 0,
    DRIVE_SATA = 1,
    DRIVE_NVME = 2
} drive_type_t;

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
size_t input(const char *prompt, char *buf, size_t len);
size_t input_masked(const char *prompt, char *buf, size_t len, bool mask);
void wait_for_next(void);

// gdt stuff, or whatever. I do not want the 50 different header mess again
// or some garbage like that.
void init_gdt_tss(void);
void init_idt(void);
void init_fpu(void);
uint64_t apic_ticks(void);
bool init_apic(void);
bool init_apic_timer(uint8_t vector, uint32_t initial_count);
void apic_tick(void);

#define ATA_DATA         0x1F0
#define ATA_FEATURES     0x1F1
#define ATA_SECTOR_COUNT 0x1F2
#define ATA_SECTOR_CNT   0x1F2
#define ATA_LBA_LOW      0x1F3
#define ATA_LBA_MID      0x1F4
#define ATA_LBA_HIGH     0x1F5
#define ATA_DRIVE_HEAD   0x1F6
#define ATA_STATUS       0x1F7
#define ATA_COMMAND      0x1F7
#define ATA_STATUS_ERR   0x01
#define ATA_STATUS_DF    0x20
#define ATA_STATUS_DRQ   0x08
#define ATA_STATUS_BSY   0x80
#define ATA_TIMEOUT      1000000000U
#define ATA_DRIVE_COUNT  2

#define BLOCK_SIZE       512

#define ATA_PRIMARY_MASTER     0
#define ATA_PRIMARY_SLAVE      1
#define ATA_SECONDARY_MASTER   2
#define ATA_SECONDARY_SLAVE    3

#define PERM_READ       (1 << 0)
#define PERM_WRITE      (1 << 1)
#define PERM_EXEC       (1 << 2)
#define PERM_DELETE     (1 << 3)
#define PERM_ADMIN_ONLY (1 << 7)

#define EXFAT_ENTRY_BITMAP      0x81
#define EXFAT_ENTRY_UPCASE      0x82
#define EXFAT_ENTRY_FILE        0x85
#define EXFAT_ENTRY_STREAM      0xC0
#define EXFAT_ENTRY_NAME        0xC1
#define EXFAT_ENTRY_PERM        0xE0    // our custom benign secondary entry

typedef struct __attribute__((packed)) {
    uint8_t jump[3];        // 0xEB, 0x76, and 0x90
    char fs_name[8];        // is "EXFAT   "
    uint8_t zeros[53];      // /dev/zero that shi
    uint64_t offset;        // offset
    uint64_t volume;        // volume length
    uint32_t foffset;       // fat offset, from FAT origin
    uint32_t flength;       // fat length, size of a FAT in unit of
                            // sector
    uint32_t choffset;      // cluster heap offset origin from the top
                            // of the volume.
    uint32_t ccount;        // cluster count, about of clusters on drive.
    uint32_t fcord;         // first cluster at root
    uint32_t serial;        // volume serial number
    uint16_t fs_revision;   // file system revision
    uint16_t volume_flags;  // bit 0 is active FAT, bit 1 is volume dirty,
                            // bit 2 is failure, rest are zeros
    uint8_t sector_shift;   // shifting up
    uint8_t sectors_pch;    // sectirs per cluster shift
    uint8_t fat_num;        // number of fat
    uint8_t drive;          // yo what drive are we
    uint8_t percent_used;   // percnt of drive used, 0xFF is invalid (-1)
    uint8_t reserved[7];    // guess what, more zeros.
    uint8_t code[390];      // thats alot of empty space
    uint16_t sig;           // signature
} exfat_start_sector;

typedef struct __attribute__((packed)) {
    uint8_t entry_type;     // 0x85
    uint8_t scount;         // number of secondary entries following this one
                            // (stream + name entries + 1 if perm_entry exists!)
    uint16_t checksum;      // 16-bit rotating checksum of the ENTIRE entry set
                            // (including perm_entry, skipping these 2 bytes)
    uint16_t attribute;
    uint16_t reserved1;
    uint32_t time_stamp;
    uint32_t last_modified;
    uint32_t last_accessed;
    uint8_t increment;
    uint8_t last_modified_increment;
    uint8_t TZoffset;
    uint8_t last_modified_TZoffset;
    uint8_t last_accessed_TZoffset;
    uint8_t reserved2[7];
} file_entry;

typedef struct __attribute__((packed)) {
    uint8_t entry_type;             // 0xC0
    uint8_t secondary_flags;
    uint8_t reserved1;
    uint8_t name_length;
    uint16_t name_hash;
    uint16_t reserved2;
    uint64_t valid_data_length;
    uint32_t reserved3;
    uint32_t first_cluster;
    uint64_t data_length;
} stream_entry;

typedef struct __attribute__((packed)) {
    uint8_t entry_type;             // 0xC1
    uint8_t secondary_flags;
    uint16_t filename[15];          // heads up: exFAT stores UTF-16LE (15 chars = 30 bytes)
} file_name_entry;

typedef struct __attribute__((packed)) {
    uint8_t entry_type;             // 0xE0 (EXFAT_ENTRY_PERM)
    uint8_t secondary_flags;        // 0x00 (must have bit 0 = 0 so exFAT knows there's no cluster chain)
    uint8_t perm;                   // the sacred 1-byte permission mask
    uint8_t reserved[29];           // yup, 29 more bytes of pure /dev/zero bliss
} perm_entry;

typedef struct {
    uint64_t poffset_bytes;

    uint32_t bytes_per_sector;      // guess what idiots, it's 512bytes.
    uint32_t sectors_per_cluster;   // how many sectors are in a single cluster
    uint32_t bytes_per_cluster;     // how about bytes are in a cluster?

    uint64_t offset_bytes;          // the offset from each fat (bad name microsoft)
    uint64_t heap_offset_bytes;
    uint32_t root_cluster;          // the cluster at root
    uint32_t cluster_count;         // mate, how many clusters are there?

    // second stage, where you get your hopes up then fall
    // into depression, Also known has bitmaps and upcases.
    uint32_t bitmap_cluster;
    uint64_t bitmap_size;
    uint32_t upcase_cluster;
    uint64_t upcase_size;
} mount_t;

// btw: bitmaps track which clusters are free (0) or taken (1), 1 bit per cluster!
typedef struct __attribute__((packed)) {
    uint8_t entry_type;             // 0x81
    uint8_t flags;
    uint8_t reserved[18];           // thought mainstream operating systems aren't bloated
                                    // enough? MORE RESERVED ZEROS :D
    uint32_t first_cluster;         // first cluster in a bitmap
    uint64_t data_length;           // size of bitmap in bytes
} bitmap;

// upcases
typedef struct __attribute__((packed)) {
    uint8_t entry_type;             // is 0x82
    uint8_t reserved1;              // guess what, more zeros.
    uint32_t checksum;              // checksum, idk the magic.
    uint8_t reserved[12];           // OH GOD MORE ZEROS HELP ME
    uint32_t first_cluster;         // first cluster of the upcase table
    uint64_t size;                  // size of table;
} upcase;

typedef struct {
    char name[256];
    uint32_t size;
    uint8_t is_dir;
    uint32_t first_cluster;
    uint8_t perm;
} fs_t;

// paging macros
#define PAGE_PRESENT       (1ULL << 0)
#define PAGE_WRITABLE      (1ULL << 1)
#define PAGE_USER          (1ULL << 2)
#define PAGE_WRITE_THROUGH (1ULL << 3)
#define PAGE_CACHE_DISABLE (1ULL << 4)
#define PAGE_LARGE         (1ULL << 7)
#define PAGE_HUGE          (1ULL << 7)
#define PAGE_NO_EXECUTE    (1ULL << 63)
#define PTE_NX             (1ULL << 63)
#define PAGE_ADDRESS_MASK  0x000FFFFFFFFFF000ULL
#define PTE_ADDR_MASK      0x000FFFFFFFFFF000ULL
#define MSR_IA32_EFER      0xC0000080
#define EFER_NXE           (1ULL << 11)
#define DATA_AMOUNT        8192
#define PAGE_USER_FLAGS    (PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER)

#define ALIGN_UP(x, align)   (((x) + ((align) - 1)) & ~((align) - 1))
#define ALIGN_DOWN(x, align) ((x) & ~((align) - 1))

#define PAGE_SIZE          0x1000

void      *map_kernel_mmio(uint64_t phys_addr, size_t size);
void      cleanup_pages(void);
void      init_memory(void);
void      init_vmm(void);
uint64_t  alloc_page(void);
void      free_page(uintptr_t phys_addr);
bool      map_page(uintptr_t virt_addr, uintptr_t phys_addr, uint64_t flags);
uintptr_t unmap_page(uintptr_t virt_addr);
void      setup_ring3_memory(uint64_t user_code_virt, uint64_t user_stack_virt, const uint8_t *user_code, size_t code_size);
uintptr_t create_pml4(void);
bool      map_page_pml4(uintptr_t pml4_phys, uintptr_t virt_addr, uintptr_t phys_addr, uint64_t flags);
uintptr_t unmap_page_pml4(uintptr_t pml4_phys, uintptr_t virt_addr);
void      destroy_pml4(uintptr_t pml4_phys);
void      zero_page_4k(void *virt_addr);

// pcie, sata, usb or some io shit
void     pcie_init_system(uint64_t v_addr, uint8_t start_bus, uint8_t end_bus);
void     init_pcie(void);
uint32_t pcie_read32(uint8_t bus, uint8_t device, uint8_t function, uint16_t reg_offset);
void     pcie_write32(uint8_t bus, uint8_t device, uint8_t function, uint16_t reg_offset, uint32_t value);

typedef struct {
    uint64_t address;
    uint64_t size;
    bool is_mmio;
    bool is_64bit;
} pci_bar_t;

void init_pci_ecam(uintptr_t rsdp_phys_addr);

uint32_t pci_read_32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);
void     pci_write_32(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset, uint32_t val);
uint16_t pci_read_16(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);
uint8_t  pci_read_8(uint8_t bus, uint8_t slot, uint8_t func, uint16_t offset);

void      pci_enable_device(uint8_t bus, uint8_t slot, uint8_t func);
pci_bar_t pci_get_bar(uint8_t bus, uint8_t slot, uint8_t func, uint8_t bar_index);
bool      pci_find_ahci(uint8_t *out_bus, uint8_t *out_slot, uint8_t *out_func, uint64_t *out_bar5_phys);

// sata and ahci
void     ahci_sata_init(uintptr_t ecam_base_addr);
int      ahci_exec_cmd(uint32_t port_num, uint64_t lba, uint32_t count, uint8_t write, uintptr_t buf_phys);

int      ata_select_drive(uint8_t drive);
uint8_t  ata_current_drive(void);
int      ata_drive_present(uint8_t drive);
uint64_t ata_drive_sector_count(uint8_t drive);
int      ata_read_sector(uint8_t drive, uint64_t lba, uint8_t *buffer);
int      ata_write_sector(uint8_t drive, uint64_t lba, const uint8_t *buffer);
void     ata_probe_devices(void);
void     sata_init(uintptr_t ecam_base_addr);

// exfat
uint8_t get_perm(mount_t *vol, uint32_t dir_cluster, const char *target_name, uint8_t default_perm);
int     mount(mount_t *vol, uint8_t *cluster_buf);
int     create_file(mount_t *vol, const char *name);
int     write_file(mount_t *vol, const char *name, const uint8_t *data, uint64_t size);
int     read_file(mount_t *vol, const char *name, uint8_t *out_buf, uint64_t max_size, uint64_t *bytes_read_out);
int     read_file_at(mount_t *vol, const char *name, uint8_t *out_buf, uint64_t offset, uint64_t size, uint64_t *bytes_read_out);
int     append_file(mount_t *vol, const char *name, const uint8_t *data, uint64_t size);
int     create_dir(mount_t *vol, const char *path);
int     delete_file(mount_t *vol, const char *name);
int     change_dir(mount_t *vol, const char *path);
void    get_cwd(char *buffer, int size);

// vfs
int  fs_mount(void);
int  fs_get_size(char *filename, uint32_t *size);
int  fs_create(char *filename);
int  fs_read(char *filename, char *data, uint64_t size);
int  fs_write(char *filename, char *data, uint64_t size);
int  fs_append_raw(char *filename, uint8_t *data, uint64_t size);
bool fs_exists(char *filename);
int  fs_write_force(char *filename, char *data, uint64_t size);
int  fs_list(char *path, fs_t *out, int max_entries);
int  fs_mkdir(char *path);
int  fs_chdir(char *path);
void fs_get_dir(char *buffer, int size);
int  fs_delete(char *filename);
int  fs_read_raw(char *filename, uint8_t *buffer, uint64_t size);
int  fs_write_raw(char *filename, uint8_t *buffer, uint64_t size);
int  fs_read_raw_at(char *filename, uint8_t *buffer, uint64_t offset, uint64_t size);

// usb (just xhci, wait usb 4 exists?)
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

#define CTX_SLOT_DW0(route, speed, mtt, hub, entries) \
    (((uint32_t)(route) & 0xFFFFFu) | (((uint32_t)(speed) & 0xFu) << 20) | \
     (((uint32_t)(mtt) & 1u) << 25) | (((uint32_t)(hub) & 1u) << 26) | \
     (((uint32_t)(entries) & 0x1Fu) << 27))

#define CTX_SLOT_DW1(rh_port, num_ports) \
    ((((uint32_t)(rh_port) & 0xFFu) << 16) | (((uint32_t)(num_ports) & 0xFFu) << 24))

#define CTX_EP_DW1(err_cnt, ep_type, hid, max_burst, mps) \
    ((((uint32_t)(err_cnt) & 0x3u) << 1) | (((uint32_t)(ep_type) & 0x7u) << 3) | \
     (((uint32_t)(hid) & 1u) << 7) | (((uint32_t)(max_burst) & 0xFFu) << 8) | \
     (((uint32_t)(mps) & 0xFFFFu) << 16))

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

extern drive_type_t g_active_drive;
extern uint8_t     *g_msc_bounce_buf;
extern phys_addr_t  g_msc_bounce_phys;

void *dma_alloc_pages(size_t size, phys_addr_t *out_phys);
void dma_free_pages(void *virt, size_t size);

void key_push(char c);
bool key_pop(char *out);
void hid_set_fn_state(bool pressed);
void hid_toggle_fn_state(void);
bool hid_get_fn_state(void);
char hid_usage_to_ascii_ex(uint8_t usage, bool shift, bool caps_lock);
char hid_usage_to_ascii(uint8_t usage, bool shift);

void ring_init(xhci_ring_t *r, xhci_trb_t *buf, phys_addr_t phys);
void ring_enqueue(xhci_ring_t *r, uint64_t param, uint32_t status, uint32_t ctrl_no_cycle);
void ring_doorbell(xhci_ctrl_t *hc, uint32_t slot_id, uint32_t target);

bool xhci_wait_event(xhci_ctrl_t *hc, uint32_t expected_type, xhci_trb_t *out_evt);
uint32_t xhci_port_speed(xhci_ctrl_t *hc, uint32_t port_id);
uint16_t xhci_default_ep0_mps(uint32_t speed);
bool xhci_init(xhci_ctrl_t *hc, volatile uint8_t *mmio_base);
bool xhci_reset_port(xhci_ctrl_t *hc, uint32_t port_id);

bool usb_control_transfer(usb_device_t *dev,
                          uint8_t bmRequestType, uint8_t bRequest,
                          uint16_t wValue, uint16_t wIndex, uint16_t wLength,
                          void *data_buf, phys_addr_t data_phys);

bool xhci_configure_ep_in(usb_device_t *dev, uint8_t interval_exp);
bool xhci_configure_msc_endpoints(usb_device_t *dev);
void hid_queue_kbd_poll(usb_device_t *dev);
void hid_queue_mouse_poll(usb_device_t *dev);
bool hid_init_device(usb_device_t *dev, uint8_t iface_subclass, uint8_t iface_proto, uint8_t iface_num);
void hid_process_kbd_report_ex(const uint8_t *rpt, uint16_t len);
void hid_process_kbd_report(const uint8_t rpt[8]);
void hid_process_mouse_report(const uint8_t rpt[4]);
void hid_poll_events(void);

bool msc_bulk_transfer(usb_device_t *dev, bool dir_in,
                       void *buf, phys_addr_t phys, uint32_t len);
bool msc_scsi_command(usb_device_t *dev, const uint8_t *cdb, uint8_t cdb_len,
                      bool data_in, void *data_buf, phys_addr_t data_phys, uint32_t data_len);
bool msc_init_device(usb_device_t *dev);

bool usb_enumerate_slot(xhci_ctrl_t *hc, uint8_t port_id, usb_device_t *out_dev);
bool xhci_find_controller(uint64_t *out_bar0_phys);

bool usb_msc_present(void);
uint64_t usb_msc_sector_count(void);
bool usb_msc_ensure_bounce(void);
int usb_msc_read_sector(uint64_t lba, uint8_t *buffer);
int usb_msc_write_sector(uint64_t lba, const uint8_t *buffer);

int init_keyboard(void);
char get_key(void);
void emit_char(char c, bool mask);

// date and time RTC
void init_rtc_time(void);
void update_time(void);
uint64_t get_epoch_seconds(void);
char* get_time(void);
char* get_date(void);

// serial
void init_serial(void);
void sprintf(const char *fmt, ...);
void sleep_ms(uint64_t ms);

// registers, and one init syscall function
void init_syscalls(void);

// elf
typedef enum {
    ELF_OK = 0,
    ELF_INVALID_MAGIC,
    ELF_UNSUPPORTED_CLASS,
    ELF_UNSUPPORTED_DATA_ENCODING,
    ELF_UNSUPPORTED_VERSION,
    ELF_UNSUPPORTED_TYPE,
    ELF_UNSUPPORTED_MACHINE,
    ELF_INVALID_PROGRAM_HEADER_OFFSET,
    ELF_INVALID_SECTION_HEADER_OFFSET,
    ELF_INVALID_PROGRAM_HEADER_SIZE,
    ELF_INVALID_SECTION_HEADER_SIZE,
    ELF_INVALID_PROGRAM_HEADER_COUNT,
    ELF_INVALID_SECTION_HEADER_COUNT,
    ELF_INVALID_SECTION_NAME_STRING_TABLE_INDEX,
    ELF_UNSUPPORTED_OSABI
} status;

typedef struct {
    uint64_t entry;
    uint64_t stack_top;
    uint8_t  osabi;
    uint64_t min_vaddr;
    uint64_t max_vaddr;
    uint64_t cr3;
    uint64_t parent_cr3;
    bool owns_pml4;
} elf_process_t;

#define USER_STACK_TOP   0x00007FFFFFF00000ULL
#define USER_STACK_PAGES 4

static const uint8_t magic[4] = { 0x7F, 'E', 'L', 'F' };
#define CLASS64 2
#define WINDOGE_MARK 0x44 // literally just 'D' for doge, for some reason
                          // i considered 0x55 for the FIVE FIVE

#define ELFDATA2LSB 1     // Little-endian (x86_64, ARM64, RISC-V)
#define EV_CURRENT  1     // Current ELF version

// what is this like
#define ET_EXEC     2     // static executable
#define ET_DYN      3     // shared object / PIE executable

// target arch
#define EM_X86_64   0x3E  // AMD x86-64
#define EM_AARCH64  0xB7  // ARM 64-bit
#define EM_RISCV    0xF3  // RISC-V

// header types
#define PT_NULL     0     // unused entry
#define PT_LOAD     1     // loadable segment (map into memory)
#define PT_DYNAMIC  2     // dynamic linking info
#define PT_INTERP   3     // path to dynamic linker
#define PT_NOTE     4     // auxiliary info
#define PT_PHDR     6     // program header table itself

// segment permissions
#define PF_X        0x1   // you can run this
#define PF_W        0x2   // you can write this
#define PF_R        0x4   // you only can read and not do shit

// oh look another header for the GOD DAMN HEADER PILE
typedef struct {
    uint8_t  e_ident[16];  // magic bytes & metadata
    uint16_t e_type;       // object file type (ET_EXEC, etc.)
    uint16_t e_machine;    // target ISA (EM_X86_64, etc.)
    uint32_t e_version;    // ELF version (EV_CURRENT)
    uint64_t e_entry;      // virtual address of entry point (_start)
    uint64_t e_phoff;      // file offset to Program Header table
    uint64_t e_shoff;      // file offset to Section Header table
    uint32_t e_flags;      // architecture-specific flags
    uint16_t e_ehsize;     // size of this header (64 bytes)
    uint16_t e_phentsize;  // size of one Program Header (56 bytes)
    uint16_t e_phnum;      // number of Program Headers
    uint16_t e_shentsize;  // size of one Section Header (64 bytes)
    uint16_t e_shnum;      // number of Section Headers
    uint16_t e_shstrndx;   // section header string table index
} __attribute__((packed)) Elf64_Ehdr;

typedef struct {
    uint32_t p_type;       // segment type (PT_LOAD, etc.)
    uint32_t p_flags;      // permissions (PF_R, PF_W, PF_X)
    uint64_t p_offset;     // offset of segment data in file
    uint64_t p_vaddr;      // target virtual address in userland
    uint64_t p_paddr;      // physical address (ignored for user apps)
    uint64_t p_filesz;     // bytes to copy from file
    uint64_t p_memsz;      // total bytes in memory (p_memsz - p_filesz = .bss)
    uint64_t p_align;      // segment alignment in memory/file
} __attribute__((packed)) Elf64_Phdr;

int run(char* filename, size_t file_size, int argc, char** argv);

// sound
void speaker_beep(uint32_t hz, uint32_t duration_ms);
void speaker_play(uint32_t hz);
void speaker_stop(void);

// user accounts
#define MAX_USERS    16
#define MAX_USERNAME 32
#define USER_INVALID 0xFF

typedef struct __attribute__((packed)) {
    uint8_t  active;
    uint8_t  uid;
    uint8_t  is_admin;
    char     username[MAX_USERNAME];
    uint64_t pass_hash;
} user_t;

void    users_init(void);
int     user_login(const char *username, const char *password);
void    user_logout(void);
uint8_t user_current_uid(void);
uint8_t user_is_admin(void);
const char *user_current_name(void);
int     user_add(const char *username, const char *password, uint8_t is_admin);
int     user_remove(const char *username);
int     user_passwd(const char *username, const char *new_password);

// power acpi
void reboot(void);
void shutdown(void);

// internet device register
#define NET_CTRL    0x00000
#define NET_STATUS  0x00008
#define NET_EECD    0x00010
#define NET_EERD    0x00014
#define NET_ICR     0x000C0
#define NET_IMS     0x000D0
#define NET_IMC     0x000D8
#define NET_RCTL    0x00100
#define NET_TCTL    0x00400
#define NET_TIPG    0x00410

#define NET_RDBAL   0x02800
#define NET_RDBAH   0x02804
#define NET_RDLEN   0x02808
#define NET_RDH     0x02810
#define NET_RDT     0x02818

#define NET_TDBAL   0x03800
#define NET_TDBAH   0x03804
#define NET_TDLEN   0x03808
#define NET_TDH     0x03810
#define NET_TDT     0x03818

#define NET_MTA     0x05200
#define NET_RAL     0x05400
#define NET_RAH     0x05404

#define CTRL_FD             (1 << 0)
#define CTRL_LRST           (1 << 3)
#define CTRL_ASDE           (1 << 5)
#define CTRL_SLU            (1 << 6)
#define CTRL_ILOS           (1 << 7)
#define CTRL_FRCSPD         (1 << 11)
#define CTRL_FRCDPLX        (1 << 12)
#define CTRL_RST            (1 << 26)
#define CTRL_RFCE           (1 << 27)
#define CTRL_TFCE           (1 << 28)
#define CTRL_VME            (1 << 30)
#define CTRL_PHY_RST        (1 << 31)

#define STATUS_FD           (1 << 0)
#define STATUS_LU           (1 << 1)
#define STATUS_TXOFF        (1 << 4)
#define STATUS_TBIMODE      (1 << 5)
#define STATUS_SPEED_10     (0 << 6)
#define STATUS_SPEED_100    (1 << 6)
#define STATUS_SPEED_1000   (2 << 6)

#define RCTL_EN             (1 << 1)
#define RCTL_SBP            (1 << 2)
#define RCTL_UPE            (1 << 3)
#define RCTL_MPE            (1 << 4)
#define RCTL_LPE            (1 << 5)
#define RCTL_LBM_NONE       (0 << 6)
#define RCTL_LBM_PHY        (3 << 6)
#define RCTL_RDMTS_HALF     (0 << 8)
#define RCTL_RDMTS_QUARTER  (1 << 8)
#define RCTL_RDMTS_EIGHTH   (2 << 8)
#define RCTL_BAM            (1 << 15)
#define RCTL_VFE            (1 << 18)
#define RCTL_CFIEN          (1 << 19)
#define RCTL_CFI            (1 << 20)
#define RCTL_DPF            (1 << 22)
#define RCTL_PMCF           (1 << 23)
#define RCTL_BSEX           (1 << 25)
#define RCTL_SECRC          (1 << 26)

#define RCTL_BSIZE_2048     (0 << 16)
#define RCTL_BSIZE_1024     (1 << 16)
#define RCTL_BSIZE_512      (2 << 16)
#define RCTL_BSIZE_256      (3 << 16)
#define RCTL_BSIZE_16384    ((1 << 16) | RCTL_BSEX)
#define RCTL_BSIZE_8192     ((2 << 16) | RCTL_BSEX)
#define RCTL_BSIZE_4096     ((3 << 16) | RCTL_BSEX)

#define TCTL_EN             (1 << 1)
#define TCTL_PSP            (1 << 3)
#define TCTL_CT_SHIFT       4
#define TCTL_COLD_SHIFT     12
#define TCTL_SWXOFF         (1 << 22)
#define TCTL_RTLC           (1 << 24)
#define TCTL_NRTU           (1 << 25)

#define INT_TXDW            (1 << 0)
#define INT_TXQE            (1 << 1)
#define INT_LSC             (1 << 2)
#define INT_RXSEQ           (1 << 3)
#define INT_RXDMT0          (1 << 4)
#define INT_RXO             (1 << 6)
#define INT_RXT0            (1 << 7)
#define INT_MDAC            (1 << 9)
#define INT_RXCFG           (1 << 10)
#define INT_PHYINT          (1 << 12)
#define INT_TXD_LOW         (1 << 15)
#define INT_SRPD            (1 << 16)

#define RXD_STAT_DD         (1 << 0)
#define RXD_STAT_EOP        (1 << 1)

#define TXD_CMD_EOP         (1 << 0)
#define TXD_CMD_IFCS        (1 << 1)
#define TXD_CMD_RS          (1 << 3)
#define TXD_STAT_DD         (1 << 0)

#define RAH_AV              (1 << 31)

typedef struct {
    volatile uint64_t addr;
    volatile uint16_t length;
    volatile uint16_t checksum;
    volatile uint8_t  status;
    volatile uint8_t  errors;
    volatile uint16_t special;
} __attribute__((packed)) net_rx_desc_t;

typedef struct {
    volatile uint64_t addr;
    volatile uint16_t length;
    volatile uint8_t  cso;
    volatile uint8_t  cmd;
    volatile uint8_t  status;
    volatile uint8_t  css;
    volatile uint16_t special;
} __attribute__((packed)) net_tx_desc_t;

extern uint8_t net_mac[6];

void net_init(uintptr_t bar0_virt);
int net_send(const void *data, uint16_t len);
int net_recv(void *out_buf, uint16_t max_len);
int net_ping_ipv4(const uint8_t dst_ip[4], uint32_t timeout_ms);
int net_resolve_ipv4(const char *hostname, uint8_t address[4], uint32_t timeout_ms);
int tcp_connect(const uint8_t dst_ip[4], const uint8_t dst_mac[6],
                uint16_t dst_port, uint32_t timeout_ms);
int tcp_send(const void *data, uint16_t len);
int tcp_recv(void *buffer, uint16_t capacity, uint32_t timeout_ms);
void tcp_close(void);
bool net_test_tcp_https(const uint8_t gw_mac[6]);
void net_irq_handler(void);
void start_network(void);
void test_networking(void);

// nvme
int          init_nvme(uint64_t nvme_bar0, uint64_t nvme_bar1);
bool         nvme_read(uint64_t lba, uint32_t blocks, uint64_t phys_addr);
bool         nvme_write(uint64_t lba, uint32_t blocks, uint64_t phys_addr);

#define NVME_REG_CAP    0x0000U
#define NVME_REG_VS     0x0008U
#define NVME_REG_CC     0x0014U
#define NVME_REG_CSTS   0x001CU
#define NVME_REG_AQA    0x0024U
#define NVME_REG_ASQ    0x0028U
#define NVME_REG_ACQ    0x0030U
#define NVME_REG_DBS    0x1000U

#define NVME_CC_EN      (1U << 0)
#define NVME_CC_SHN_BIT 14U
#define NVME_CC_IOSQES  (6U << 16)
#define NVME_CC_IOCQES  (4U << 20)

#define NVME_CSTS_RDY   (1U << 0)
#define NVME_CSTS_CFS   (1U << 1)

#define NVME_ADMIN_DEL_IOSQ    0x00U
#define NVME_ADMIN_CREATE_IOSQ 0x01U
#define NVME_ADMIN_DEL_IOCQ    0x04U
#define NVME_ADMIN_CREATE_IOCQ 0x05U
#define NVME_ADMIN_IDENTIFY    0x06U

#define NVME_IO_WRITE 0x01U
#define NVME_IO_READ  0x02U

#define NVME_Q_DEPTH 32U

int          storage_select_drive(uintptr_t ecam_base_addr, uint64_t nvme_bar0, uint64_t nvme_bar1);
drive_type_t storage_drive_type(void);
int          storage_read_sector(uint64_t lba, uint8_t *buffer);
int          storage_write_sector(uint64_t lba, const uint8_t *buffer);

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
void         spin_unlock(spinlock_t *lock);

#define TLS13_CT_CHANGE_CIPHER_SPEC  20u
#define TLS13_CT_ALERT               21u
#define TLS13_CT_HANDSHAKE           22u
#define TLS13_CT_APPLICATION_DATA    23u

#define TLS13_VER_1_2_WIRE           0x0303u
#define TLS13_VER_1_3_EXT            0x0304u

#define TLS13_HS_CLIENT_HELLO        1u
#define TLS13_HS_SERVER_HELLO        2u
#define TLS13_HS_ENCRYPTED_EXT       8u
#define TLS13_HS_CERTIFICATE         11u
#define TLS13_HS_CERTIFICATE_VERIFY  15u
#define TLS13_HS_FINISHED            20u

#define TLS13_CIPHER_AES_128_GCM_SHA256       0x1301u
#define TLS13_CIPHER_AES_256_GCM_SHA384       0x1302u
#define TLS13_CIPHER_CHACHA20_POLY1305_SHA256 0x1303u

#define TLS13_MAX_FRAGMENT_LEN       16384u
#define TLS13_MAX_RECORD_WIRE        (16384u + 256u)
#define TLS13_HASH_MAX_LEN           48u
#define TLS13_KEY_MAX_LEN            32u
#define TLS13_IV_MAX_LEN             12u

typedef enum {
    TLS13_STATE_INIT = 0,
    TLS13_STATE_WAIT_SH,
    TLS13_STATE_WAIT_EE,
    TLS13_STATE_WAIT_CERT,
    TLS13_STATE_WAIT_CV,
    TLS13_STATE_WAIT_SF,
    TLS13_STATE_CONNECTED,
    TLS13_STATE_CLOSED,
    TLS13_STATE_ERROR
} tls13_state_t;

typedef struct {
    uint8_t key[TLS13_KEY_MAX_LEN];
    uint8_t iv[TLS13_IV_MAX_LEN];
    uint64_t seq;
    size_t key_len;
    size_t iv_len;
    bool active;
} tls13_traffic_key_t;

typedef struct {
    tls13_state_t state;

    uint16_t cipher_suite;
    size_t hash_len;

    tls13_traffic_key_t c_hs;
    tls13_traffic_key_t s_hs;

    tls13_traffic_key_t c_app;
    tls13_traffic_key_t s_app;

    uint8_t transcript_hash[32];

    uint8_t client_x25519_priv[32];
    uint8_t client_x25519_pub[32];

    uint8_t server_x25519_pub[32];
    uint8_t shared_secret[32];

    uint8_t early_secret[32];
    uint8_t handshake_secret[32];
    uint8_t master_secret[32];

    uint8_t client_hs_secret[32];
    uint8_t server_hs_secret[32];

    uint8_t client_app_secret[32];
    uint8_t server_app_secret[32];

    uint8_t rx_buf[TLS13_MAX_RECORD_WIRE + 64u];
    size_t rx_len;
} tls13_conn_t;

typedef struct {
    uint32_t h[8];
    uint64_t total_len;

    uint8_t buffer[64];
    size_t buffer_used;
} sha256_ctx_t;

typedef struct {
    sha256_ctx_t inner;
    sha256_ctx_t outer;
} hmac_sha256_ctx_t;

#define TLS13_TRANSCRIPT_MAX 65536

typedef struct {
    uint8_t data[TLS13_TRANSCRIPT_MAX];
    size_t len;
} tls13_transcript_t;

void tls13_crypto_random(uint8_t *out, size_t len);
bool tls13_crypto_x25519_keypair(uint8_t priv[32], uint8_t pub[32]);
bool tls13_crypto_x25519_shared(uint8_t shared[32], const uint8_t priv[32], const uint8_t peer_pub[32]);

bool tls13_crypto_hkdf_extract(uint16_t cipher_suite,
                               const uint8_t *salt, size_t salt_len,
                               const uint8_t *ikm, size_t ikm_len,
                               uint8_t *out_prk, size_t *out_len);

bool tls13_crypto_hkdf_expand_label(uint16_t cipher_suite,
                                    const uint8_t *secret, size_t secret_len,
                                    const char *label,
                                    const uint8_t *context, size_t context_len,
                                    uint8_t *out, size_t out_len);

bool tls13_crypto_transcript_hash(uint16_t cipher_suite,
                                  const uint8_t *transcript, size_t transcript_len,
                                  uint8_t *out_hash, size_t *out_len);

bool tls13_crypto_aead_encrypt(const tls13_traffic_key_t *tk,
                               uint8_t inner_content_type,
                               const uint8_t *plain, size_t plain_len,
                               const uint8_t *aad, size_t aad_len,
                               uint8_t *out_cipher, size_t *out_cipher_len);

bool tls13_crypto_aead_decrypt(const tls13_traffic_key_t *tk,
                               const uint8_t *cipher, size_t cipher_len,
                               const uint8_t *aad, size_t aad_len,
                               uint8_t *out_plain_and_type, size_t *out_len);

bool tls13_connect(tls13_conn_t *conn, const uint8_t dst_ip[4], const uint8_t dst_mac[6],
                   uint16_t dst_port, const char *sni, uint32_t timeout_ms);
int  tls13_write(tls13_conn_t *conn, const void *data, size_t len);
int  tls13_read(tls13_conn_t *conn, void *buf, size_t cap, uint32_t timeout_ms);
void tls13_close(tls13_conn_t *conn);

#endif