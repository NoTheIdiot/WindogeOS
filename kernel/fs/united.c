#include <dogeio.h>
#include <bool.h>
#include <stddef.h>

typedef enum {
    DISK_BACKEND_NONE = 0,
    DISK_BACKEND_NVME,
    DISK_BACKEND_SATA
} disk_backend_t;

static disk_backend_t g_boot_backend = DISK_BACKEND_NONE;

static disk_backend_t resolve_boot_backend(uint8_t drive)
{
    if (g_boot_backend != DISK_BACKEND_NONE) {
        return g_boot_backend;
    }

    if (nvme.get_block_dev && nvme.get_block_dev((int)drive, 0u) != NULL) {
        g_boot_backend = DISK_BACKEND_NVME;
        return g_boot_backend;
    }

    uint8_t probe[512];
    if (sata_read(drive, 0, probe) == 0) {
        g_boot_backend = DISK_BACKEND_SATA;
        return g_boot_backend;
    }

    return DISK_BACKEND_NONE;
}

static int disk_read_impl(uint8_t drive, uint64_t lba, uint8_t *buffer)
{
    if (!buffer) {
        return -1;
    }

    switch (resolve_boot_backend(drive)) {
        case DISK_BACKEND_NVME:
            return nvme.read ? nvme.read(drive, lba, buffer) : -1;
        case DISK_BACKEND_SATA:
            return sata_read(drive, lba, buffer);
        case DISK_BACKEND_NONE:
        default:
            return -1;
    }
}

static int disk_write_impl(uint8_t drive, uint64_t lba, const uint8_t *buffer)
{
    if (!buffer) {
        return -1;
    }

    switch (resolve_boot_backend(drive)) {
        case DISK_BACKEND_NVME:
            return nvme.write ? nvme.write(drive, lba, buffer) : -1;
        case DISK_BACKEND_SATA:
            return sata_write(drive, lba, buffer);
        case DISK_BACKEND_NONE:
        default:
            return -1;
    }
}

const disk_vtable_t disk = {
    .read  = disk_read_impl,
    .write = disk_write_impl
};