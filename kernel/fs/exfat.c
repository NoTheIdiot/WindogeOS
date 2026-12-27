#include <stdint.h>
#include <stddef.h>
#include <bool.h>
#include <dogeio.h>
#include <string.h>

#define EXFAT_MAX_SECTOR        4096u
#define EXFAT_MAX_NAME          255u
#define EXFAT_MAX_PATH          512u
#define EXFAT_MAX_ENTRIES       19u
#define EXFAT_ENTRY_SIZE        32u
#define EXFAT_MAX_NAME_ENTRIES  17u
#define EXFAT_MAX_SET_ENTRIES   (2u + EXFAT_MAX_NAME_ENTRIES)

#define EXFAT_ATTR_DIRECTORY    0x0010u
#define EXFAT_STREAM_NO_FAT     0x02u

static uint16_t exfat_read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t exfat_read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t exfat_read_u64_le(const uint8_t *p) {
    return (uint64_t)exfat_read_u32_le(p) |
           ((uint64_t)exfat_read_u32_le(p + 4) << 32);
}

static void exfat_write_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void exfat_write_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void exfat_write_u64_le(uint8_t *p, uint64_t v) {
    exfat_write_u32_le(p, (uint32_t)v);
    exfat_write_u32_le(p + 4, (uint32_t)(v >> 32));
}

static const char *exfat_find_last_slash(const char *s) {
    const char *last = NULL;
    for (; *s; s++) {
        if (*s == '/') last = s;
    }
    return last;
}

static bool exfat_valid_cluster(const exfat_vol *vol, uint32_t cluster) {
    return vol &&
           cluster >= 2 &&
           (uint64_t)cluster < (uint64_t)vol->boot.cluster_count + 2;
}

static uint64_t exfat_cluster_lba(const exfat_vol *vol, uint32_t cluster) {
    return vol->starting_lba +
           vol->boot.heap_offset +
           ((uint64_t)(cluster - 2) * vol->sectors_per_cluster);
}

static uint64_t exfat_fat_lba(const exfat_vol *vol, uint32_t sector) {
    uint32_t active = 0;

    if (vol->boot.fats == 2) {
        active = vol->boot.flags & 1;
    }

    return vol->starting_lba +
           vol->boot.fat_offset +
           ((uint64_t)active * vol->boot.fat_length) +
           sector;
}

static int exfat_read_sector(const exfat_vol *vol, uint64_t lba, void *buffer) {
    if (!vol || !buffer) return -1;

    return disk.read(vol->drive, lba, buffer);
}

static int exfat_write_sector(const exfat_vol *vol, uint64_t lba, const void *buffer) {
    if (!vol || !buffer) return -1;

    return disk.write(vol->drive, lba, (uint8_t *)buffer);
}

static int exfat_zero_cluster(const exfat_vol *vol, uint32_t cluster) {
    if (!exfat_valid_cluster(vol, cluster) || !vol->bytes_per_sector ||
        vol->bytes_per_sector > EXFAT_MAX_SECTOR) {
        return -1;
    }

    uint8_t zero[EXFAT_MAX_SECTOR];
    memset(zero, 0, vol->bytes_per_sector);
    uint64_t lba = exfat_cluster_lba(vol, cluster);

    for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
        if (exfat_write_sector(vol, lba + s, zero) != 0) return -2;
    }

    return 0;
}

static int exfat_fat_get(const exfat_vol *vol, uint32_t cluster, uint32_t *value) {
    if (!exfat_valid_cluster(vol, cluster) || !value) return -1;

    uint32_t entries_per_sector = vol->bytes_per_sector / 4;
    uint32_t sector = cluster / entries_per_sector;
    uint32_t index = cluster % entries_per_sector;

    if (sector >= vol->boot.fat_length) return -1;

    uint8_t buffer[EXFAT_MAX_SECTOR];

    if (exfat_read_sector(vol, exfat_fat_lba(vol, sector), buffer) != 0) {
        return -2;
    }

    uint32_t offset = index * 4;
    *value = exfat_read_u32_le(buffer + offset);

    return 0;
}

static int exfat_fat_set(const exfat_vol *vol, uint32_t cluster, uint32_t value) {
    if (!exfat_valid_cluster(vol, cluster)) return -1;

    uint32_t entries_per_sector = vol->bytes_per_sector / 4;
    uint32_t sector = cluster / entries_per_sector;
    uint32_t index = cluster % entries_per_sector;

    if (sector >= vol->boot.fat_length) return -1;

    uint8_t buffer[EXFAT_MAX_SECTOR];
    uint64_t lba = exfat_fat_lba(vol, sector);

    if (exfat_read_sector(vol, lba, buffer) != 0) {
        return -2;
    }

    uint32_t offset = index * 4;
    exfat_write_u32_le(buffer + offset, value);

    if (exfat_write_sector(vol, lba, buffer) != 0) {
        return -3;
    }

    return 0;
}

static int exfat_next_cluster(const exfat_vol *vol, uint32_t cluster, uint32_t *next) {
    uint32_t value;

    if (exfat_fat_get(vol, cluster, &value) != 0) {
        return -1;
    }

    if (value >= EXFAT_FAT_MEDIA_TYPE) {
        *next = EXFAT_FAT_END_OF_CHAIN;
        return 0;
    }

    if (!exfat_valid_cluster(vol, value)) {
        return -2;
    }

    *next = value;
    return 0;
}

static int exfat_bitmap_location(const exfat_vol *vol, uint32_t cluster, uint64_t *lba,
                                 uint32_t *byte_offset, uint8_t *mask) {
    if (!exfat_valid_cluster(vol, cluster)) return -1;
    if (!vol->bitmap_first_cluster || !vol->bytes_per_sector || !vol->bytes_per_cluster) return -1;

    uint64_t bit = (uint64_t)cluster - 2;
    uint64_t byte = bit / 8;

    if (byte >= vol->bitmap_size) return -1;

    uint64_t cluster_index = byte / vol->bytes_per_cluster;
    uint64_t byte_in_cluster = byte % vol->bytes_per_cluster;
    uint32_t current = vol->bitmap_first_cluster;

    if (!exfat_valid_cluster(vol, current)) return -1;
    if (cluster_index >= vol->boot.cluster_count) return -1;

    for (uint64_t i = 0; i < cluster_index; i++) {
        uint32_t next;

        if (exfat_next_cluster(vol, current, &next) != 0) return -2;
        if (!exfat_valid_cluster(vol, next)) return -2;

        current = next;
    }

    *lba = exfat_cluster_lba(vol, current) + byte_in_cluster / vol->bytes_per_sector;
    *byte_offset = (uint32_t)(byte_in_cluster % vol->bytes_per_sector);
    *mask = (uint8_t)(1u << (bit % 8));

    return 0;
}

static int exfat_bitmap_get(const exfat_vol *vol, uint32_t cluster, bool *allocated) {
    if (!allocated) return -1;

    uint64_t lba;
    uint32_t offset;
    uint8_t mask;

    int rc = exfat_bitmap_location(vol, cluster, &lba, &offset, &mask);
    if (rc != 0) return rc;

    uint8_t buffer[EXFAT_MAX_SECTOR];

    if (exfat_read_sector(vol, lba, buffer) != 0) return -2;

    *allocated = (buffer[offset] & mask) != 0;
    return 0;
}

