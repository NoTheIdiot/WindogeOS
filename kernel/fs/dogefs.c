#include <string.h>
#include <dogeio.h>
#include <stdint.h>

#define DOGEFS_SECTOR_SIZE       4096
#define DOGEFS_BLOCK_SIZE        4096
#define DOGEFS_SECTORS_PER_BLOCK (DOGEFS_BLOCK_SIZE / DOGEFS_SECTOR_SIZE)
#define DOGEFS_ENTRIES_PER_BLOCK (DOGEFS_BLOCK_SIZE / sizeof(file_entry))       // 64 entries per block
#define DOGEFS_FREE_SLOTS        (DOGEFS_BLOCK_SIZE / sizeof(free_block_entry)) // 256 free ranges per block
#define DOGEFS_MAX_NAME          40

// Enforce on-disk struct sizes at compile time
_Static_assert(sizeof(drive_information) == 64, "drive_information must be 64 bytes");
_Static_assert(sizeof(file_entry)        == 64, "file_entry must be 64 bytes");
_Static_assert(sizeof(free_block_entry)  == 16, "free_block_entry must be 16 bytes");

mount_t root_directory = {0};

static const uint8_t DOGEFS_MAGIC[12] = {
    0x99, 'D', 'O', 'G', 'E', 'F', 'S', ' ', 'H', 'U', 'H', 0
};

static int raw_read_block(uint8_t drive_id, uint64_t part_lba, uint64_t block_num, void *buf) {
    uint64_t start_lba = part_lba + (block_num * DOGEFS_SECTORS_PER_BLOCK);
    uint8_t *dst = (uint8_t *)buf;

    for (uint64_t s = 0; s < DOGEFS_SECTORS_PER_BLOCK; s++) {
        if (disk.read(drive_id, start_lba + s, dst + (s * DOGEFS_SECTOR_SIZE)) < 0) {
            return -1;
        }
    }
    return 0;
}

static int raw_write_block(uint8_t drive_id, uint64_t part_lba, uint64_t block_num, const void *buf) {
    uint64_t start_lba = part_lba + (block_num * DOGEFS_SECTORS_PER_BLOCK);
    const uint8_t *src = (const uint8_t *)buf;

    for (uint64_t s = 0; s < DOGEFS_SECTORS_PER_BLOCK; s++) {
        if (disk.write(drive_id, start_lba + s, src + (s * DOGEFS_SECTOR_SIZE)) < 0) {
            return -1;
        }
    }
    return 0;
}

static int dogefs_read_block(mount_t *mnt, uint64_t block_num, void *buf) {
    if (!mnt || !mnt->mounted || block_num >= mnt->info.total_blocks) return -1;
    return raw_read_block(mnt->drive_id, mnt->lba, block_num, buf);
}

static int dogefs_write_block(mount_t *mnt, uint64_t block_num, const void *buf) {
    if (!mnt || !mnt->mounted || block_num >= mnt->info.total_blocks) return -1;
    return raw_write_block(mnt->drive_id, mnt->lba, block_num, buf);
}

// Zero out blocks before reuse so stale data is not exposed
static int dogefs_zero_blocks(mount_t *mnt, uint64_t start_block, uint64_t count) {
    memset(mnt->scratch, 0, DOGEFS_BLOCK_SIZE);
    for (uint64_t i = 0; i < count; i++) {
        if (dogefs_write_block(mnt, start_block + i, mnt->scratch) < 0) return -1;
    }
    return 0;
}

// Persist updated superblock metadata to block 0
static int dogefs_sync_superblock(mount_t *mnt) {
    memset(mnt->scratch, 0, DOGEFS_BLOCK_SIZE);
    memcpy(mnt->scratch, &mnt->info, sizeof(drive_information));
    return dogefs_write_block(mnt, 0, mnt->scratch);
}