static int exfat_bitmap_set(const exfat_vol *vol, uint32_t cluster, bool allocated) {
    uint64_t lba;
    uint32_t offset;
    uint8_t mask;

    int rc = exfat_bitmap_location(vol, cluster, &lba, &offset, &mask);
    if (rc != 0) return rc;

    uint8_t buffer[EXFAT_MAX_SECTOR];

    if (exfat_read_sector(vol, lba, buffer) != 0) return -2;

    if (allocated) {
        buffer[offset] |= mask;
    } else {
        buffer[offset] &= (uint8_t)~mask;
    }

    if (exfat_write_sector(vol, lba, buffer) != 0) return -3;

    return 0;
}

static int exfat_free_clusters(exfat_vol *vol, uint32_t first_cluster,
                               uint64_t data_length, bool no_fat_chain) {
    if (!vol) return -1;
    if (data_length == 0) return 0;
    if (!exfat_valid_cluster(vol, first_cluster) || !vol->bytes_per_cluster) return -1;

    uint64_t count = data_length / vol->bytes_per_cluster;
    if (data_length % vol->bytes_per_cluster) count++;

    if (count > vol->boot.cluster_count) return -1;

    uint32_t current = first_cluster;

    for (uint64_t i = 0; i < count; i++) {
        if (!exfat_valid_cluster(vol, current)) return -2;

        uint32_t next = EXFAT_FAT_END_OF_CHAIN;

        if (!no_fat_chain && i + 1 < count) {
            if (exfat_next_cluster(vol, current, &next) != 0) return -3;
            if (!exfat_valid_cluster(vol, next)) return -3;
        }

        if (exfat_fat_set(vol, current, EXFAT_FAT_FREE) != 0) return -4;
        if (exfat_bitmap_set(vol, current, false) != 0) return -5;

        if (no_fat_chain) {
            if (i + 1 < count) {
                if ((uint64_t)current + 1 >= (uint64_t)vol->boot.cluster_count + 2) return -2;
                current++;
            }
        } else {
            current = next;
        }
    }

    return 0;
}

static int exfat_alloc_clusters(exfat_vol *vol, uint32_t count,
                                uint32_t *first_cluster, bool *out_contiguous) {
    if (!vol || !first_cluster || count == 0 || count > vol->boot.cluster_count) return -1;

    *first_cluster = 0;
    if (out_contiguous) *out_contiguous = false;

    uint32_t run_start = 0;
    uint32_t run_length = 0;

    for (uint64_t c = 2; c < (uint64_t)vol->boot.cluster_count + 2; c++) {
        bool allocated;

        if (exfat_bitmap_get(vol, (uint32_t)c, &allocated) != 0) return -2;

        if (allocated) {
            run_length = 0;
            continue;
        }

        if (run_length == 0) run_start = (uint32_t)c;
        run_length++;

        if (run_length == count) break;
    }

    if (run_length == count) {
        uint32_t marked = 0;
        for (uint32_t i = 0; i < count; i++) {
            if (exfat_bitmap_set(vol, run_start + i, true) != 0) {
                for (uint32_t j = 0; j < marked; j++) {
                    exfat_bitmap_set(vol, run_start + j, false);
                }
                return -4;
            }
            marked++;
        }

        for (uint32_t i = 0; i < count; i++) {
            uint32_t next = (i + 1 < count) ? (run_start + i + 1) : EXFAT_FAT_END_OF_CHAIN;
            if (exfat_fat_set(vol, run_start + i, next) != 0) {
                for (uint32_t j = 0; j < count; j++) {
                    exfat_fat_set(vol, run_start + j, EXFAT_FAT_FREE);
                    exfat_bitmap_set(vol, run_start + j, false);
                }
                return -5;
            }
        }

        *first_cluster = run_start;
        if (out_contiguous) *out_contiguous = true;
        return 0;
    }

    uint32_t head = 0;
    uint32_t prev = 0;
    uint32_t found = 0;

    for (uint64_t c = 2; c < (uint64_t)vol->boot.cluster_count + 2 && found < count; c++) {
        bool allocated;
        if (exfat_bitmap_get(vol, (uint32_t)c, &allocated) != 0) {
            if (head >= 2) {
                exfat_free_clusters(vol, head, (uint64_t)found * vol->bytes_per_cluster, false);
            }
            return -2;
        }
        if (allocated) continue;

        uint32_t cur = (uint32_t)c;
        if (exfat_bitmap_set(vol, cur, true) != 0) {
            if (head >= 2) {
                exfat_free_clusters(vol, head, (uint64_t)found * vol->bytes_per_cluster, false);
            }
            return -4;
        }

        if (found == 0) {
            head = cur;
        } else {
            if (exfat_fat_set(vol, prev, cur) != 0) {
                exfat_bitmap_set(vol, cur, false);
                exfat_free_clusters(vol, head, (uint64_t)found * vol->bytes_per_cluster, false);
                return -5;
            }
        }

        prev = cur;
        found++;
    }

    if (found != count) {
        if (head >= 2) {
            exfat_free_clusters(vol, head, (uint64_t)found * vol->bytes_per_cluster, false);
        }
        return -3;
    }

    if (exfat_fat_set(vol, prev, EXFAT_FAT_END_OF_CHAIN) != 0) {
        exfat_free_clusters(vol, head, (uint64_t)found * vol->bytes_per_cluster, false);
        return -5;
    }

    *first_cluster = head;
    if (out_contiguous) *out_contiguous = false;
    return 0;
}

static int exfat_chain_cluster(const exfat_vol *vol, uint32_t first,
                               uint64_t data_length, bool no_fat_chain,
                               uint64_t index, uint32_t *out) {
    if (!vol || !out || !vol->bytes_per_cluster) return -1;
    if (!exfat_valid_cluster(vol, first)) return -1;

    uint64_t count = data_length / vol->bytes_per_cluster;
    if (data_length % vol->bytes_per_cluster) count++;

    if (index >= count || count > vol->boot.cluster_count) return -1;

    if (no_fat_chain) {
        uint64_t cluster = (uint64_t)first + index;

        if (cluster >= (uint64_t)vol->boot.cluster_count + 2) return -2;

        *out = (uint32_t)cluster;
        return 0;
    }

    uint32_t current = first;

    for (uint64_t i = 0; i < index; i++) {
        uint32_t next;

        if (exfat_next_cluster(vol, current, &next) != 0) return -2;
        if (!exfat_valid_cluster(vol, next)) return -2;

        current = next;
    }

    *out = current;
    return 0;
}

static int exfat_chain_read(const exfat_vol *vol, uint32_t first,
                            uint64_t data_length, bool no_fat_chain,
                            uint64_t offset, void *buffer, size_t count) {
    if (!vol || (!buffer && count)) return -1;
    if (count == 0) return 0;
    if (offset >= data_length) return 0;
    if (!vol->bytes_per_sector || vol->bytes_per_sector > EXFAT_MAX_SECTOR) return -1;

    uint64_t available = data_length - offset;
    if ((uint64_t)count > available) count = (size_t)available;

    uint8_t sector[EXFAT_MAX_SECTOR];
    uint8_t *dst = (uint8_t *)buffer;
    size_t transferred = 0;

    while (transferred < count) {
        uint64_t cluster_index = offset / vol->bytes_per_cluster;
        uint32_t cluster;

        if (exfat_chain_cluster(vol, first, data_length, no_fat_chain,
                                cluster_index, &cluster) != 0) {
            return -2;
        }

        uint64_t within_cluster = offset % vol->bytes_per_cluster;
        uint32_t sector_index = (uint32_t)(within_cluster / vol->bytes_per_sector);
        uint32_t sector_offset = (uint32_t)(within_cluster % vol->bytes_per_sector);

        uint64_t lba = exfat_cluster_lba(vol, cluster) + sector_index;

        if (exfat_read_sector(vol, lba, sector) != 0) return -3;

        size_t chunk = vol->bytes_per_sector - sector_offset;
        if (chunk > count - transferred) chunk = count - transferred;

        memcpy(dst + transferred, sector + sector_offset, chunk);

        transferred += chunk;
        offset += chunk;
    }

    return (int)transferred;
}