// Initialize a partition with superblock (0), free extent table (1), and root directory (2)
int dogefs_format(uint8_t drive_id, uint64_t part_lba, uint64_t total_blocks, const char *label) {
    if (total_blocks < 4) return -1;

    uint8_t blk[DOGEFS_BLOCK_SIZE];

    memset(blk, 0, DOGEFS_BLOCK_SIZE);
    drive_information *di = (drive_information *)blk;
    memcpy(di->magic, DOGEFS_MAGIC, 12);
    di->block_size          = DOGEFS_BLOCK_SIZE;
    di->total_blocks        = total_blocks;
    di->free_tracking_block = 1;
    di->root_block          = 2;
    di->next_free_block     = 3;
    if (label) {
        strncpy(di->drive_name, label, 15);
        di->drive_name[15] = '\0';
    }
    if (raw_write_block(drive_id, part_lba, 0, blk) < 0) return -1;

    memset(blk, 0, DOGEFS_BLOCK_SIZE);
    free_block_entry *free_list = (free_block_entry *)blk;
    free_list[0].start_block = 3;
    free_list[0].block_count = total_blocks - 3;
    if (raw_write_block(drive_id, part_lba, 1, blk) < 0) return -1;

    memset(blk, 0, DOGEFS_BLOCK_SIZE);
    file_entry *entries = (file_entry *)blk;
    entries[0].type        = DIR_HEADER_ENTRY;
    entries[0].start_block = 0;
    memcpy(entries[0].name, ".", 2);
    return raw_write_block(drive_id, part_lba, 2, blk);
}

int dogefs_mount(mount_t *mnt, uint8_t drive_id, uint64_t part_lba) {
    if (!mnt) return -1;

    if (raw_read_block(drive_id, part_lba, 0, mnt->scratch) < 0) return -1;

    drive_information *di = (drive_information *)mnt->scratch;
    if (memcmp(di->magic, DOGEFS_MAGIC, 12) != 0) return -1;
    if (di->block_size != DOGEFS_BLOCK_SIZE) return -1;
    if (di->total_blocks < 3 || di->root_block == 0 || di->root_block >= di->total_blocks) return -1;
    if (di->free_tracking_block == 0 || di->free_tracking_block >= di->total_blocks) return -1;
    if (di->root_block == di->free_tracking_block) return -1;

    mnt->mounted  = 1;
    mnt->drive_id = drive_id;
    mnt->lba      = part_lba;
    memcpy(&mnt->info, di, sizeof(drive_information));
    mnt->info.drive_name[15] = '\0';
    return 0;
}

// Scan GPT partition entries on drive_id and mount the first valid DOGEFS partition
int dogefs_auto_mount(mount_t *mnt, uint8_t drive_id) {
    if (!mnt) return -1;

    uint8_t sector[DOGEFS_SECTOR_SIZE];
    uint8_t next_sector[DOGEFS_SECTOR_SIZE];
    if (disk.read(drive_id, 1, sector) < 0) return -1;
    if (memcmp(sector, "EFI PART", 8) != 0) return -1;

    uint64_t entries_lba = *(uint64_t *)(sector + 0x48);
    uint32_t num_entries = *(uint32_t *)(sector + 0x50);
    uint32_t entry_size  = *(uint32_t *)(sector + 0x54);

    if (entry_size < 128 || entry_size > DOGEFS_SECTOR_SIZE) return -1;

    uint64_t entries_start_byte = entries_lba * DOGEFS_SECTOR_SIZE;
    uint64_t cached_lba = UINT64_MAX;
    uint32_t max_check = num_entries < 128 ? num_entries : 128;

    for (uint32_t i = 0; i < max_check; i++) {
        uint64_t ent_byte = entries_start_byte + ((uint64_t)i * entry_size);
        uint64_t lba      = ent_byte / DOGEFS_SECTOR_SIZE;
        uint32_t off      = (uint32_t)(ent_byte % DOGEFS_SECTOR_SIZE);

        if (lba != cached_lba) {
            if (disk.read(drive_id, lba, sector) < 0) return -1;
            cached_lba = lba;
        }

        uint8_t raw_first_lba[8];
        if (off + 0x20 + 8 <= DOGEFS_SECTOR_SIZE) {
            memcpy(raw_first_lba, sector + off + 0x20, 8);
        } else {
            if (disk.read(drive_id, lba + 1, next_sector) < 0) return -1;
            for (uint32_t b = 0; b < 8; b++) {
                uint32_t p = off + 0x20 + b;
                raw_first_lba[b] = (p < DOGEFS_SECTOR_SIZE) ? sector[p] : next_sector[p - DOGEFS_SECTOR_SIZE];
            }
        }

        uint64_t first_lba = 0;
        memcpy(&first_lba, raw_first_lba, 8);
        if (first_lba == 0) continue;

        if (dogefs_mount(mnt, drive_id, first_lba) == 0) {
            return 0;
        }
    }
    return -1;
}