static int exfat_chain_write(const exfat_vol *vol, uint32_t first,
                             uint64_t data_length, bool no_fat_chain,
                             uint64_t offset, const void *buffer, size_t count) {
    if (!vol || (!buffer && count)) return -1;
    if (count == 0) return 0;
    if (offset > data_length) return -1;
    if ((uint64_t)count > data_length - offset) return -1;
    if (!vol->bytes_per_sector || vol->bytes_per_sector > EXFAT_MAX_SECTOR) return -1;

    uint8_t sector[EXFAT_MAX_SECTOR];
    const uint8_t *src = (const uint8_t *)buffer;
    size_t transferred = 0;

    while (transferred < count) {
        uint64_t cluster_index = offset / vol->bytes_per_cluster;
        uint32_t cluster;

        if (exfat_chain_cluster(vol, first, data_length, no_fat_chain,
                                cluster_index, &cluster) != 0) {
            return -2;
        }

        uint64_t within_cluster = offset % vol->bytes_per_cluster;
        uint32_t sector_index = (uint32_t)(within_cluster / vol->bytes_per_sector);
        uint32_t sector_offset = (uint32_t)(within_cluster % vol->bytes_per_sector);

        uint64_t lba = exfat_cluster_lba(vol, cluster) + sector_index;

        size_t chunk = vol->bytes_per_sector - sector_offset;
        if (chunk > count - transferred) chunk = count - transferred;

        if (sector_offset != 0 || chunk != vol->bytes_per_sector) {
            if (exfat_read_sector(vol, lba, sector) != 0) return -3;
        }

        memcpy(sector + sector_offset, src + transferred, chunk);

        if (exfat_write_sector(vol, lba, sector) != 0) return -4;

        transferred += chunk;
        offset += chunk;
    }

    return (int)transferred;
}

typedef struct {
    uint32_t first_cluster;
    uint64_t data_length;
    uint64_t valid_data_length;
    uint16_t attr;
    bool     is_dir;
    bool     no_fat_chain;
    uint32_t dir_first_cluster;
    uint64_t dir_data_length;
    bool     dir_no_fat_chain;
    uint32_t entry_offset;
    uint32_t entry_count;
} exfat_node_t;

typedef struct {
    file   *entries;
    size_t  max_entries;
    size_t  count;
    int     status;
} exfat_list_ctx_t;

typedef int (*exfat_readdir_cb)(const file *ent, void *ctx);

static uint32_t  g_exfat_root_cluster;
static uint64_t  g_exfat_root_len;
static bool      g_exfat_root_no_fat;
static char      g_exfat_cwd[EXFAT_MAX_PATH] = "/";

static void exfat_resolve_path(const exfat_vol *vol, const char *path,
                               char *out, size_t out_sz) {
    (void)vol;
    if (!path || path[0] == '\0') {
        size_t len = strlen(g_exfat_cwd);
        if (len >= out_sz) len = out_sz - 1;
        memcpy(out, g_exfat_cwd, len);
        out[len] = '\0';
        return;
    }

    char combined[EXFAT_MAX_PATH * 2];
    size_t cpos = 0;

    if (path[0] == '/') {
        size_t plen = strlen(path);
        if (plen >= sizeof(combined)) plen = sizeof(combined) - 1;
        memcpy(combined, path, plen);
        combined[plen] = '\0';
    } else {
        size_t dlen = strlen(g_exfat_cwd);
        size_t plen = strlen(path);
        if (dlen >= sizeof(combined)) dlen = sizeof(combined) - 1;
        memcpy(combined, g_exfat_cwd, dlen);
        cpos = dlen;
        if (cpos == 0 || combined[cpos - 1] != '/') {
            if (cpos + 1 < sizeof(combined)) combined[cpos++] = '/';
        }
        if (cpos + plen >= sizeof(combined)) plen = sizeof(combined) - 1 - cpos;
        memcpy(combined + cpos, path, plen);
        cpos += plen;
        combined[cpos] = '\0';
    }

    char *tokens[128];
    size_t depth = 0;

    char *p = combined;
    while (*p != '\0') {
        while (*p == '/') p++;
        if (*p == '\0') break;
        char *start = p;
        while (*p != '\0' && *p != '/') p++;
        if (*p != '\0') {
            *p = '\0';
            p++;
        }

        if (strcmp(start, ".") == 0) {
            continue;
        } else if (strcmp(start, "..") == 0) {
            if (depth > 0) depth--;
        } else if (depth < 128) {
            tokens[depth++] = start;
        }
    }

    if (depth == 0) {
        out[0] = '/';
        out[1] = '\0';
        return;
    }

    size_t pos = 0;
    for (size_t i = 0; i < depth && pos + 1 < out_sz; i++) {
        out[pos++] = '/';
        size_t tlen = strlen(tokens[i]);
        if (pos + tlen >= out_sz) tlen = out_sz - 1 - pos;
        memcpy(out + pos, tokens[i], tlen);
        pos += tlen;
    }
    out[pos] = '\0';
}

static uint16_t exfat_fold_char(const exfat_vol *vol, uint16_t ch) {
    if (vol && vol->upcase_table[ch] != 0) {
        return vol->upcase_table[ch];
    }
    if (ch >= 'a' && ch <= 'z') {
        return (uint16_t)(ch - ('a' - 'A'));
    }
    return ch;
}

static uint16_t exfat_checksum_entries(const dir_slot *slots, uint32_t count) {
    const uint8_t *entries = (const uint8_t *)slots;
    uint32_t total_bytes = count * EXFAT_ENTRY_SIZE;
    uint16_t sum = 0;

    for (uint32_t i = 0; i < total_bytes; i++) {
        if (i == 2 || i == 3) continue;
        sum = (uint16_t)(((sum & 1u) ? 0x8000u : 0u) + (sum >> 1u) + entries[i]);
    }

    return sum;
}

static uint16_t exfat_name_hash(const exfat_vol *vol, const uint16_t *name_u16, uint8_t name_len) {
    uint16_t hash = 0;

    for (uint8_t i = 0; i < name_len; i++) {
        uint16_t ch = exfat_fold_char(vol, name_u16[i]);
        hash = (uint16_t)(((hash & 1u) ? 0x8000u : 0u) + (hash >> 1u) + (uint8_t)(ch & 0xFFu));
        hash = (uint16_t)(((hash & 1u) ? 0x8000u : 0u) + (hash >> 1u) + (uint8_t)(ch >> 8u));
    }

    return hash;
}

static bool exfat_ascii_eq_ci(const exfat_vol *vol, const uint16_t *u16,
                              uint8_t len, const char *name) {
    size_t nlen = strlen(name);
    if (nlen != len || nlen > EXFAT_MAX_NAME) return false;

    for (size_t i = 0; i < nlen; i++) {
        uint16_t c1 = exfat_fold_char(vol, u16[i]);
        uint16_t c2 = exfat_fold_char(vol, (uint8_t)name[i]);
        if (c1 != c2) return false;
    }

    return true;
}

static void exfat_u16_to_ascii(const uint16_t *u16, uint8_t len, char *out) {
    uint8_t n = (len > EXFAT_MAX_NAME) ? (uint8_t)EXFAT_MAX_NAME : len;
    for (uint8_t i = 0; i < n; i++) {
        out[i] = (u16[i] < 0x80u) ? (char)u16[i] : '?';
    }
    out[n] = '\0';
}

static void exfat_cursor_init(dir_cursor *cur, const exfat_vol *vol,
                              uint32_t first_cluster, uint64_t data_length,
                              bool no_fat_chain) {
    memset(cur, 0, sizeof(*cur));
    cur->vol = vol;
    cur->curr_cluster = first_cluster;
    cur->curr_sector = 0;
    cur->slot_in_sector = 0;
    cur->no_fat_chain = no_fat_chain;
    cur->sector_loaded = false;
    (void)data_length;
}

static int exfat_cursor_read_slot(dir_cursor *cur, uint64_t dir_len,
                                  uint32_t byte_offset, dir_slot *out_slot) {
    if (!cur || !cur->vol || !out_slot) return -1;
    if ((uint64_t)byte_offset + EXFAT_ENTRY_SIZE > dir_len) return 0;

    uint64_t cluster_idx = byte_offset / cur->vol->bytes_per_cluster;
    uint64_t within_cluster = byte_offset % cur->vol->bytes_per_cluster;
    uint32_t sector_idx = (uint32_t)(within_cluster / cur->vol->bytes_per_sector);
    size_t slot_idx = (size_t)((within_cluster % cur->vol->bytes_per_sector) / EXFAT_ENTRY_SIZE);

    uint32_t cluster = 0;
    if (exfat_chain_cluster(cur->vol, cur->curr_cluster, dir_len,
                            cur->no_fat_chain, cluster_idx, &cluster) != 0) {
        return -2;
    }

    if (!cur->sector_loaded || cur->curr_sector != sector_idx ||
        cur->slot_in_sector != slot_idx) {
        uint64_t lba = exfat_cluster_lba(cur->vol, cluster) + sector_idx;
        if (exfat_read_sector(cur->vol, lba, cur->sec_buf) != 0) return -3;
        cur->curr_sector = sector_idx;
        cur->slot_in_sector = slot_idx;
        cur->sector_loaded = true;
    }

    memcpy(out_slot, cur->sec_buf + slot_idx * EXFAT_ENTRY_SIZE, EXFAT_ENTRY_SIZE);
    return 1;
}

static int exfat_scan_dir(const exfat_vol *vol,
                          uint32_t dir_cluster, uint64_t dir_len, bool dir_no_fat,
                          const char *target_name,
                          exfat_node_t *out_node,
                          exfat_readdir_cb cb, void *cb_ctx) {
    dir_cursor cur;
    exfat_cursor_init(&cur, vol, dir_cluster, dir_len, dir_no_fat);

    dir_slot slot;
    uint32_t offset = 0;

    while ((uint64_t)offset + EXFAT_ENTRY_SIZE <= dir_len) {
        int rc = exfat_cursor_read_slot(&cur, dir_len, offset, &slot);
        if (rc <= 0) break;

        if (slot.entry_type == ENTRY_EOD) break;

        if (slot.entry_type != ENTRY_FS_OR_DIR) {
            offset += EXFAT_ENTRY_SIZE;
            continue;
        }

        const file_entry *fe = (const file_entry *)&slot;
        uint8_t secondary_count = fe->secondary_count;
        if (secondary_count < 2 ||
            (uint64_t)offset + (secondary_count + 1u) * EXFAT_ENTRY_SIZE > dir_len) {
            offset += EXFAT_ENTRY_SIZE;
            continue;
        }

        dir_slot set_buf[EXFAT_MAX_SET_ENTRIES];
        uint32_t total_slots = (uint32_t)secondary_count + 1u;
        if (total_slots > EXFAT_MAX_SET_ENTRIES) {
            offset += EXFAT_ENTRY_SIZE;
            continue;
        }

        if (exfat_chain_read(vol, dir_cluster, dir_len, dir_no_fat,
                             offset, set_buf, total_slots * EXFAT_ENTRY_SIZE) !=
            (int)(total_slots * EXFAT_ENTRY_SIZE)) {
            return -2;
        }

        const file_entry *f = (const file_entry *)&set_buf[0];
        uint16_t stored_csum = exfat_read_u16_le((const uint8_t *)&f->checksum);
        if (exfat_checksum_entries(set_buf, total_slots) != stored_csum) {
            offset += total_slots * EXFAT_ENTRY_SIZE;
            continue;
        }

        if (set_buf[1].entry_type != ENTRY_EXTENSION) {
            offset += total_slots * EXFAT_ENTRY_SIZE;
            continue;
        }

        const stream_extension *se = (const stream_extension *)&set_buf[1];
        uint8_t name_len = se->name_len;
        uint16_t name_u16[EXFAT_MAX_NAME];
        uint8_t copied = 0;

        for (uint32_t s = 2; s < total_slots && copied < name_len; s++) {
            if (set_buf[s].entry_type != ENTRY_FILENAME) break;
            const filename_entry *ne = (const filename_entry *)&set_buf[s];
            for (uint32_t k = 0; k < 15 && copied < name_len; k++) {
                name_u16[copied++] = exfat_read_u16_le((const uint8_t *)&ne->filename[k]);
            }
        }

        uint16_t attr = exfat_read_u16_le((const uint8_t *)&f->attribute);
        bool is_dir = (attr & EXFAT_ATTR_DIRECTORY) != 0;
        bool no_fat = (se->secondary_flags & EXFAT_STREAM_NO_FAT) != 0;
        uint32_t first_c = exfat_read_u32_le((const uint8_t *)&se->first_cluster);
        uint64_t valid_len = exfat_read_u64_le((const uint8_t *)&se->valid_data_length);
        uint64_t data_len = exfat_read_u64_le((const uint8_t *)&se->data_length);

        if (target_name && exfat_ascii_eq_ci(vol, name_u16, copied, target_name)) {
            if (out_node) {
                out_node->attr = attr;
                out_node->is_dir = is_dir;
                out_node->no_fat_chain = no_fat;
                out_node->first_cluster = first_c;
                out_node->valid_data_length = valid_len;
                out_node->data_length = data_len;
                out_node->dir_first_cluster = dir_cluster;
                out_node->dir_data_length = dir_len;
                out_node->dir_no_fat_chain = dir_no_fat;
                out_node->entry_offset = offset;
                out_node->entry_count = total_slots;
            }
            return 0;
        }

        if (cb) {
            file ent;
            memset(&ent, 0, sizeof(ent));
            exfat_u16_to_ascii(name_u16, copied, ent.name);
            ent.size = is_dir ? 0 : data_len;
            ent.attr = attr;
            if (cb(&ent, cb_ctx) != 0) return 1;
        }

        offset += total_slots * EXFAT_ENTRY_SIZE;
    }

    return target_name ? -1 : 0;
}