// Sort active free ranges by start_block, merge adjacent/overlapping runs, and pack to front
static void dogefs_compact_and_merge_free(free_block_entry *list) {
    for (size_t i = 1; i < DOGEFS_FREE_SLOTS; i++) {
        free_block_entry key = list[i];
        if (key.block_count == 0) continue;

        size_t j = i;
        while (j > 0 && (list[j - 1].block_count == 0 || list[j - 1].start_block > key.start_block)) {
            list[j] = list[j - 1];
            j--;
        }
        list[j] = key;
    }

    size_t write_idx = 0;
    for (size_t i = 0; i < DOGEFS_FREE_SLOTS; i++) {
        if (list[i].block_count == 0) continue;

        if (write_idx > 0) {
            uint64_t prev_end = list[write_idx - 1].start_block + list[write_idx - 1].block_count;
            uint64_t cur_end  = list[i].start_block + list[i].block_count;
            if (prev_end >= list[i].start_block) {
                if (cur_end > prev_end) {
                    list[write_idx - 1].block_count = cur_end - list[write_idx - 1].start_block;
                }
                continue;
            }
        }
        list[write_idx++] = list[i];
    }

    for (size_t i = write_idx; i < DOGEFS_FREE_SLOTS; i++) {
        list[i].start_block = 0;
        list[i].block_count = 0;
    }
}

// Allocate `count` contiguous 4KB blocks using first-fit
static int dogefs_alloc_blocks(mount_t *mnt, uint64_t count, uint64_t *out_start) {
    if (!mnt || !mnt->mounted || count == 0 || !out_start) return -1;

    free_block_entry *list = (free_block_entry *)mnt->scratch;
    if (dogefs_read_block(mnt, mnt->info.free_tracking_block, list) < 0) return -1;

    for (size_t i = 0; i < DOGEFS_FREE_SLOTS; i++) {
        if (list[i].block_count >= count) {
            *out_start = list[i].start_block;
            list[i].start_block += count;
            list[i].block_count -= count;
            if (list[i].block_count == 0) {
                list[i].start_block = 0;
            }
            dogefs_compact_and_merge_free(list);
            mnt->info.next_free_block = (list[0].block_count > 0) ? list[0].start_block : 0;

            if (dogefs_write_block(mnt, mnt->info.free_tracking_block, list) < 0) return -1;
            return dogefs_sync_superblock(mnt);
        }
    }
    return -1;
}

// Allocate `extra_count` blocks immediately starting at `exact_start` for in-place growth
static int dogefs_alloc_at(mount_t *mnt, uint64_t exact_start, uint64_t extra_count) {
    if (!mnt || !mnt->mounted || extra_count == 0) return -1;

    free_block_entry *list = (free_block_entry *)mnt->scratch;
    if (dogefs_read_block(mnt, mnt->info.free_tracking_block, list) < 0) return -1;

    for (size_t i = 0; i < DOGEFS_FREE_SLOTS; i++) {
        if (list[i].start_block == exact_start && list[i].block_count >= extra_count) {
            list[i].start_block += extra_count;
            list[i].block_count -= extra_count;
            if (list[i].block_count == 0) {
                list[i].start_block = 0;
            }
            dogefs_compact_and_merge_free(list);
            mnt->info.next_free_block = (list[0].block_count > 0) ? list[0].start_block : 0;

            if (dogefs_write_block(mnt, mnt->info.free_tracking_block, list) < 0) return -1;
            return dogefs_sync_superblock(mnt);
        }
    }
    return -1;
}

// Return a range of blocks to the free extent table
static int dogefs_free_blocks(mount_t *mnt, uint64_t start_block, uint64_t count) {
    if (!mnt || !mnt->mounted || count == 0) return -1;
    if (start_block < 3 || start_block + count > mnt->info.total_blocks) return -1;

    free_block_entry *list = (free_block_entry *)mnt->scratch;
    if (dogefs_read_block(mnt, mnt->info.free_tracking_block, list) < 0) return -1;

    dogefs_compact_and_merge_free(list);

    int inserted = 0;
    for (size_t i = 0; i < DOGEFS_FREE_SLOTS; i++) {
        if (list[i].block_count == 0) {
            list[i].start_block = start_block;
            list[i].block_count = count;
            inserted = 1;
            break;
        }
    }

    // If all 256 slots are occupied, try coalescing directly with an adjacent range
    if (!inserted) {
        for (size_t i = 0; i < DOGEFS_FREE_SLOTS; i++) {
            if (list[i].start_block + list[i].block_count == start_block) {
                list[i].block_count += count;
                inserted = 1;
                break;
            }
            if (start_block + count == list[i].start_block) {
                list[i].start_block = start_block;
                list[i].block_count += count;
                inserted = 1;
                break;
            }
        }
    }

    if (!inserted) return -1;

    dogefs_compact_and_merge_free(list);
    mnt->info.next_free_block = (list[0].block_count > 0) ? list[0].start_block : 0;

    if (dogefs_write_block(mnt, mnt->info.free_tracking_block, list) < 0) return -1;
    return dogefs_sync_superblock(mnt);
}

// Initialize a fresh directory block with slot 0 as its chain header
static int dogefs_init_dir_block(mount_t *mnt, uint64_t block_num) {
    memset(mnt->scratch, 0, DOGEFS_BLOCK_SIZE);
    file_entry *entries = (file_entry *)mnt->scratch;

    entries[0].type        = DIR_HEADER_ENTRY;
    entries[0].start_block = 0;
    memcpy(entries[0].name, ".", 2);

    return dogefs_write_block(mnt, block_num, entries);
}

// Search a chained directory for `name`
static int dogefs_find_in_dir(
    mount_t *mnt,
    uint64_t dir_head_block,
    const char *name,
    dogefs_file_t *out_file
) {
    if (!mnt || !name || strlen(name) >= DOGEFS_MAX_NAME) return -1;

    file_entry *entries = (file_entry *)mnt->scratch;
    uint64_t cur = dir_head_block;

    while (cur != 0) {
        if (dogefs_read_block(mnt, cur, entries) < 0) return -1;

        for (uint32_t i = 1; i < DOGEFS_ENTRIES_PER_BLOCK; i++) {
            if (entries[i].type == FILE_ENTRY || entries[i].type == FOLDER_ENTRY) {
                if (strcmp(entries[i].name, name) == 0) {
                    if (out_file) {
                        out_file->mnt       = mnt;
                        out_file->dir_block = cur;
                        out_file->dir_slot  = i;
                        out_file->entry     = entries[i];
                    }
                    return 0;
                }
            }
        }
        cur = (entries[0].type == DIR_HEADER_ENTRY) ? entries[0].start_block : 0;
    }
    return -1;
}