static int exfat_find_in_dir(const exfat_vol *vol,
                             uint32_t dir_cluster, uint64_t dir_len, bool dir_no_fat,
                             const char *target_name,
                             exfat_node_t *out_node) {
    return exfat_scan_dir(vol, dir_cluster, dir_len, dir_no_fat,
                          target_name, out_node, NULL, NULL);
}

static int exfat_lookup_abs(const exfat_vol *vol, const char *abs_path, exfat_node_t *out_node) {
    if (!vol || !abs_path || !out_node || abs_path[0] != '/') return -1;

    uint32_t cur_cluster = g_exfat_root_cluster;
    uint64_t cur_len = g_exfat_root_len;
    bool cur_no_fat = g_exfat_root_no_fat;

    const char *p = abs_path;
    while (*p == '/') p++;

    if (*p == '\0') {
        memset(out_node, 0, sizeof(*out_node));
        out_node->first_cluster = cur_cluster;
        out_node->data_length = cur_len;
        out_node->valid_data_length = cur_len;
        out_node->attr = EXFAT_ATTR_DIRECTORY;
        out_node->is_dir = true;
        out_node->no_fat_chain = cur_no_fat;
        return 0;
    }

    char component[EXFAT_MAX_NAME + 1];

    while (*p != '\0') {
        size_t len = 0;
        while (p[len] != '\0' && p[len] != '/') {
            if (len >= EXFAT_MAX_NAME) return -1;
            component[len] = p[len];
            len++;
        }
        component[len] = '\0';
        p += len;
        while (*p == '/') p++;

        exfat_node_t next_node;
        if (exfat_find_in_dir(vol, cur_cluster, cur_len, cur_no_fat,
                              component, &next_node) != 0) {
            return -1;
        }

        if (*p != '\0' && !next_node.is_dir) {
            return -1;
        }

        *out_node = next_node;
        cur_cluster = next_node.first_cluster;
        cur_len = next_node.data_length;
        cur_no_fat = next_node.no_fat_chain;
    }

    return 0;
}

static int exfat_split_parent_abs(const exfat_vol *vol, const char *abs_path,
                                  exfat_node_t *parent_out, char *leaf_out) {
    if (!vol || !abs_path || !parent_out || !leaf_out || abs_path[0] != '/') return -1;

    const char *last_slash = exfat_find_last_slash(abs_path);
    if (!last_slash) return -1;

    if (last_slash == abs_path) {
        size_t leaf_len = strlen(last_slash + 1);
        if (leaf_len == 0 || leaf_len > EXFAT_MAX_NAME) return -1;
        strcpy(leaf_out, last_slash + 1);
        memset(parent_out, 0, sizeof(*parent_out));
        parent_out->first_cluster = g_exfat_root_cluster;
        parent_out->data_length = g_exfat_root_len;
        parent_out->valid_data_length = g_exfat_root_len;
        parent_out->attr = EXFAT_ATTR_DIRECTORY;
        parent_out->is_dir = true;
        parent_out->no_fat_chain = g_exfat_root_no_fat;
        return 0;
    }

    size_t parent_len = (size_t)(last_slash - abs_path);
    size_t leaf_len = strlen(last_slash + 1);
    if (parent_len == 0 || parent_len >= EXFAT_MAX_PATH) return -1;
    if (leaf_len == 0 || leaf_len > EXFAT_MAX_NAME) return -1;

    char parent_path[EXFAT_MAX_PATH];
    memcpy(parent_path, abs_path, parent_len);
    parent_path[parent_len] = '\0';

    if (exfat_lookup_abs(vol, parent_path, parent_out) != 0 || !parent_out->is_dir) {
        return -1;
    }

    strcpy(leaf_out, last_slash + 1);
    return 0;
}

static int exfat_update_stream_meta(const exfat_vol *vol, exfat_node_t *node) {
    dir_slot set_buf[EXFAT_MAX_SET_ENTRIES];
    if (node->entry_count == 0 || node->entry_count > EXFAT_MAX_SET_ENTRIES) return -1;

    uint32_t bytes = node->entry_count * EXFAT_ENTRY_SIZE;
    if (exfat_chain_read(vol, node->dir_first_cluster, node->dir_data_length,
                         node->dir_no_fat_chain, node->entry_offset, set_buf, bytes) != (int)bytes) {
        return -2;
    }

    file_entry *f = (file_entry *)&set_buf[0];
    stream_extension *se = (stream_extension *)&set_buf[1];

    if (node->no_fat_chain) {
        se->secondary_flags |= EXFAT_STREAM_NO_FAT;
    } else {
        se->secondary_flags &= (uint8_t)~EXFAT_STREAM_NO_FAT;
    }
    exfat_write_u64_le((uint8_t *)&se->valid_data_length, node->valid_data_length);
    exfat_write_u32_le((uint8_t *)&se->first_cluster, node->first_cluster);
    exfat_write_u64_le((uint8_t *)&se->data_length, node->data_length);

    uint16_t csum = exfat_checksum_entries(set_buf, node->entry_count);
    exfat_write_u16_le((uint8_t *)&f->checksum, csum);

    if (exfat_chain_write(vol, node->dir_first_cluster, node->dir_data_length,
                          node->dir_no_fat_chain, node->entry_offset, set_buf, bytes) != (int)bytes) {
        return -3;
    }

    return 0;
}

static int exfat_materialize_chain(exfat_vol *vol, uint32_t first_cluster, uint64_t cluster_count) {
    if (!exfat_valid_cluster(vol, first_cluster) || cluster_count == 0) return -1;
    for (uint64_t i = 0; i < cluster_count; i++) {
        uint32_t val = (i + 1 < cluster_count)
            ? (first_cluster + (uint32_t)i + 1)
            : EXFAT_FAT_END_OF_CHAIN;
        if (exfat_fat_set(vol, first_cluster + (uint32_t)i, val) != 0) {
            return -2;
        }
    }
    return 0;
}

static int exfat_grow_dir(exfat_vol *vol, exfat_node_t *dir_node) {
    if (!vol || !dir_node || !dir_node->is_dir || !vol->bytes_per_cluster) return -1;

    uint64_t old_clusters = (dir_node->data_length + vol->bytes_per_cluster - 1) / vol->bytes_per_cluster;
    uint32_t new_c = 0;
    bool contig = false;

    if (exfat_alloc_clusters(vol, 1, &new_c, &contig) != 0) return -2;
    if (exfat_zero_cluster(vol, new_c) != 0) {
        exfat_free_clusters(vol, new_c, vol->bytes_per_cluster, contig);
        return -3;
    }

    if (dir_node->data_length == 0 || !exfat_valid_cluster(vol, dir_node->first_cluster)) {
        dir_node->first_cluster = new_c;
        dir_node->no_fat_chain = contig;
    } else if (dir_node->no_fat_chain && contig &&
               (uint64_t)dir_node->first_cluster + old_clusters == new_c) {
        dir_node->no_fat_chain = true;
    } else {
        if (dir_node->no_fat_chain) {
            if (exfat_materialize_chain(vol, dir_node->first_cluster, old_clusters) != 0) {
                return -4;
            }
            dir_node->no_fat_chain = false;
        }
        uint32_t last = 0;
        if (exfat_chain_cluster(vol, dir_node->first_cluster, dir_node->data_length,
                                false, old_clusters - 1, &last) != 0) {
            return -4;
        }
        if (exfat_fat_set(vol, last, new_c) != 0) return -4;
    }

    dir_node->data_length += vol->bytes_per_cluster;
    dir_node->valid_data_length = dir_node->data_length;

    if (dir_node->first_cluster == g_exfat_root_cluster && dir_node->entry_count == 0) {
        g_exfat_root_len = dir_node->data_length;
        g_exfat_root_no_fat = dir_node->no_fat_chain;
        return 0;
    }

    return exfat_update_stream_meta(vol, dir_node);
}

static int exfat_find_or_alloc_slots(exfat_vol *vol, exfat_node_t *dir_node,
                                   uint32_t needed_slots, uint32_t *out_offset) {
    dir_slot slot;

    for (;;) {
        uint32_t offset = 0;
        uint32_t run = 0;
        uint32_t run_start = 0;

        while ((uint64_t)offset + EXFAT_ENTRY_SIZE <= dir_node->data_length) {
            if (exfat_chain_read(vol, dir_node->first_cluster, dir_node->data_length,
                                 dir_node->no_fat_chain, offset, &slot, EXFAT_ENTRY_SIZE) !=
                (int)EXFAT_ENTRY_SIZE) {
                return -2;
            }

            if (slot.entry_type == ENTRY_EOD || (slot.entry_type & 0x80u) == 0) {
                if (run == 0) run_start = offset;
                run++;
                if (run == needed_slots) {
                    *out_offset = run_start;
                    return 0;
                }
            } else {
                run = 0;
            }

            offset += EXFAT_ENTRY_SIZE;
        }

        if (exfat_grow_dir(vol, dir_node) != 0) return -3;
    }
}

static int exfat_create_entry_set(exfat_vol *vol, exfat_node_t *parent,
                                  const char *name, uint16_t attr, uint32_t first_cluster,
                                  uint64_t data_length, bool no_fat_chain) {
    size_t name_len = strlen(name);
    if (name_len == 0 || name_len > EXFAT_MAX_NAME) return -1;

    uint16_t name_u16[EXFAT_MAX_NAME];
    for (size_t i = 0; i < name_len; i++) {
        name_u16[i] = (uint8_t)name[i];
    }

    uint32_t name_entries = (uint32_t)((name_len + 14u) / 15u);
    uint32_t total_slots = 2u + name_entries;
    uint32_t slot_offset = 0;

    if (exfat_find_or_alloc_slots(vol, parent, total_slots, &slot_offset) != 0) {
        return -2;
    }

    dir_slot set_buf[EXFAT_MAX_SET_ENTRIES];
    memset(set_buf, 0, total_slots * EXFAT_ENTRY_SIZE);

    file_entry *f = (file_entry *)&set_buf[0];
    f->entry = ENTRY_FS_OR_DIR;
    f->secondary_count = (uint8_t)(total_slots - 1u);
    exfat_write_u16_le((uint8_t *)&f->attribute, attr);

    stream_extension *se = (stream_extension *)&set_buf[1];
    se->entry = ENTRY_EXTENSION;
    se->secondary_flags = no_fat_chain ? EXFAT_STREAM_NO_FAT : 0u;
    se->name_len = (uint8_t)name_len;
    exfat_write_u16_le((uint8_t *)&se->name_hash,
                       exfat_name_hash(vol, name_u16, (uint8_t)name_len));
    exfat_write_u64_le((uint8_t *)&se->valid_data_length, data_length);
    exfat_write_u32_le((uint8_t *)&se->first_cluster, first_cluster);
    exfat_write_u64_le((uint8_t *)&se->data_length, data_length);

    size_t idx = 0;
    for (uint32_t e = 0; e < name_entries; e++) {
        filename_entry *ne = (filename_entry *)&set_buf[2u + e];
        ne->entry = ENTRY_FILENAME;
        for (uint32_t k = 0; k < 15; k++) {
            uint16_t ch = (idx < name_len) ? name_u16[idx++] : 0;
            exfat_write_u16_le((uint8_t *)&ne->filename[k], ch);
        }
    }

    exfat_write_u16_le((uint8_t *)&f->checksum,
                       exfat_checksum_entries(set_buf, total_slots));

    if (exfat_chain_write(vol, parent->first_cluster, parent->data_length,
                          parent->no_fat_chain, slot_offset, set_buf,
                          total_slots * EXFAT_ENTRY_SIZE) !=
        (int)(total_slots * EXFAT_ENTRY_SIZE)) {
        return -3;
    }

    return 0;
}

static int exfat_deactivate_entries(exfat_vol *vol, const exfat_node_t *node) {
    dir_slot slot;
    for (uint32_t i = 0; i < node->entry_count; i++) {
        uint32_t off = node->entry_offset + i * EXFAT_ENTRY_SIZE;
        if (exfat_chain_read(vol, node->dir_first_cluster, node->dir_data_length,
                             node->dir_no_fat_chain, off, &slot, EXFAT_ENTRY_SIZE) !=
            (int)EXFAT_ENTRY_SIZE) {
            return -1;
        }
        slot.entry_type &= 0x7Fu;
        if (exfat_chain_write(vol, node->dir_first_cluster, node->dir_data_length,
                              node->dir_no_fat_chain, off, &slot, EXFAT_ENTRY_SIZE) !=
            (int)EXFAT_ENTRY_SIZE) {
            return -2;
        }
    }
    return 0;
}

static int exfat_nonempty_cb(const file *ent, void *ctx) {
    (void)ent;
    *(bool *)ctx = true;
    return 1;
}

static int exfat_collect_cb(const file *ent, void *ctx) {
    exfat_list_ctx_t *lctx = (exfat_list_ctx_t *)ctx;
    if (lctx->count >= lctx->max_entries) {
        lctx->status = 1;
        return 1;
    }
    lctx->entries[lctx->count++] = *ent;
    return 0;
}