// Insert an entry into the first FREE_ENTRY slot, chaining a new directory block if needed
static int dogefs_insert_dir_entry(
    mount_t *mnt,
    uint64_t dir_head_block,
    const file_entry *new_entry,
    dogefs_file_t *out_file
) {
    if (!mnt || !new_entry) return -1;

    file_entry *entries = (file_entry *)mnt->scratch;
    uint64_t cur = dir_head_block;

    while (cur != 0) {
        if (dogefs_read_block(mnt, cur, entries) < 0) return -1;

        for (uint32_t i = 1; i < DOGEFS_ENTRIES_PER_BLOCK; i++) {
            if (entries[i].type == FREE_ENTRY) {
                entries[i] = *new_entry;
                if (dogefs_write_block(mnt, cur, entries) < 0) return -1;
                if (out_file) {
                    out_file->mnt       = mnt;
                    out_file->dir_block = cur;
                    out_file->dir_slot  = i;
                    out_file->entry     = *new_entry;
                }
                return 0;
            }
        }

        uint64_t next = (entries[0].type == DIR_HEADER_ENTRY) ? entries[0].start_block : 0;
        if (next == 0) {
            uint64_t new_dir_blk = 0;
            if (dogefs_alloc_blocks(mnt, 1, &new_dir_blk) < 0) return -1;
            if (dogefs_init_dir_block(mnt, new_dir_blk) < 0) {
                dogefs_free_blocks(mnt, new_dir_blk, 1);
                return -1;
            }
            if (dogefs_read_block(mnt, cur, entries) < 0) return -1;
            entries[0].type        = DIR_HEADER_ENTRY;
            entries[0].start_block = new_dir_blk;
            if (dogefs_write_block(mnt, cur, entries) < 0) return -1;
            next = new_dir_blk;
        }
        cur = next;
    }
    return -1;
}

// Resolve an absolute directory path to its head block
static int dogefs_resolve_dir(mount_t *mnt, const char *path, uint64_t *out_dir_block) {
    if (!mnt || !mnt->mounted || !path || path[0] != '/') return -1;

    uint64_t cur_dir = mnt->info.root_block;
    const char *p = path;
    while (*p == '/') p++;

    while (*p != '\0') {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (len == 0 || len >= DOGEFS_MAX_NAME) return -1;

        char segment[DOGEFS_MAX_NAME];
        memcpy(segment, p, len);
        segment[len] = '\0';

        dogefs_file_t sub;
        if (dogefs_find_in_dir(mnt, cur_dir, segment, &sub) < 0) return -1;
        if (sub.entry.type != FOLDER_ENTRY) return -1;

        cur_dir = sub.entry.start_block;
        p = slash ? slash : (p + len);
        while (*p == '/') p++;
    }

    *out_dir_block = cur_dir;
    return 0;
}

// Split an absolute path into its parent directory block and leaf component name
static int dogefs_resolve_parent(
    mount_t *mnt,
    const char *path,
    uint64_t *out_parent_dir,
    char out_leaf[DOGEFS_MAX_NAME]
) {
    if (!mnt || !mnt->mounted || !path || path[0] != '/') return -1;

    uint64_t cur_dir = mnt->info.root_block;
    const char *p = path;
    while (*p == '/') p++;

    if (*p == '\0') return -1;

    while (1) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (len == 0 || len >= DOGEFS_MAX_NAME) return -1;

        char segment[DOGEFS_MAX_NAME];
        memcpy(segment, p, len);
        segment[len] = '\0';

        const char *next_p = slash;
        while (next_p && *next_p == '/') next_p++;

        if (!next_p || *next_p == '\0') {
            *out_parent_dir = cur_dir;
            memcpy(out_leaf, segment, len + 1);
            return 0;
        }

        dogefs_file_t sub;
        if (dogefs_find_in_dir(mnt, cur_dir, segment, &sub) < 0) return -1;
        if (sub.entry.type != FOLDER_ENTRY) return -1;

        cur_dir = sub.entry.start_block;
        p = next_p;
    }
}

// Persist an updated dogefs_file_t entry back into its directory block
static int dogefs_sync_file_entry(dogefs_file_t *file) {
    if (!file || !file->mnt) return -1;

    uint8_t dir_blk[DOGEFS_BLOCK_SIZE];
    if (dogefs_read_block(file->mnt, file->dir_block, dir_blk) < 0) return -1;

    file_entry *entries = (file_entry *)dir_blk;
    entries[file->dir_slot] = file->entry;
    return dogefs_write_block(file->mnt, file->dir_block, dir_blk);
}