static int exfat_write_at(exfat_vol *vol, const char *abs_path,
                          uint64_t offset, const void *buffer, size_t count) {
    if (!vol || !abs_path || (!buffer && count)) return -1;
    if (!vol->bytes_per_cluster) return -1;

    exfat_node_t node;
    if (exfat_lookup_abs(vol, abs_path, &node) != 0) return -1;
    if (node.is_dir) return -1;
    if (count == 0) return 0;

    uint64_t end_pos = offset + (uint64_t)count;
    if (end_pos < offset) return -1;

    uint64_t old_clusters = (node.data_length + vol->bytes_per_cluster - 1) / vol->bytes_per_cluster;
    uint64_t new_clusters = (end_pos + vol->bytes_per_cluster - 1) / vol->bytes_per_cluster;

    if (new_clusters > old_clusters) {
        uint32_t needed = (uint32_t)(new_clusters - old_clusters);
        uint32_t alloc_first = 0;
        bool alloc_contig = false;

        if (exfat_alloc_clusters(vol, needed, &alloc_first, &alloc_contig) != 0) return -2;

        if (node.data_length == 0 || !exfat_valid_cluster(vol, node.first_cluster)) {
            node.first_cluster = alloc_first;
            node.no_fat_chain = alloc_contig;
        } else if (node.no_fat_chain && alloc_contig &&
                   (uint64_t)node.first_cluster + old_clusters == alloc_first) {
            node.no_fat_chain = true;
        } else {
            if (node.no_fat_chain) {
                if (exfat_materialize_chain(vol, node.first_cluster, old_clusters) != 0) {
                    return -3;
                }
                node.no_fat_chain = false;
            }

            uint32_t last = 0;
            if (exfat_chain_cluster(vol, node.first_cluster, node.data_length,
                                    false, old_clusters - 1, &last) != 0) {
                return -3;
            }
            if (exfat_fat_set(vol, last, alloc_first) != 0) return -3;
        }

        node.data_length = new_clusters * vol->bytes_per_cluster;
    }

    if (offset > node.valid_data_length) {
        uint8_t zero_buf[EXFAT_MAX_SECTOR];
        memset(zero_buf, 0, sizeof(zero_buf));
        uint64_t gap_pos = node.valid_data_length;
        while (gap_pos < offset) {
            size_t step = vol->bytes_per_sector;
            if (offset - gap_pos < step) step = (size_t)(offset - gap_pos);
            if (exfat_chain_write(vol, node.first_cluster, node.data_length,
                                  node.no_fat_chain, gap_pos, zero_buf, step) != (int)step) {
                return -4;
            }
            gap_pos += step;
        }
    }

    int written = exfat_chain_write(vol, node.first_cluster, node.data_length,
                                    node.no_fat_chain, offset, buffer, count);
    if (written < 0) return -5;

    uint64_t new_valid = offset + (uint64_t)written;
    if (new_valid > node.valid_data_length) {
        node.valid_data_length = new_valid;
    }

    if (exfat_update_stream_meta(vol, &node) != 0) return -6;

    return written;
}

static int mount_drive(exfat_vol *vol, uint64_t lba) {
    if (!vol) {
        sprintf("[exfat] mount failed: vol is NULL\n");
        return -1;
    }

    vol->starting_lba = lba;

    uint8_t boot_sec[EXFAT_MAX_SECTOR];
    memset(boot_sec, 0, sizeof(boot_sec));
    int rrc = disk.read(vol->drive, lba, boot_sec);
    if (rrc != 0) {
        sprintf("[exfat] disk.read failed: drive=%u lba=%llu rc=%d\n",
                vol->drive, (unsigned long long)lba, rrc);
        return -1;
    }

    memcpy(&vol->boot, boot_sec, sizeof(exfat_boot));

    uint16_t sig = exfat_read_u16_le((const uint8_t *)&vol->boot.boot_sig);
    if (sig != 0xAA55u) {
        sprintf("[exfat] bad boot_sig: 0x%04x (bytes 510..511: %02x %02x) at lba=%llu\n",
                sig, boot_sec[510], boot_sec[511], (unsigned long long)lba);
        return -1;
    }

    uint8_t bps_shift = vol->boot.bytes_per_sector;
    uint8_t spc_shift = vol->boot.sectors_per_cluster;

    if (bps_shift < 9 || bps_shift > 12) {
        sprintf("[exfat] invalid bytes_per_sector shift: %u\n", bps_shift);
        return -1;
    }
    vol->bytes_per_sector = 1u << bps_shift;

    if (spc_shift > 25u - bps_shift) {
        sprintf("[exfat] invalid sectors_per_cluster shift: %u\n", spc_shift);
        return -1;
    }
    vol->sectors_per_cluster = 1u << spc_shift;
    vol->bytes_per_cluster = vol->bytes_per_sector * vol->sectors_per_cluster;

    if (vol->boot.cluster_count == 0 || vol->boot.fat_length == 0) {
        sprintf("[exfat] zero cluster_count=%u or fat_length=%u\n",
                vol->boot.cluster_count, vol->boot.fat_length);
        return -1;
    }

    g_exfat_root_cluster = exfat_read_u32_le((const uint8_t *)&vol->boot.first_cluster);
    if (!exfat_valid_cluster(vol, g_exfat_root_cluster)) {
        sprintf("[exfat] invalid root first_cluster=%u (cluster_count=%u)\n",
                g_exfat_root_cluster, vol->boot.cluster_count);
        return -1;
    }

    uint32_t first_fat_val = 0;
    bool root_contig = false;
    if (exfat_fat_get(vol, g_exfat_root_cluster, &first_fat_val) == 0 &&
        first_fat_val == EXFAT_FAT_FREE) {
        root_contig = true;
    }

    uint64_t clusters = 1;
    if (root_contig) {
        uint32_t c = g_exfat_root_cluster;
        while ((uint64_t)c + 1 < (uint64_t)vol->boot.cluster_count + 2) {
            bool alloc = false;
            if (exfat_bitmap_get(vol, c + 1, &alloc) != 0) break;
            if (!alloc) break;
            uint32_t fval = 0;
            if (exfat_fat_get(vol, c + 1, &fval) == 0 && fval != EXFAT_FAT_FREE) break;
            c++;
            clusters++;
        }
        g_exfat_root_no_fat = true;
    } else {
        uint32_t cur = g_exfat_root_cluster;
        for (;;) {
            uint32_t next = EXFAT_FAT_END_OF_CHAIN;
            int rc = exfat_next_cluster(vol, cur, &next);
            if (rc != 0) {
                sprintf("[exfat] root chain walk failed at cluster=%u rc=%d\n", cur, rc);
                return -2;
            }
            if (next == EXFAT_FAT_END_OF_CHAIN) break;
            if (!exfat_valid_cluster(vol, next) || clusters >= vol->boot.cluster_count) {
                sprintf("[exfat] root chain invalid next=%u\n", next);
                return -2;
            }
            cur = next;
            clusters++;
        }
        g_exfat_root_no_fat = false;
    }

    g_exfat_root_len = clusters * vol->bytes_per_cluster;

    dir_slot slot;
    uint32_t offset = 0;
    bool found_bitmap = false;

    while ((uint64_t)offset + EXFAT_ENTRY_SIZE <= g_exfat_root_len) {
        if (exfat_chain_read(vol, g_exfat_root_cluster, g_exfat_root_len,
                             g_exfat_root_no_fat, offset, &slot, EXFAT_ENTRY_SIZE) !=
            (int)EXFAT_ENTRY_SIZE) {
            sprintf("[exfat] root read failed at offset=%u\n", offset);
            return -3;
        }
        if (slot.entry_type == ENTRY_EOD) break;
        if (slot.entry_type == ENTRY_ALLOCATION) {
            const bitmap_entry *be = (const bitmap_entry *)&slot;
            vol->bitmap_first_cluster = exfat_read_u32_le((const uint8_t *)&be->first_cluster);
            vol->bitmap_size = exfat_read_u64_le((const uint8_t *)&be->data_length);
            found_bitmap = true;
        } else if (slot.entry_type == ENTRY_UPCASE_TABLE) {
            const upcase_entry *ue = (const upcase_entry *)&slot;
            uint32_t uc_first = exfat_read_u32_le((const uint8_t *)&ue->first_cluster);
            uint64_t uc_len = exfat_read_u64_le((const uint8_t *)&ue->data_length);
            bool uc_no_fat = (ue->nothing1[0] & EXFAT_STREAM_NO_FAT) != 0;
            if (exfat_valid_cluster(vol, uc_first) && uc_len > 0) {
                size_t entries = (size_t)(uc_len / 2u);
                if (entries > 65536u) entries = 65536u;
                for (size_t i = 0; i < entries; i++) {
                    uint8_t pair[2];
                    if (exfat_chain_read(vol, uc_first, uc_len, uc_no_fat,
                                         i * 2u, pair, 2u) == 2) {
                        vol->upcase_table[i] = exfat_read_u16_le(pair);
                    }
                }
            }
        }
        offset += EXFAT_ENTRY_SIZE;
    }

    if (!found_bitmap) {
        sprintf("[exfat] bitmap entry not found in root (cluster=%u len=%llu)\n",
                g_exfat_root_cluster, (unsigned long long)g_exfat_root_len);
        return -4;
    }

    strcpy(g_exfat_cwd, "/");
    return 0;
}

static int read(exfat_vol *vol, char *filename, void *out, size_t max) {
    if (!vol || !filename || (!out && max)) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, filename, abs, sizeof(abs));

    exfat_node_t node;
    if (exfat_lookup_abs(vol, abs, &node) != 0) return -1;
    if (node.is_dir) return -1;

    return exfat_chain_read(vol, node.first_cluster, node.valid_data_length,
                            node.no_fat_chain, 0, out, max);
}

static int write(exfat_vol *vol, const char *filename, const void *data, size_t len) {
    if (!vol || !filename || (!data && len)) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, filename, abs, sizeof(abs));

    exfat_node_t node;
    if (exfat_lookup_abs(vol, abs, &node) != 0) {
        exfat_node_t parent;
        char leaf[EXFAT_MAX_NAME + 1];
        if (exfat_split_parent_abs(vol, abs, &parent, leaf) != 0) return -1;
        if (exfat_create_entry_set(vol, &parent, leaf, 0, 0, 0, true) != 0) return -1;
    } else if (node.is_dir) {
        return -1;
    } else if (node.data_length > 0 && exfat_valid_cluster(vol, node.first_cluster)) {
        if (exfat_free_clusters(vol, node.first_cluster,
                                node.data_length, node.no_fat_chain) != 0) {
            return -2;
        }
        node.first_cluster = 0;
        node.data_length = 0;
        node.valid_data_length = 0;
        node.no_fat_chain = true;
        if (exfat_update_stream_meta(vol, &node) != 0) return -2;
    }

    return exfat_write_at(vol, abs, 0, data, len);
}

static int create(exfat_vol *vol, const char *filename) {
    if (!vol || !filename) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, filename, abs, sizeof(abs));

    exfat_node_t parent;
    char name[EXFAT_MAX_NAME + 1];
    if (exfat_split_parent_abs(vol, abs, &parent, name) != 0) return -1;

    exfat_node_t existing;
    if (exfat_find_in_dir(vol, parent.first_cluster, parent.data_length,
                          parent.no_fat_chain, name, &existing) == 0) {
        return -1;
    }

    return exfat_create_entry_set(vol, &parent, name, 0, 0, 0, true);
}

static int mkdir(exfat_vol *vol, const char *path) {
    if (!vol || !path) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, path, abs, sizeof(abs));

    exfat_node_t parent;
    char name[EXFAT_MAX_NAME + 1];
    if (exfat_split_parent_abs(vol, abs, &parent, name) != 0) return -1;

    exfat_node_t existing;
    if (exfat_find_in_dir(vol, parent.first_cluster, parent.data_length,
                          parent.no_fat_chain, name, &existing) == 0) {
        return -1;
    }

    uint32_t dir_cluster = 0;
    bool contig = false;
    if (exfat_alloc_clusters(vol, 1, &dir_cluster, &contig) != 0) return -2;

    if (exfat_zero_cluster(vol, dir_cluster) != 0) {
        exfat_free_clusters(vol, dir_cluster, vol->bytes_per_cluster, contig);
        return -3;
    }

    if (exfat_create_entry_set(vol, &parent, name, EXFAT_ATTR_DIRECTORY,
                               dir_cluster, vol->bytes_per_cluster, contig) != 0) {
        exfat_free_clusters(vol, dir_cluster, vol->bytes_per_cluster, contig);
        return -4;
    }

    return 0;
}

static int chdir(exfat_vol *vol, const char *path) {
    if (!vol || !path) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, path, abs, sizeof(abs));

    exfat_node_t node;
    if (exfat_lookup_abs(vol, abs, &node) != 0) return -1;
    if (!node.is_dir) return -1;

    strcpy(g_exfat_cwd, abs);
    return 0;
}

static int list_dir(exfat_vol *vol, const char *dir_path,
                    file *out_entries, size_t max_entries) {
    if (!vol || !out_entries || max_entries == 0) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, dir_path, abs, sizeof(abs));

    exfat_node_t dir;
    if (exfat_lookup_abs(vol, abs, &dir) != 0) return -1;
    if (!dir.is_dir) return -1;

    exfat_list_ctx_t lctx;
    lctx.entries = out_entries;
    lctx.max_entries = max_entries;
    lctx.count = 0;
    lctx.status = 0;

    int rc = exfat_scan_dir(vol, dir.first_cluster, dir.data_length,
                            dir.no_fat_chain, NULL, NULL,
                            exfat_collect_cb, &lctx);
    if (rc < 0) return -2;
    return (int)lctx.count;
}

static int delete(exfat_vol *vol, const char *filename) {
    if (!vol || !filename) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, filename, abs, sizeof(abs));

    exfat_node_t node;
    if (exfat_lookup_abs(vol, abs, &node) != 0) return -1;

    if (node.is_dir) {
        if (node.entry_count == 0) return -1;

        bool has_children = false;
        int scan_rc = exfat_scan_dir(vol, node.first_cluster, node.data_length,
                                     node.no_fat_chain, NULL, NULL,
                                     exfat_nonempty_cb, &has_children);
        if (scan_rc < 0) return -2;
        if (has_children) return -3;
    }

    if (node.data_length > 0 && exfat_valid_cluster(vol, node.first_cluster)) {
        if (exfat_free_clusters(vol, node.first_cluster,
                                node.data_length, node.no_fat_chain) != 0) {
            return -4;
        }
    }

    return (exfat_deactivate_entries(vol, &node) == 0) ? 0 : -5;
}

static int append(exfat_vol *vol, const char *filename, const void *data, size_t len) {
    if (!vol || !filename || (!data && len)) return -1;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, filename, abs, sizeof(abs));

    exfat_node_t node;
    if (exfat_lookup_abs(vol, abs, &node) != 0) {
        exfat_node_t parent;
        char leaf[EXFAT_MAX_NAME + 1];
        if (exfat_split_parent_abs(vol, abs, &parent, leaf) != 0) return -1;
        if (exfat_create_entry_set(vol, &parent, leaf, 0, 0, 0, true) != 0) return -1;
        if (exfat_lookup_abs(vol, abs, &node) != 0) return -1;
    } else if (node.is_dir) {
        return -1;
    }

    return exfat_write_at(vol, abs, node.valid_data_length, data, len);
}

static bool exists(exfat_vol *vol, const char *filename) {
    if (!vol || !filename) return false;

    char abs[EXFAT_MAX_PATH];
    exfat_resolve_path(vol, filename, abs, sizeof(abs));

    exfat_node_t node;
    return exfat_lookup_abs(vol, abs, &node) == 0;
}

const exfat_vtable exfat = {
    .mount    = mount_drive,
    .read     = read,
    .write    = write,
    .create   = create,
    .mkdir    = mkdir,
    .chdir    = chdir,
    .list_dir = list_dir,
    .delete   = delete,
    .append   = append,
    .exists   = exists,
};