// Create a new directory
int dogefs_mkdir(mount_t *mnt, const char *path) {
    uint64_t parent_dir;
    char name[DOGEFS_MAX_NAME];
    if (dogefs_resolve_parent(mnt, path, &parent_dir, name) < 0) return -1;
    if (dogefs_find_in_dir(mnt, parent_dir, name, NULL) == 0) return -1;

    uint64_t dir_blk = 0;
    if (dogefs_alloc_blocks(mnt, 1, &dir_blk) < 0) return -1;
    if (dogefs_init_dir_block(mnt, dir_blk) < 0) {
        dogefs_free_blocks(mnt, dir_blk, 1);
        return -1;
    }

    file_entry ent;
    memset(&ent, 0, sizeof(ent));
    ent.type        = FOLDER_ENTRY;
    ent.block_count = 1;
    ent.start_block = dir_blk;
    memcpy(ent.name, name, strlen(name) + 1);

    if (dogefs_insert_dir_entry(mnt, parent_dir, &ent, NULL) < 0) {
        dogefs_free_blocks(mnt, dir_blk, 1);
        return -1;
    }
    return 0;
}

// Remove an empty directory and reclaim its chained directory blocks
int dogefs_rmdir(mount_t *mnt, const char *path) {
    dogefs_file_t target;
    uint64_t parent_dir;
    char name[DOGEFS_MAX_NAME];

    if (dogefs_resolve_parent(mnt, path, &parent_dir, name) < 0) return -1;
    if (dogefs_find_in_dir(mnt, parent_dir, name, &target) < 0) return -1;
    if (target.entry.type != FOLDER_ENTRY) return -1;

    file_entry *entries = (file_entry *)mnt->scratch;
    uint64_t cur = target.entry.start_block;
    while (cur != 0) {
        if (dogefs_read_block(mnt, cur, entries) < 0) return -1;
        for (uint32_t i = 1; i < DOGEFS_ENTRIES_PER_BLOCK; i++) {
            if (entries[i].type != FREE_ENTRY) return -1;
        }
        cur = (entries[0].type == DIR_HEADER_ENTRY) ? entries[0].start_block : 0;
    }

    cur = target.entry.start_block;
    while (cur != 0) {
        if (dogefs_read_block(mnt, cur, entries) < 0) return -1;
        uint64_t next = (entries[0].type == DIR_HEADER_ENTRY) ? entries[0].start_block : 0;
        if (dogefs_free_blocks(mnt, cur, 1) < 0) return -1;
        cur = next;
    }

    if (dogefs_read_block(mnt, target.dir_block, entries) < 0) return -1;
    memset(&entries[target.dir_slot], 0, sizeof(file_entry));
    return dogefs_write_block(mnt, target.dir_block, entries);
}

// Iterate directory entries (pass *cursor = 0 initially; returns 0 per entry, 1 at end, -1 on error)
int dogefs_readdir(mount_t *mnt, const char *path, uint32_t *cursor, file_entry *out_entry) {
    if (!mnt || !cursor || !out_entry) return -1;

    uint64_t dir_blk = 0;
    if (dogefs_resolve_dir(mnt, path, &dir_blk) < 0) return -1;

    uint32_t target_blk_idx = *cursor / (DOGEFS_ENTRIES_PER_BLOCK - 1);
    uint32_t slot           = (*cursor % (DOGEFS_ENTRIES_PER_BLOCK - 1)) + 1;

    file_entry *entries = (file_entry *)mnt->scratch;
    for (uint32_t b = 0; b < target_blk_idx && dir_blk != 0; b++) {
        if (dogefs_read_block(mnt, dir_blk, entries) < 0) return -1;
        dir_blk = (entries[0].type == DIR_HEADER_ENTRY) ? entries[0].start_block : 0;
    }

    while (dir_blk != 0) {
        if (dogefs_read_block(mnt, dir_blk, entries) < 0) return -1;
        for (; slot < DOGEFS_ENTRIES_PER_BLOCK; slot++, (*cursor)++) {
            if (entries[slot].type == FILE_ENTRY || entries[slot].type == FOLDER_ENTRY) {
                *out_entry = entries[slot];
                (*cursor)++;
                return 0;
            }
        }
        dir_blk = (entries[0].type == DIR_HEADER_ENTRY) ? entries[0].start_block : 0;
        slot = 1;
    }
    return 1;
}

// Read up to `len` bytes from `file` starting at `offset`
int64_t dogefs_read(dogefs_file_t *file, uint64_t offset, void *buf, uint64_t len) {
    if (!file || !file->mnt || file->entry.type != FILE_ENTRY) return -1;
    if (offset >= file->entry.size || len == 0) return 0;

    if (offset + len > file->entry.size) {
        len = file->entry.size - offset;
    }

    uint8_t *dst = (uint8_t *)buf;
    uint64_t total_read = 0;

    while (total_read < len) {
        uint64_t pos        = offset + total_read;
        uint64_t blk_offset = pos / DOGEFS_BLOCK_SIZE;
        uint64_t in_blk_off = pos % DOGEFS_BLOCK_SIZE;
        uint64_t chunk      = DOGEFS_BLOCK_SIZE - in_blk_off;
        if (chunk > len - total_read) chunk = len - total_read;

        if (blk_offset >= file->entry.block_count) break;
        if (dogefs_read_block(file->mnt, file->entry.start_block + blk_offset, file->mnt->scratch) < 0) {
            return -1;
        }

        memcpy(dst + total_read, file->mnt->scratch + in_blk_off, chunk);
        total_read += chunk;
    }
    return (int64_t)total_read;
}

// Write `len` bytes at `offset`, extending in-place when possible or relocating to a larger contiguous run
int64_t dogefs_write(dogefs_file_t *file, uint64_t offset, const void *buf, uint64_t len) {
    if (!file || !file->mnt || file->entry.type != FILE_ENTRY) return -1;
    if (len == 0) return 0;
    if (offset > UINT64_MAX - len) return -1;

    uint64_t end_pos     = offset + len;
    uint64_t needed_blks = (end_pos + DOGEFS_BLOCK_SIZE - 1) / DOGEFS_BLOCK_SIZE;
    if (needed_blks > UINT32_MAX) return -1;

    if (needed_blks > file->entry.block_count) {
        uint64_t extra = needed_blks - file->entry.block_count;

        if (file->entry.block_count > 0 &&
            dogefs_alloc_at(file->mnt, file->entry.start_block + file->entry.block_count, extra) == 0) {
            if (dogefs_zero_blocks(file->mnt, file->entry.start_block + file->entry.block_count, extra) < 0) {
                return -1;
            }
            file->entry.block_count = (uint32_t)needed_blks;
        } else {
            uint64_t new_start = 0;
            if (dogefs_alloc_blocks(file->mnt, needed_blks, &new_start) < 0) return -1;
            if (dogefs_zero_blocks(file->mnt, new_start, needed_blks) < 0) {
                dogefs_free_blocks(file->mnt, new_start, needed_blks);
                return -1;
            }

            uint8_t old_blk[DOGEFS_BLOCK_SIZE];
            for (uint64_t i = 0; i < file->entry.block_count; i++) {
                if (dogefs_read_block(file->mnt, file->entry.start_block + i, old_blk) < 0 ||
                    dogefs_write_block(file->mnt, new_start + i, old_blk) < 0) {
                    dogefs_free_blocks(file->mnt, new_start, needed_blks);
                    return -1;
                }
            }

            uint64_t old_start = file->entry.start_block;
            uint32_t old_count = file->entry.block_count;
            file->entry.start_block = new_start;
            file->entry.block_count = (uint32_t)needed_blks;

            if (old_count > 0 && dogefs_free_blocks(file->mnt, old_start, old_count) < 0) {
                return -1;
            }
        }
    }

    const uint8_t *src = (const uint8_t *)buf;
    uint64_t total_written = 0;

    while (total_written < len) {
        uint64_t pos        = offset + total_written;
        uint64_t blk_offset = pos / DOGEFS_BLOCK_SIZE;
        uint64_t in_blk_off = pos % DOGEFS_BLOCK_SIZE;
        uint64_t chunk      = DOGEFS_BLOCK_SIZE - in_blk_off;
        if (chunk > len - total_written) chunk = len - total_written;

        // Preserve untouched bytes on partial block writes
        if (in_blk_off != 0 || chunk < DOGEFS_BLOCK_SIZE) {
            if (dogefs_read_block(file->mnt, file->entry.start_block + blk_offset, file->mnt->scratch) < 0) {
                return -1;
            }
        }

        memcpy(file->mnt->scratch + in_blk_off, src + total_written, chunk);
        if (dogefs_write_block(file->mnt, file->entry.start_block + blk_offset, file->mnt->scratch) < 0) {
            return -1;
        }
        total_written += chunk;
    }

    if (end_pos > file->entry.size) {
        file->entry.size = end_pos;
    }

    if (dogefs_sync_file_entry(file) < 0) return -1;

    return (int64_t)total_written;
}

// Read up to `len` bytes from `path` starting at `offset` without a separate open call
int64_t dogefs_read_path(mount_t *mnt, const char *path, uint64_t offset, void *buf, uint64_t len) {
    if (!mnt || !mnt->mounted || !path || !buf) return -1;

    uint64_t parent_dir;
    char name[DOGEFS_MAX_NAME];
    if (dogefs_resolve_parent(mnt, path, &parent_dir, name) < 0) return -1;

    dogefs_file_t file;
    if (dogefs_find_in_dir(mnt, parent_dir, name, &file) < 0) return -1;
    return dogefs_read(&file, offset, buf, len);
}

// Write `len` bytes to `path` at `offset` directly, creating the file if missing
int64_t dogefs_write_path(mount_t *mnt, const char *path, uint64_t offset, const void *buf, uint64_t len) {
    if (!mnt || !mnt->mounted || !path || !buf) return -1;

    uint64_t parent_dir;
    char name[DOGEFS_MAX_NAME];
    if (dogefs_resolve_parent(mnt, path, &parent_dir, name) < 0) return -1;

    dogefs_file_t file;
    if (dogefs_find_in_dir(mnt, parent_dir, name, &file) < 0) {
        file_entry ent;
        memset(&ent, 0, sizeof(ent));
        ent.type = FILE_ENTRY;
        memcpy(ent.name, name, strlen(name) + 1);
        if (dogefs_insert_dir_entry(mnt, parent_dir, &ent, &file) < 0) return -1;
    } else if (file.entry.type != FILE_ENTRY) {
        return -1;
    }

    return dogefs_write(&file, offset, buf, len);
}

// Delete a file, free its blocks, and clear its directory entry
int dogefs_unlink(mount_t *mnt, const char *path) {
    dogefs_file_t target;
    uint64_t parent_dir;
    char name[DOGEFS_MAX_NAME];

    if (dogefs_resolve_parent(mnt, path, &parent_dir, name) < 0) return -1;
    if (dogefs_find_in_dir(mnt, parent_dir, name, &target) < 0) return -1;
    if (target.entry.type != FILE_ENTRY) return -1;

    if (target.entry.block_count > 0) {
        if (dogefs_free_blocks(mnt, target.entry.start_block, target.entry.block_count) < 0) {
            return -1;
        }
    }

    file_entry *dir_entries = (file_entry *)mnt->scratch;
    if (dogefs_read_block(mnt, target.dir_block, dir_entries) < 0) return -1;
    memset(&dir_entries[target.dir_slot], 0, sizeof(file_entry));
    return dogefs_write_block(mnt, target.dir_block, dir_entries);
}

const dogefs_vtable_t dogefs = {
    .name       = "dogefs",
    .mount      = dogefs_mount,
    .auto_mount = dogefs_auto_mount,
    .read       = dogefs_read,
    .write      = dogefs_write,
    .mkdir      = dogefs_mkdir,
    .unlink     = dogefs_unlink,
};
