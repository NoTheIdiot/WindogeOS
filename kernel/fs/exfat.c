#include <stdint.h>
#include <stddef.h>
#include <bool.h>
#include <dogeio.h>
#include <string.h>

int mount_drive(exfat_vol* vol, uint64_t lba);
int read(exfat_vol* vol, char* filename, void *out, size_t max);
int write(exfat_vol *vol, const char *filename, const void *data, size_t len);
int create(exfat_vol *vol, const char *filename);
int delete(exfat_vol *vol, const char *filename);
int list_dir(exfat_vol *vol, const char *dir_path, file *out_entries, size_t max_entries);

// load an upcase table 
void load_upcase(
    uint16_t dst[65536],
    const uint16_t *src,
    uint32_t n_src
) {
    sprintf("[fs-log] load_upcase: n_src=%u\n", n_src);

    for (uint32_t c = 0; c < 65536u; c++) {
        dst[c] = (uint16_t)c;
    }

    uint32_t si = 0;
    uint32_t di = 0;
    while (si < n_src && di < 65536u) {
        uint16_t ch = src[si++];
        if (ch == 0xFFFFu && si < n_src) {
            uint32_t skip = src[si++];
            if (di + skip > 65536u) {
                sprintf("[fs-log] load_upcase: clamp skip=%u at di=%u\n", skip, di);
                break;
            }
            di += skip;
        } else {
            dst[di++] = ch;
        }
    }

    sprintf("[fs-log] load_upcase done: si=%u di=%u dst['a']=0x%04x\n", si, di, dst['a']);
}

uint32_t sum32(const void* p, uint32_t n) {
    uint32_t sum = 0;
    const uint8_t *dp = (const uint8_t*)p;
    if (n == 0) return 0;

    do {
        sum = ((sum & 1) ? 0x80000000U : 0) + (sum >> 1) + *dp++;
    } while (--n);

    return sum;
}

uint16_t sum16(const void* p, uint32_t n) {
    uint16_t sum = 0;
    const uint8_t *dp = (const uint8_t*)p;
    if (n == 0) return 0;

    do {
        sum = ((sum & 1) ? 0x8000U : 0) + (sum >> 1) + *dp++;
    } while (--n);

    return sum;
}

exfat_datetime decode_timestamp(uint32_t ts, uint8_t ten_ms) {
    exfat_datetime dt;
    uint16_t date = (uint16_t)(ts >> 16);
    uint16_t time = (uint16_t)(ts & 0xFFFF);

    dt.year   = ((date >> 9) & 0x7F) + 1980;
    dt.month  = (date >> 5) & 0x0F;
    dt.day    = date & 0x1F;

    dt.hour   = (time >> 11) & 0x1F;
    dt.minute = (time >> 5) & 0x3F;
    dt.second = ((time & 0x1F) * 2) + (ten_ms / 100); // ten_ms is 0..199 (0..1.99s)
    return dt;
}

uint32_t exfat_encode_timestamp(exfat_datetime dt, uint8_t *out_ten_ms) {
    uint16_t date = (uint16_t)((((uint16_t)(dt.year - 1980) & 0x7F) << 9) |
                               (((uint16_t)dt.month & 0x0F) << 5) |
                               ((uint16_t)dt.day & 0x1F));
    uint16_t time = (uint16_t)((((uint16_t)dt.hour & 0x1F) << 11) |
                               (((uint16_t)dt.minute & 0x3F) << 5) |
                               (((uint16_t)dt.second / 2) & 0x1F));

    if (out_ten_ms) {
        *out_ten_ms = (uint8_t)((dt.second % 2) * 100); 
    }
    return ((uint32_t)date << 16) | time;
}

int16_t decode_tz(uint8_t tz_byte) {
    if ((tz_byte & 0x80) == 0) {
        return 0; // Bit 7 is 0 -> timezone not recorded (local time)
    }
    int8_t quarters = (int8_t)(tz_byte << 1) >> 1;
    return (int16_t)quarters * 15;
}

uint8_t encode_tz(int16_t offset_minutes) {
    int8_t quarters = (int8_t)(offset_minutes / 15);
    return (uint8_t)((quarters & 0x7F) | 0x80);
}

// commit thievery to the chars in the filename entry and convert
// the stupid UTF-16LE into UTF-8 strings
void utf16_to_utf8(const filename_entry *entries, uint8_t len, char* out, size_t max) {
    size_t i = 0;
    uint8_t read_chars = 0, entry_idx = 0;

    while (read_chars < len && i + 4 < max) {
        for (uint8_t j = 0; ((j < 15) && (read_chars < len)); j++) {
            uint16_t ch = entries[entry_idx].filename[j];
            read_chars++;

            if (ch < 0x80) {
                out[i++] = (char)ch;
            } else if (ch < 0x800) {
                out[i++] = (char)(0xC0 | (ch >> 6));
                out[i++] = (char)(0x80 | (ch & 0x3F));
            } else {
                out[i++] = (char)(0xE0 | (ch >> 12));
                out[i++] = (char)(0x80 | ((ch >> 6) & 0x3F));
                out[i++] = (char)(0x80 | (ch & 0x3F));
            }
        }
        entry_idx++;
    }
    out[i] = '\0';
}

// Compute 16-bit exFAT Name Hash from an ALREADY UP-CASED UTF-16LE filename
uint16_t calc_name_hash(const uint16_t *upcased_name, uint8_t name_len) {
    uint16_t hash = 0;

    for (uint8_t i = 0; i < name_len; i++) {
        uint16_t ch = upcased_name[i];
        uint8_t low  = (uint8_t)(ch & 0xFF);
        uint8_t high = (uint8_t)(ch >> 8);

        hash = ((hash << 15) | (hash >> 1)) + low;
        hash = ((hash << 15) | (hash >> 1)) + high;
    }

    return hash;
}


static inline uint64_t cluster_to_lba(const exfat_vol *vol, uint32_t cluster) {
    return vol->starting_lba + vol->boot.heap_offset +
           ((uint64_t)(cluster - 2) * vol->sectors_per_cluster);
}

static uint32_t next_fat_cluster(const exfat_vol *vol, uint32_t cluster) {
    uint32_t entries_per_sector = vol->bytes_per_sector / sizeof(uint32_t);
    uint64_t fat_lba = vol->starting_lba + vol->boot.fat_offset + (cluster / entries_per_sector);
    uint32_t offset  = cluster % entries_per_sector;

    uint8_t sec_buf[4096];
    if (vol->bytes_per_sector > sizeof(sec_buf)) return 0xFFFFFFFFU;
    if (disk.read(vol->drive, fat_lba, sec_buf) != 0) {
        sprintf("[fs-log] next_fat_cluster: disk.read failed at lba=%llu\n", (unsigned long long)fat_lba);
        return 0xFFFFFFFFU;
    }

    uint32_t next_c = ((uint32_t *)sec_buf)[offset];
    sprintf("[fs-log] next_fat_cluster: cur=%u fat_lba=%llu idx=%u -> 0x%08x\n",
            cluster, (unsigned long long)fat_lba, offset, next_c);
    return next_c;
}

static bool read_system_file(const exfat_vol *vol, uint32_t first_cluster,
                             uint64_t byte_len, void *out_buf) {
    uint8_t *dst = (uint8_t *)out_buf;
    uint64_t remaining = byte_len;
    uint32_t curr = first_cluster;
    uint8_t sec_buf[4096];

    sprintf("[fs-log] read_system_file: first_cl=%u len=%llu\n",
            first_cluster, (unsigned long long)byte_len);

    if (vol->bytes_per_sector > sizeof(sec_buf)) return false;

    while (remaining > 0 && curr >= 2 && curr < 0xFFFFFFF8U && curr <= vol->boot.cluster_count + 1) {
        uint64_t base_lba = cluster_to_lba(vol, curr);

        for (uint32_t s = 0; s < vol->sectors_per_cluster && remaining > 0; s++) {
            if (disk.read(vol->drive, base_lba + s, sec_buf) != 0) {
                sprintf("[fs-log] read_system_file: read failed at lba=%llu\n", (unsigned long long)(base_lba + s));
                return false;
            }

            size_t to_copy = (remaining < vol->bytes_per_sector)
                             ? (size_t)remaining : vol->bytes_per_sector;
            memcpy(dst, sec_buf, to_copy);

            dst += to_copy;
            remaining -= to_copy;
        }
        curr = next_fat_cluster(vol, curr);
    }
    sprintf("[fs-log] read_system_file done: remaining=%llu end_cl=0x%08x\n",
            (unsigned long long)remaining, curr);
    return (remaining == 0);
}

int drive_valid(exfat_vol* vol, uint8_t drive, uint64_t lba) {
    vol->drive = drive;
    vol->starting_lba = lba;

    sprintf("[fs-log] drive_valid: drive=%u vbr_lba=%llu\n", drive, (unsigned long long)lba);

    if (disk.read(vol->drive, lba, (uint8_t *)&vol->boot) != 0) {
        sprintf("\033[91m[fs] sata broke, maybe try rebooting or fix the kernel?\033[0m\n");
        return -1;
    }

    sprintf("[fs-log] vbr name='%.8s' sig=0x%04x bps_sh=%u spc_sh=%u flags=0x%02x fat_off=%u heap_off=%u cl_cnt=%u root_cl=%u\n",
            vol->boot.name,
            vol->boot.boot_sig,
            vol->boot.bytes_per_sector,
            vol->boot.sectors_per_cluster,
            vol->boot.flags,
            vol->boot.fat_offset,
            vol->boot.heap_offset,
            vol->boot.cluster_count,
            vol->boot.first_cluster);

    if (memcmp(vol->boot.name, "EXFAT   ", 8) != 0) {
        sprintf("\033[91m[fs] this is not a vvalid exfat drive\033[0m\n");
        return -2;
    }
    
    if (vol->boot.boot_sig != 0xAA55) {
        sprintf("\033[91m[fs] This is not a valid boot magic\033[0m\n");
        return -3;
    }

    if (vol->boot.bytes_per_sector >= 32 || vol->boot.sectors_per_cluster >= 32) {
        sprintf("\033[91m[fs] This is not a standard drive\033[0m\n");
        return -4;
    }

    vol->bytes_per_sector    = 1U << vol->boot.bytes_per_sector;
    vol->sectors_per_cluster = 1U << vol->boot.sectors_per_cluster;
    vol->bytes_per_cluster   = vol->bytes_per_sector * vol->sectors_per_cluster;

    sprintf("[fs-log] sizes: bps=%u spc=%u bpc=%u sizeof(dir_slot)=%u sizeof(bitmap_entry)=%u sizeof(upcase_entry)=%u\n",
            vol->bytes_per_sector,
            vol->sectors_per_cluster,
            vol->bytes_per_cluster,
            (unsigned)sizeof(dir_slot),
            (unsigned)sizeof(bitmap_entry),
            (unsigned)sizeof(upcase_entry));
    sprintf("\033[96m[fs] drive is valid, starting mount\033[0m\n");
    return 0;
}

int mount_drive(exfat_vol *vol, uint64_t lba) {
    memset(vol, 0, sizeof(exfat_vol));

    sprintf("[fs-log] mount_drive: start lba=%llu\n", (unsigned long long)lba);

    int valid_rc = drive_valid(vol, 0, lba);
    if (valid_rc != 0) {
        sprintf("[fs-log] mount_drive: drive_valid failed rc=%d\n", valid_rc);
        return valid_rc;
    }

    if (vol->bytes_per_sector < 512u || vol->bytes_per_sector > 4096u) {
        sprintf("\033[91m[fs] This is not a standard drive\033[0m\n");
        return -4;
    }

    uint8_t sector_buf[4096];
    uint32_t curr = vol->boot.first_cluster;
    uint32_t upcase_first_cluster = 0;
    uint64_t upcase_size = 0;
    uint64_t active_fat = vol->boot.flags & 0x01u;
    bool done = false;
    uint8_t secondary = 0;

    sprintf("[fs-log] root scan start: curr=%u active_fat=%llu cl_cnt=%u\n",
            curr, (unsigned long long)active_fat, vol->boot.cluster_count);

    while (!done && curr >= 2u && curr < 0xFFFFFFF8u && curr <= vol->boot.cluster_count + 1u) {
        uint64_t base_lba = cluster_to_lba(vol, curr);
        sprintf("[fs-log] root cluster=%u -> base_lba=%llu\n", curr, (unsigned long long)base_lba);

        for (uint32_t s = 0; s < vol->sectors_per_cluster && !done; s++) {
            uint64_t cur_lba = base_lba + s;
            if (disk.read(vol->drive, cur_lba, sector_buf) != 0) {
                sprintf("\033[91m[fs] sata died while reading root dir\033[0m\n");
                return -5;
            }

            dir_slot *slots = (dir_slot *)sector_buf;
            size_t slots_per_sec = vol->bytes_per_sector / 32u;

            for (size_t i = 0; i < slots_per_sec; i++) {
                uint8_t type = slots[i].entry_type;
                if (type != 0x00u) {
                    const uint8_t *raw = (const uint8_t *)&slots[i];
                    sprintf("[fs-log] slot s=%u i=%u type=0x%02x sec_rem=%u b1=0x%02x raw20..27=%02x%02x%02x%02x%02x%02x%02x%02x\n",
                            s, (unsigned)i, type, secondary, raw[1],
                            raw[20], raw[21], raw[22], raw[23],
                            raw[24], raw[25], raw[26], raw[27]);
                }

                if (secondary > 0) {
                    secondary--;
                    continue;
                }

                if (type == 0x00u) {
                    sprintf("[fs-log] end of directory at s=%u i=%u\n", s, (unsigned)i);
                    done = true;
                    break;
                }
                if ((type & 0x80u) == 0) {
                    continue;
                }

                if (type == 0x81u) {
                    bitmap_entry *bmp = (bitmap_entry *)&slots[i];
                    sprintf("[fs-log] 0x81 bmp: flags=0x%02x first_cl=%u len=%llu\n",
                            bmp->flags, bmp->first_cluster, (unsigned long long)bmp->data_length);
                    if (vol->bitmap_first_cluster == 0 || (bmp->flags & 0x01u) == active_fat) {
                        vol->bitmap_first_cluster = bmp->first_cluster;
                        vol->bitmap_size = bmp->data_length;
                    }
                } else if (type == 0x82u) {
                    upcase_entry *up = (upcase_entry *)&slots[i];
                    upcase_first_cluster = up->first_cluster;
                    upcase_size = up->data_length;
                    sprintf("[fs-log] 0x82 upcase: first_cl=%u len=%llu\n",
                            upcase_first_cluster, (unsigned long long)upcase_size);
                } else if (type == 0x85u) {
                    file_entry *f = (file_entry *)&slots[i];
                    secondary = f->secondary_count;
                    sprintf("[fs-log] 0x85 file: sec_count=%u attr=0x%04x\n",
                            f->secondary_count, f->attribute);
                }
            }
        }

        curr = next_fat_cluster(vol, curr);
    }

    if (vol->bitmap_first_cluster == 0 || upcase_first_cluster == 0) {
        sprintf("\033[93m[fs-dbg] first_cl=%u heap_off=%u spc=%u root_lba=%llu bmp_cl=%u up_cl=%u\033[0m\n",
                vol->boot.first_cluster,
                vol->boot.heap_offset,
                vol->sectors_per_cluster,
                (unsigned long long)cluster_to_lba(vol, vol->boot.first_cluster),
                vol->bitmap_first_cluster,
                upcase_first_cluster);
        sprintf("\033[91m[fs] missing bitmap or upcase table, drive is cooked\033[0m\n");
        return -6;
    }

    static uint16_t raw_upcase[4096];
    if (upcase_size > sizeof(raw_upcase)) {
        sprintf("\033[91m[fs] upcase table too chonky for buffer\033[0m\n");
        return -7;
    }

    if (!read_system_file(vol, upcase_first_cluster, upcase_size, raw_upcase)) {
        sprintf("\033[91m[fs] failed to read upcase table from disk\033[0m\n");
        return -8;
    }

    load_upcase(vol->upcase_table, raw_upcase, (uint32_t)(upcase_size / sizeof(uint16_t)));

    sprintf("\033[96m[fs] exfat drive mounted successfully (bmp_cl=%u bmp_sz=%llu up_cl=%u up_sz=%llu)\033[0m\n",
            vol->bitmap_first_cluster,
            (unsigned long long)vol->bitmap_size,
            upcase_first_cluster,
            (unsigned long long)upcase_size);
    return 0;
}

static bool set_bitmap_bit(const exfat_vol *vol, uint32_t cluster, bool used) {
    uint32_t bit_idx    = cluster - 2;
    uint64_t byte_off   = bit_idx / 8;
    uint8_t  bit_in_b   = bit_idx % 8;
    uint64_t sec_idx    = byte_off / vol->bytes_per_sector;
    uint32_t byte_in_s  = (uint32_t)(byte_off % vol->bytes_per_sector);

    uint32_t clusters_to_hop = (uint32_t)(sec_idx / vol->sectors_per_cluster);
    uint32_t sec_in_cluster  = (uint32_t)(sec_idx % vol->sectors_per_cluster);
    uint32_t curr = vol->bitmap_first_cluster;

    for (uint32_t c = 0; c < clusters_to_hop; c++) {
        curr = next_fat_cluster(vol, curr);
        if (curr < 2 || curr > vol->boot.cluster_count + 1) return false;
    }

    uint64_t target_lba = cluster_to_lba(vol, curr) + sec_in_cluster;
    static uint8_t bmp_sec[4096];

    if (disk.read(vol->drive, target_lba, bmp_sec) != 0) return false;

    if (used) bmp_sec[byte_in_s] |=  (1u << bit_in_b);
    else      bmp_sec[byte_in_s] &= ~(1u << bit_in_b);

    sprintf("[fs-log] set_bitmap_bit: cluster=%u used=%d lba=%llu\n",
            cluster, used ? 1 : 0, (unsigned long long)target_lba);
    return disk.write(vol->drive, target_lba, bmp_sec) == 0;
}

static void free_cluster_run(const exfat_vol *vol, uint32_t start_cluster, uint32_t count) {
    sprintf("[fs-log] free_cluster_run: start=%u count=%u\n", start_cluster, count);
    for (uint32_t k = 0; k < count; k++) {
        set_bitmap_bit(vol, start_cluster + k, false);
    }
}

static uint32_t alloc_contiguous_clusters(const exfat_vol *vol, uint32_t count) {
    if (count == 0) return 0;

    uint32_t run_start = 0;
    uint32_t run_len   = 0;
    uint32_t total_clusters = vol->boot.cluster_count;
    uint32_t curr_bmp_cluster = vol->bitmap_first_cluster;
    uint32_t cluster_num = 2;
    static uint8_t bmp_sec[4096];

    sprintf("[fs-log] alloc_contiguous_clusters: count=%u bmp_cl=%u\n",
            count, curr_bmp_cluster);

    while (cluster_num < total_clusters + 2 && curr_bmp_cluster >= 2 && curr_bmp_cluster <= total_clusters + 1) {
        uint64_t base_lba = cluster_to_lba(vol, curr_bmp_cluster);

        for (uint32_t s = 0; s < vol->sectors_per_cluster && cluster_num < total_clusters + 2; s++) {
            if (disk.read(vol->drive, base_lba + s, bmp_sec) != 0) return 0;

            for (uint32_t b = 0; b < vol->bytes_per_sector && cluster_num < total_clusters + 2; b++) {
                uint8_t byte = bmp_sec[b];
                for (uint8_t bit = 0; bit < 8 && cluster_num < total_clusters + 2; bit++, cluster_num++) {
                    if (((byte >> bit) & 1u) == 0) {
                        if (run_len == 0) run_start = cluster_num;
                        run_len++;
                        if (run_len == count) {
                            for (uint32_t k = 0; k < count; k++) {
                                if (!set_bitmap_bit(vol, run_start + k, true)) {
                                    free_cluster_run(vol, run_start, k);
                                    return 0;
                                }
                            }
                            sprintf("[fs-log] alloc_contiguous_clusters: allocated start=%u len=%u\n",
                                    run_start, count);
                            return run_start;
                        }
                    } else {
                        run_len = 0;
                    }
                }
            }
        }
        curr_bmp_cluster = next_fat_cluster(vol, curr_bmp_cluster);
    }
    sprintf("[fs-log] alloc_contiguous_clusters: failed to find %u free clusters\n", count);
    return 0;
}

static void dir_cursor_init(dir_cursor *cur, const exfat_vol *vol, uint32_t first_cluster, bool no_fat_chain) {
    cur->vol = vol;
    cur->curr_cluster = first_cluster;
    cur->curr_sector = 0;
    cur->slot_in_sector = 0;
    cur->no_fat_chain = no_fat_chain;
    cur->sector_loaded = false;
}

static const dir_slot *dir_cursor_next(dir_cursor *cur) {
    const exfat_vol *vol = cur->vol;
    size_t slots_per_sec = vol->bytes_per_sector / 32;

    if (cur->slot_in_sector >= slots_per_sec) {
        cur->slot_in_sector = 0;
        cur->curr_sector++;
        cur->sector_loaded = false;
    }

    if (cur->curr_sector >= vol->sectors_per_cluster) {
        cur->curr_sector = 0;
        cur->curr_cluster = cur->no_fat_chain
            ? (cur->curr_cluster + 1)
            : next_fat_cluster(vol, cur->curr_cluster);
        cur->sector_loaded = false;
    }

    if (cur->curr_cluster < 2 || cur->curr_cluster > vol->boot.cluster_count + 1) {
        return NULL;
    }

    if (!cur->sector_loaded) {
        uint64_t lba = cluster_to_lba(vol, cur->curr_cluster) + cur->curr_sector;
        if (disk.read(vol->drive, lba, cur->sec_buf) != 0) {
            return NULL;
        }
        cur->sector_loaded = true;
    }

    return &((const dir_slot *)cur->sec_buf)[cur->slot_in_sector++];
}

static uint8_t prepare_target_name(const exfat_vol *vol, const char *filename, uint16_t out_utf16[255]) {
    uint8_t len = 0;
    while (filename[len] != '\0' && len < 255) {
        out_utf16[len] = vol->upcase_table[(uint8_t)filename[len]];
        len++;
    }
    return len;
}


// read a file
int read(exfat_vol* vol, char* filename, void *out, size_t max) {
    int output = 0;

    uint16_t utf16_filename[255];

    uint8_t target_length = prepare_target_name(vol, filename, utf16_filename);
    uint16_t target_hash = calc_name_hash(utf16_filename, target_length);
    sprintf("[fs-log] read: name='%s' len=%u hash=0x%04x max=%u\n",
            filename ? filename : "(null)", target_length, target_hash, (unsigned)max);

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, vol->boot.first_cluster, false);

    uint32_t file_first_cluster = 0;
    uint64_t file_size = 0;
    bool no_fat_chain = false;
    bool found = false;

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;
        if ((slot->entry_type & 0x80) == 0) continue;
        if (slot->entry_type != 0x85) continue;

        file_entry f = *(const file_entry *)slot;

        if ((f.attribute & 0x10) != 0 || f.secondary_count < 2) {
            for (uint8_t s = 0; s < f.secondary_count; s++) dir_cursor_next(&cur);
            continue;
        }

        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint8_t remaining_secondaries = f.secondary_count - 1;

        if (ext.name_len == target_length && ext.name_hash == target_hash) {
            uint8_t matched_chars = 0;
            bool name_ok = true;

            while (remaining_secondaries > 0) {
                const dir_slot *name_slot = dir_cursor_next(&cur);
                remaining_secondaries--;
                if (!name_slot || name_slot->entry_type != 0xC1) {
                    name_ok = false;
                    break;
                }

                const filename_entry *fn = (const filename_entry *)name_slot;
                for (uint8_t j = 0; j < 15 && matched_chars < target_length; j++) {
                    if (vol->upcase_table[fn->filename[j]] != utf16_filename[matched_chars]) {
                        name_ok = false;
                    }
                    matched_chars++;
                }
            }

            if (name_ok && matched_chars == target_length) {
                file_first_cluster = ext.first_cluster;
                file_size          = ext.data_length;
                no_fat_chain       = (ext.secondary_flags & 0x02) != 0;
                found              = true;
                break;
            }
        } else {
            while (remaining_secondaries-- > 0) {
                dir_cursor_next(&cur);
            }
        }
    }

    if (!found) {
        sprintf("[fs-log] read: file not found '%s'\n", filename ? filename : "(null)");
        sprintf("file not found");
        return -1;
    }
    sprintf("[fs-log] read: found '%s' first_cl=%u size=%llu no_fat=%d\n",
            filename, file_first_cluster, (unsigned long long)file_size, no_fat_chain ? 1 : 0);
    if (file_size == 0 || file_first_cluster < 2) return 0;

    size_t to_read = (file_size < max) ? (size_t)file_size : max;
    size_t remaining = to_read;
    uint8_t *dst = (uint8_t *)out;
    uint32_t curr = file_first_cluster;
    static uint8_t data_sec[4096];

    while (remaining > 0 && curr >= 2 && curr <= vol->boot.cluster_count + 1) {
        uint64_t base_lba = cluster_to_lba(vol, curr);

        for (uint32_t s = 0; s < vol->sectors_per_cluster && remaining > 0; s++) {
            if (disk.read(vol->drive, base_lba + s, data_sec) != 0) {
                sprintf("[fs-log] read: disk.read error at lba=%llu\n", (unsigned long long)(base_lba + s));
                return -2;
            }

            size_t chunk = (remaining < vol->bytes_per_sector) ? remaining : vol->bytes_per_sector;
            memcpy(dst, data_sec, chunk);
            dst += chunk;
            remaining -= chunk;
            output += (int)chunk;
        }

        if (remaining > 0) {
            curr = no_fat_chain ? (curr + 1) : next_fat_cluster(vol, curr);
        }
    }

    sprintf("[fs-log] read: returning %d bytes\n", output);
    return output;
}

static uint16_t calc_entry_checksum(const void *entry_set, size_t entry_count) {
    const uint8_t *bytes = (const uint8_t *)entry_set;
    size_t total_bytes = entry_count * 32;
    uint16_t checksum = 0;

    for (size_t i = 0; i < total_bytes; i++) {
        if (i == 2 || i == 3) continue;
        checksum = ((checksum << 15) | (checksum >> 1)) + bytes[i];
    }
    return checksum;
}

int write(exfat_vol *vol, const char *filename, const void *data, size_t len) {
    uint16_t up_utf16[255] = {0};
    uint8_t  name_len = 0;

    while (filename[name_len] != '\0' && name_len < 255) {
        uint16_t ch = (uint8_t)filename[name_len];
        up_utf16[name_len] = vol->upcase_table[ch];
        name_len++;
    }
    if (name_len == 0) return -1;

    uint16_t name_hash = calc_name_hash(up_utf16, name_len);
    sprintf("[fs-log] write: name='%s' len=%u hash=0x%04x write_len=%u\n",
            filename, name_len, name_hash, (unsigned)len);

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, vol->boot.first_cluster, false);

    uint64_t ext_lba = 0;
    size_t   ext_slot_idx = 0;
    bool     found = false;

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;
        if ((slot->entry_type & 0x80) == 0) continue;
        if (slot->entry_type != 0x85) continue;

        file_entry f = *(const file_entry *)slot;
        if ((f.attribute & 0x10) != 0 || f.secondary_count < 2) {
            for (uint8_t s = 0; s < f.secondary_count; s++) dir_cursor_next(&cur);
            continue;
        }

        uint64_t cur_ext_lba = cluster_to_lba(vol, cur.curr_cluster) + cur.curr_sector;
        size_t   cur_ext_idx = cur.slot_in_sector;

        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint8_t remaining_secondaries = f.secondary_count - 1;
        if (ext.name_len == name_len && ext.name_hash == name_hash) {
            uint8_t matched = 0;
            bool same = true;
            while (remaining_secondaries > 0) {
                const dir_slot *name_slot = dir_cursor_next(&cur);
                remaining_secondaries--;
                if (!name_slot || name_slot->entry_type != 0xC1) {
                    same = false;
                    break;
                }
                const filename_entry *fn = (const filename_entry *)name_slot;
                for (uint8_t j = 0; j < 15 && matched < name_len; j++) {
                    if (vol->upcase_table[fn->filename[j]] != up_utf16[matched]) {
                        same = false;
                    }
                    matched++;
                }
            }
            if (same && matched == name_len && remaining_secondaries == 0) {
                ext_lba      = cur_ext_lba;
                ext_slot_idx = cur_ext_idx;
                found        = true;
                break;
            }
        } else {
            while (remaining_secondaries-- > 0) {
                dir_cursor_next(&cur);
            }
        }
    }

    if (!found) {
        sprintf("[fs-log] write: target '%s' not found (-8)\n", filename);
        return -8;
    }

    uint32_t clusters_needed = (len == 0) ? 0 : (uint32_t)((len + vol->bytes_per_cluster - 1) / vol->bytes_per_cluster);
    uint32_t first_cluster = 0;

    if (clusters_needed > 0) {
        first_cluster = alloc_contiguous_clusters(vol, clusters_needed);
        if (first_cluster == 0) return -2;

        const uint8_t *src = (const uint8_t *)data;
        size_t remaining = len;
        static uint8_t write_sec[4096];

        for (uint32_t c = 0; c < clusters_needed; c++) {
            uint64_t base_lba = cluster_to_lba(vol, first_cluster + c);

            for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
                memset(write_sec, 0, vol->bytes_per_sector);
                if (remaining > 0) {
                    size_t chunk = (remaining < vol->bytes_per_sector) ? remaining : vol->bytes_per_sector;
                    memcpy(write_sec, src, chunk);
                    src += chunk;
                    remaining -= chunk;
                }
                if (disk.write(vol->drive, base_lba + s, write_sec) != 0) {
                    free_cluster_run(vol, first_cluster, clusters_needed);
                    return -3;
                }
            }
        }
    }

    static uint8_t dir_sec[4096];
    if (disk.read(vol->drive, ext_lba, dir_sec) != 0) {
        if (clusters_needed > 0) free_cluster_run(vol, first_cluster, clusters_needed);
        return -4;
    }

    stream_extension *ext_ptr = &((stream_extension *)dir_sec)[ext_slot_idx];
    ext_ptr->secondary_flags   = (clusters_needed > 0) ? 0x03 : 0x01;
    ext_ptr->first_cluster     = first_cluster;
    ext_ptr->valid_data_length = len;
    ext_ptr->data_length       = len;

    if (disk.write(vol->drive, ext_lba, dir_sec) != 0) {
        if (clusters_needed > 0) free_cluster_run(vol, first_cluster, clusters_needed);
        return -6;
    }

    sprintf("[fs-log] write: wrote %u bytes at cluster %u\n", (unsigned)len, first_cluster);
    return (len > 0x7FFFFFFF) ? 0x7FFFFFFF : (int)len;
}

int create(exfat_vol *vol, const char *filename) {
    uint16_t raw_utf16[255] = {0};
    uint16_t up_utf16[255]  = {0};
    uint8_t  name_len = 0;

    while (filename[name_len] != '\0' && name_len < 255) {
        uint16_t ch = (uint8_t)filename[name_len];
        raw_utf16[name_len] = ch;
        up_utf16[name_len]  = vol->upcase_table[ch];
        name_len++;
    }
    if (name_len == 0) return -1;

    uint16_t name_hash    = calc_name_hash(up_utf16, name_len);
    uint8_t  name_entries = (name_len + 14) / 15;
    uint8_t  total_slots  = 2 + name_entries;

    sprintf("[fs-log] create: name='%s' len=%u slots=%u\n", filename, name_len, total_slots);

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, vol->boot.first_cluster, false);

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;
        if ((slot->entry_type & 0x80) == 0) continue;
        if (slot->entry_type != 0x85) continue;

        file_entry f = *(const file_entry *)slot;
        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint8_t remaining = f.secondary_count - 1;
        if (ext.name_len == name_len && ext.name_hash == name_hash) {
            uint8_t matched = 0;
            bool same = true;
            while (remaining > 0) {
                const dir_slot *name_slot = dir_cursor_next(&cur);
                remaining--;
                if (!name_slot || name_slot->entry_type != 0xC1) { same = false; break; }

                const filename_entry *fn = (const filename_entry *)name_slot;
                for (uint8_t j = 0; j < 15 && matched < name_len; j++) {
                    if (vol->upcase_table[fn->filename[j]] != up_utf16[matched]) same = false;
                    matched++;
                }
            }
            if (same && matched == name_len) {
                sprintf("[fs-log] create: '%s' already exists (-2)\n", filename);
                return -2;
            }
        } else {
            while (remaining-- > 0) dir_cursor_next(&cur);
        }
    }

    static dir_slot bundle[19];
    memset(bundle, 0, sizeof(bundle));

    file_entry *f = (file_entry *)&bundle[0];
    f->entry             = 0x85;
    f->secondary_count   = total_slots - 1;
    f->attribute         = 0x0020;
    f->created_tz_offset = encode_tz(480);
    f->last_modified_tz  = encode_tz(480);

    stream_extension *ext = (stream_extension *)&bundle[1];
    ext->entry             = 0xC0;
    ext->secondary_flags   = 0x01;
    ext->name_len          = name_len;
    ext->name_hash         = name_hash;
    ext->valid_data_length = 0;
    ext->first_cluster     = 0;
    ext->data_length       = 0;

    uint8_t char_idx = 0;
    for (uint8_t e = 0; e < name_entries; e++) {
        filename_entry *fn = (filename_entry *)&bundle[2 + e];
        fn->entry = 0xC1;
        for (uint8_t j = 0; j < 15 && char_idx < name_len; j++) {
            fn->filename[j] = raw_utf16[char_idx++];
        }
    }

    f->checksum = calc_entry_checksum(bundle, total_slots);

    uint32_t dir_cluster   = vol->boot.first_cluster;
    size_t   slots_per_sec = vol->bytes_per_sector / 32;
    uint8_t  free_run      = 0;

    uint64_t slot_lbas[19];
    size_t   slot_offsets[19];
    static uint8_t dir_sec[4096];

    while (dir_cluster >= 2 && dir_cluster <= vol->boot.cluster_count + 1) {
        uint64_t base_lba = cluster_to_lba(vol, dir_cluster);

        for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
            uint64_t lba = base_lba + s;
            if (disk.read(vol->drive, lba, dir_sec) != 0) return -3;

            dir_slot *slots = (dir_slot *)dir_sec;
            for (size_t i = 0; i < slots_per_sec; i++) {
                if ((slots[i].entry_type & 0x80) == 0) {
                    slot_lbas[free_run]    = lba;
                    slot_offsets[free_run] = i;
                    free_run++;

                    if (free_run == total_slots) {
                        for (uint8_t w = 0; w < total_slots; w++) {
                            if (disk.read(vol->drive, slot_lbas[w], dir_sec) != 0) return -4;
                            ((dir_slot *)dir_sec)[slot_offsets[w]] = bundle[w];
                            if (disk.write(vol->drive, slot_lbas[w], dir_sec) != 0) return -5;
                        }
                        sprintf("[fs-log] create: created '%s' at lba=%llu slot=%u\n",
                                filename, (unsigned long long)slot_lbas[0], (unsigned)slot_offsets[0]);
                        return 0;
                    }
                } else {
                    free_run = 0;
                }
            }
        }
        dir_cluster = next_fat_cluster(vol, dir_cluster);
    }

    sprintf("[fs-log] create: root dir full (-6)\n");
    return -6;
}

static int str_eq_exfat(const exfat_vol *vol, const char *a, const char *b) {
    while (*a && *b) {
        uint16_t ua = vol->upcase_table[(uint8_t)*a];
        uint16_t ub = vol->upcase_table[(uint8_t)*b];
        if (ua != ub) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

int find_file(exfat_vol *vol, uint32_t dir_start_cluster, bool no_fat_chain,
              const char *target_name, file_entry *out_file, stream_extension *out_ext) {
    uint32_t dir_cluster   = dir_start_cluster;
    size_t   slots_per_sec = vol->bytes_per_sector / 32;

    static uint8_t  dir_sec[4096];
    static dir_slot bundle[19];
    uint8_t collected      = 0;
    uint8_t expected_slots = 0;
    char    name_buf[256];

    while (dir_cluster >= 2 && dir_cluster <= vol->boot.cluster_count + 1) {
        uint64_t base_lba = cluster_to_lba(vol, dir_cluster);

        for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
            if (disk.read(vol->drive, base_lba + s, dir_sec) != 0) return -1;

            dir_slot *slots = (dir_slot *)dir_sec;
            for (size_t i = 0; i < slots_per_sec; i++) {
                uint8_t type = slots[i].entry_type;

                if (type == 0x00) {
                    return -1;
                }

                if (collected > 0) {
                    if ((type & 0x80) == 0) {
                        collected      = 0;
                        expected_slots = 0;
                        continue;
                    }

                    if (collected < 19) {
                        bundle[collected] = slots[i];
                    }
                    collected++;

                    if (collected == expected_slots) {
                        file_entry       *f   = (file_entry *)&bundle[0];
                        stream_extension *ext = (stream_extension *)&bundle[1];

                        if (ext->entry == 0xC0) {
                            uint8_t char_idx     = 0;
                            uint8_t name_entries = (ext->name_len + 14) / 15;

                            for (uint8_t e = 0; e < name_entries && (2 + e) < expected_slots; e++) {
                                filename_entry *fn = (filename_entry *)&bundle[2 + e];
                                if (fn->entry != 0xC1) break;

                                for (uint8_t j = 0; j < 15 && char_idx < ext->name_len; j++) {
                                    uint16_t ch = fn->filename[j];
                                    name_buf[char_idx++] = (ch < 0x80) ? (char)ch : '?';
                                }
                            }
                            name_buf[char_idx] = '\0';

                            if (str_eq_exfat(vol, name_buf, target_name)) {
                                if (out_file) *out_file = *f;
                                if (out_ext)  *out_ext  = *ext;
                                return 0;
                            }
                        }

                        collected      = 0;
                        expected_slots = 0;
                    }
                    continue;
                }

                if (type == 0x85) {
                    file_entry *f = (file_entry *)&slots[i];
                    if (f->secondary_count >= 2 && f->secondary_count <= 18) {
                        bundle[0]      = slots[i];
                        expected_slots = 1 + f->secondary_count;
                        collected      = 1;
                    }
                }
            }
        }

        dir_cluster = no_fat_chain ? (dir_cluster + 1) : next_fat_cluster(vol, dir_cluster);
    }

    return -1;
}

static int resolve_dir(exfat_vol *vol, const char *path, uint32_t *out_cluster, bool *out_no_fat_chain) {
    uint32_t curr_cluster = vol->boot.first_cluster;
    bool     curr_no_fat  = false;

    if (!path || path[0] == '\0' || (path[0] == '/' && path[1] == '\0')) {
        *out_cluster      = curr_cluster;
        *out_no_fat_chain = curr_no_fat;
        return 0;
    }

    char part[256];
    const char *p = path;

    while (*p) {
        while (*p == '/') p++;
        if (*p == '\0') break;

        size_t len = 0;
        while (*p && *p != '/' && len < 255) {
            part[len++] = *p++;
        }
        part[len] = '\0';

        file_entry       fe;
        stream_extension ext;
        if (find_file(vol, curr_cluster, curr_no_fat, part, &fe, &ext) != 0) {
            return -1;
        }

        if (!(fe.attribute & 0x0010)) {
            return -1;
        }

        curr_cluster = ext.first_cluster;
        curr_no_fat  = (ext.secondary_flags & 0x02) != 0;
    }

    *out_cluster      = curr_cluster;
    *out_no_fat_chain = curr_no_fat;
    return 0;
}

int list_dir(exfat_vol *vol, const char *dir_path, file *out_entries, size_t max_entries) {
    uint32_t dir_cluster;
    bool     no_fat_chain;

    if (resolve_dir(vol, dir_path, &dir_cluster, &no_fat_chain) != 0) {
        return -1;
    }

    size_t slots_per_sec = vol->bytes_per_sector / 32;
    size_t found_count   = 0;

    static uint8_t  dir_sec[4096];
    static dir_slot bundle[19];
    uint8_t collected      = 0;
    uint8_t expected_slots = 0;

    while (dir_cluster >= 2 && dir_cluster <= vol->boot.cluster_count + 1) {
        uint64_t base_lba = cluster_to_lba(vol, dir_cluster);

        for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
            if (disk.read(vol->drive, base_lba + s, dir_sec) != 0) return -1;

            dir_slot *slots = (dir_slot *)dir_sec;
            for (size_t i = 0; i < slots_per_sec; i++) {
                uint8_t type = slots[i].entry_type;

                if (type == 0x00) {
                    return (int)found_count;
                }

                if (collected > 0) {
                    if ((type & 0x80) == 0) {
                        collected      = 0;
                        expected_slots = 0;
                        continue;
                    }

                    if (collected < 19) {
                        bundle[collected] = slots[i];
                    }
                    collected++;

                    if (collected == expected_slots) {
                        file_entry       *f   = (file_entry *)&bundle[0];
                        stream_extension *ext = (stream_extension *)&bundle[1];

                        if (ext->entry == 0xC0 && found_count < max_entries) {
                            out_entries[found_count].size = ext->data_length;
                            out_entries[found_count].attr = f->attribute;

                            uint8_t char_idx     = 0;
                            uint8_t name_entries = (ext->name_len + 14) / 15;

                            for (uint8_t e = 0; e < name_entries && (2 + e) < expected_slots; e++) {
                                filename_entry *fn = (filename_entry *)&bundle[2 + e];
                                if (fn->entry != 0xC1) break;

                                for (uint8_t j = 0; j < 15 && char_idx < ext->name_len; j++) {
                                    uint16_t ch = fn->filename[j];
                                    out_entries[found_count].name[char_idx++] = (ch < 0x80) ? (char)ch : '?';
                                }
                            }
                            out_entries[found_count].name[char_idx] = '\0';
                            found_count++;
                        }

                        collected      = 0;
                        expected_slots = 0;
                    }
                    continue;
                }

                if (type == 0x85) {
                    file_entry *f = (file_entry *)&slots[i];
                    if (f->secondary_count >= 2 && f->secondary_count <= 18) {
                        bundle[0]      = slots[i];
                        expected_slots = 1 + f->secondary_count;
                        collected      = 1;
                    }
                }
            }
        }

        dir_cluster = no_fat_chain ? (dir_cluster + 1) : next_fat_cluster(vol, dir_cluster);
    }

    return (int)found_count;
}

// deletes a file from the root dir and frees its bitmap clusters
// -1 empty filename, -2 not found, -3/-4/-5 sata error
int delete(exfat_vol *vol, const char *filename) {
    uint16_t up_utf16[255] = {0};
    uint8_t  name_len = 0;

    while (filename[name_len] != '\0' && name_len < 255) {
        uint16_t ch = (uint8_t)filename[name_len];
        up_utf16[name_len] = vol->upcase_table[ch];
        name_len++;
    }
    if (name_len == 0) return -1;

    uint16_t name_hash = calc_name_hash(up_utf16, name_len);

    // scan the root dir and track the LBA + slot index of every entry in the matching bundle
    static dir_cursor cur;
    dir_cursor_init(&cur, vol, vol->boot.first_cluster, false);

    uint64_t slot_lbas[19];
    size_t   slot_offsets[19];
    uint8_t  bundle_len = 0;

    uint32_t file_first_cluster = 0;
    uint64_t file_size          = 0;
    bool     no_fat_chain       = false;
    bool     found              = false;

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;             // hit end of directory, stop
        if ((slot->entry_type & 0x80) == 0) continue;    // deleted slot, skip
        if (slot->entry_type != 0x85) continue;          // system/secondary entry, skip

        uint64_t f_lba = cluster_to_lba(vol, cur.curr_cluster) + cur.curr_sector;
        size_t   f_idx = cur.slot_in_sector - 1;
        file_entry f = *(const file_entry *)slot;

        // skip directories (bit 4) or invalid secondary counts
        if ((f.attribute & 0x10) != 0 || f.secondary_count < 2 || f.secondary_count > 18) {
            for (uint8_t s = 0; s < f.secondary_count; s++) dir_cursor_next(&cur);
            continue;
        }

        uint64_t ext_lba = cluster_to_lba(vol, cur.curr_cluster) + cur.curr_sector;
        size_t   ext_idx = cur.slot_in_sector;
        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint64_t name_lbas[17];
        size_t   name_idxs[17];
        uint8_t  saved_names = 0;
        uint8_t  remaining_secondaries = f.secondary_count - 1;

        if (ext.name_len == name_len && ext.name_hash == name_hash) {
            uint8_t matched = 0;
            bool name_ok = true;

            while (remaining_secondaries > 0) {
                uint64_t n_lba = cluster_to_lba(vol, cur.curr_cluster) + cur.curr_sector;
                size_t   n_idx = cur.slot_in_sector;
                const dir_slot *name_slot = dir_cursor_next(&cur);
                remaining_secondaries--;

                if (!name_slot || name_slot->entry_type != 0xC1) {
                    name_ok = false;
                    break;
                }

                if (saved_names < 17) {
                    name_lbas[saved_names] = n_lba;
                    name_idxs[saved_names] = n_idx;
                    saved_names++;
                }

                const filename_entry *fn = (const filename_entry *)name_slot;
                for (uint8_t j = 0; j < 15 && matched < name_len; j++) {
                    if (vol->upcase_table[fn->filename[j]] != up_utf16[matched]) {
                        name_ok = false;
                    }
                    matched++;
                }
            }

            if (name_ok && matched == name_len && remaining_secondaries == 0) {
                bundle_len = 0;
                slot_lbas[bundle_len]    = f_lba;
                slot_offsets[bundle_len] = f_idx;
                bundle_len++;

                slot_lbas[bundle_len]    = ext_lba;
                slot_offsets[bundle_len] = ext_idx;
                bundle_len++;

                for (uint8_t k = 0; k < saved_names; k++) {
                    slot_lbas[bundle_len]    = name_lbas[k];
                    slot_offsets[bundle_len] = name_idxs[k];
                    bundle_len++;
                }

                file_first_cluster = ext.first_cluster;
                file_size          = ext.data_length;
                no_fat_chain       = (ext.secondary_flags & 0x02) != 0;
                found              = true;
                break;
            }
        } else {
            while (remaining_secondaries-- > 0) {
                dir_cursor_next(&cur);
            }
        }
    }

    if (!found) return -2;

    // mark every slot in the entry bundle as deleted by clearing bit 7 of entry_type
    static uint8_t dir_sec[4096];
    for (uint8_t w = 0; w < bundle_len; w++) {
        if (disk.read(vol->drive, slot_lbas[w], dir_sec) != 0) return -3;
        dir_slot *slots = (dir_slot *)dir_sec;
        slots[slot_offsets[w]].entry_type &= (uint8_t)~0x80;
        if (disk.write(vol->drive, slot_lbas[w], dir_sec) != 0) return -4;
    }

    // free allocated clusters in the bitmap if the file had data
    if (file_size > 0 && file_first_cluster >= 2) {
        uint32_t cluster_count = (uint32_t)((file_size + vol->bytes_per_cluster - 1) / vol->bytes_per_cluster);
        if (no_fat_chain) {
            for (uint32_t c = 0; c < cluster_count; c++) {
                if (!set_bitmap_bit(vol, file_first_cluster + c, false)) return -5;
            }
        } else {
            uint32_t curr = file_first_cluster;
            for (uint32_t c = 0; c < cluster_count && curr >= 2 && curr <= vol->boot.cluster_count + 1; c++) {
                uint32_t next = next_fat_cluster(vol, curr);
                if (!set_bitmap_bit(vol, curr, false)) return -5;
                curr = next;
            }
        }
    }

    return 0;
}

bool exists(exfat_vol *vol, const char *filename) {
    if (!vol || !filename || filename[0] == '\0') return false;

    uint16_t utf16_filename[255];
    uint8_t target_length = prepare_target_name(vol, filename, utf16_filename);
    uint16_t target_hash  = calc_name_hash(utf16_filename, target_length);

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, vol->boot.first_cluster, false);

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;          // end of directory
        if ((slot->entry_type & 0x80) == 0) continue; // deleted entry
        if (slot->entry_type != 0x85) continue;       // non-file/dir entry

        file_entry f = *(const file_entry *)slot;
        if (f.secondary_count < 2) {
            for (uint8_t s = 0; s < f.secondary_count; s++) dir_cursor_next(&cur);
            continue;
        }

        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint8_t remaining_secondaries = f.secondary_count - 1;

        if (ext.name_len == target_length && ext.name_hash == target_hash) {
            uint8_t matched_chars = 0;
            bool name_ok = true;

            while (remaining_secondaries > 0) {
                const dir_slot *name_slot = dir_cursor_next(&cur);
                remaining_secondaries--;
                if (!name_slot || name_slot->entry_type != 0xC1) {
                    name_ok = false;
                    break;
                }

                const filename_entry *fn = (const filename_entry *)name_slot;
                for (uint8_t j = 0; j < 15 && matched_chars < target_length; j++) {
                    if (vol->upcase_table[fn->filename[j]] != utf16_filename[matched_chars]) {
                        name_ok = false;
                    }
                    matched_chars++;
                }
            }

            if (name_ok && matched_chars == target_length) {
                return true;
            }
        } else {
            while (remaining_secondaries-- > 0) {
                dir_cursor_next(&cur);
            }
        }
    }

    return false;
}

int append(exfat_vol *vol, const char *filename, const void *data, size_t len) {
    if (!vol || !filename || !data || len == 0) return 0;

    uint16_t up_utf16[255] = {0};
    uint8_t name_len = 0;

    while (filename[name_len] != '\0' && name_len < 255) {
        uint16_t ch = (uint8_t)filename[name_len];
        up_utf16[name_len] = vol->upcase_table[ch];
        name_len++;
    }
    if (name_len == 0) return -1;

    uint16_t name_hash = calc_name_hash(up_utf16, name_len);
    sprintf("[fs-log] append: name='%s' len=%u hash=0x%04x\n",
            filename, name_len, name_hash, (unsigned)len);

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, vol->boot.first_cluster, false);

    uint64_t ext_lba = 0;
    size_t ext_slot_idx = 0;
    uint32_t old_cluster = 0;
    uint64_t old_len = 0;
    bool found = false;

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;
        if ((slot->entry_type & 0x80) == 0) continue;
        if (slot->entry_type != 0x85) continue;

        file_entry f = *(const file_entry *)slot;
        if ((f.attribute & 0x10) != 0 || f.secondary_count < 2) {
            for (uint8_t s = 0; s < f.secondary_count; s++) dir_cursor_next(&cur);
            continue;
        }

        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;

        uint64_t cur_ext_lba = cluster_to_lba(vol, cur.curr_cluster) + cur.curr_sector;
        size_t cur_ext_idx = (cur.slot_in_sector > 0) ? (cur.slot_in_sector - 1) : 0;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint8_t remaining_secondaries = f.secondary_count - 1;
        if (ext.name_len == name_len && ext.name_hash == name_hash) {
            uint8_t matched = 0;
            bool same = true;
            while (remaining_secondaries > 0) {
                const dir_slot *name_slot = dir_cursor_next(&cur);
                remaining_secondaries--;
                if (!name_slot || name_slot->entry_type != 0xC1) {
                    same = false;
                    break;
                }
                const filename_entry *fn = (const filename_entry *)name_slot;
                for (uint8_t j = 0; j < 15 && matched < name_len; j++) {
                    if (vol->upcase_table[fn->filename[j]] != up_utf16[matched]) {
                        same = false;
                    }
                    matched++;
                }
            }
            if (same && matched == name_len && remaining_secondaries == 0) {
                ext_lba      = cur_ext_lba;
                ext_slot_idx = cur_ext_idx;
                old_cluster  = ext.first_cluster;
                old_len      = ext.data_length;
                found        = true;
                break;
            }
        } else {
            while (remaining_secondaries-- > 0) {
                dir_cursor_next(&cur);
            }
        }
    }

    if (!found) {
        sprintf("[fs-log] append: target '%s' not found (-8)\n", filename);
        return -8;
    }

    size_t read_cap = (old_len > 0 && old_cluster >= 2 && old_len <= (size_t)-1)
                      ? (size_t)old_len
                      : 0;
    size_t alloc_cap = read_cap + len;
    if (alloc_cap == 0) return 0;

    uint8_t *app_buf = (uint8_t *)kmalloc(alloc_cap);
    if (!app_buf) return -2;

    size_t total_len = 0;

    if (read_cap > 0) {
        int existing = read(vol, (char *)filename, app_buf, read_cap);
        if (existing > 0) {
            size_t raw_len = ((size_t)existing < read_cap) ? (size_t)existing : read_cap;
            // Stop at the first '\0' marking the end of existing file data
            while (total_len < raw_len && app_buf[total_len] != '\0') {
                total_len++;
            }
        }
    }

    const uint8_t *src = (const uint8_t *)data;
    memcpy(app_buf + total_len, src, len);
    total_len += len;

    // Also stop before any trailing '\0' in the appended data if callers pass a NUL-terminated string
    while (total_len > 0 && app_buf[total_len - 1] == '\0') {
        total_len--;
    }

    if (total_len == 0) {
        kfree(app_buf);
        return 0;
    }

    uint32_t clusters_needed = (uint32_t)((total_len + vol->bytes_per_cluster - 1) / vol->bytes_per_cluster);
    uint32_t first_cluster = alloc_contiguous_clusters(vol, clusters_needed);
    if (first_cluster == 0) {
        kfree(app_buf);
        return -2;
    }

    const uint8_t *wsrc = app_buf;
    size_t remaining = total_len;
    static uint8_t write_sec[4096];

    for (uint32_t c = 0; c < clusters_needed; c++) {
        uint64_t base_lba = cluster_to_lba(vol, first_cluster + c);
        for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
            memset(write_sec, 0, vol->bytes_per_sector);
            if (remaining > 0) {
                size_t chunk = (remaining < vol->bytes_per_sector) ? remaining : vol->bytes_per_sector;
                memcpy(write_sec, wsrc, chunk);
                wsrc += chunk;
                remaining -= chunk;
            }
            if (disk.write(vol->drive, base_lba + s, write_sec) != 0) {
                free_cluster_run(vol, first_cluster, clusters_needed);
                kfree(app_buf);
                return -3;
            }
        }
    }

    kfree(app_buf);

    static uint8_t dir_sec[4096];
    if (disk.read(vol->drive, ext_lba, dir_sec) != 0) {
        free_cluster_run(vol, first_cluster, clusters_needed);
        return -4;
    }

    stream_extension *ext_ptr = &((stream_extension *)dir_sec)[ext_slot_idx];
    ext_ptr->secondary_flags   = 0x03;
    ext_ptr->first_cluster     = first_cluster;
    ext_ptr->valid_data_length = total_len;
    ext_ptr->data_length       = total_len;

    if (disk.write(vol->drive, ext_lba, dir_sec) != 0) {
        free_cluster_run(vol, first_cluster, clusters_needed);
        return -6;
    }

    sprintf("[fs-log] append: total %u bytes at cluster %u\n", (unsigned)total_len, first_cluster);
    return (int)len;
}

typedef struct {
    bool found;
    bool is_dir;
    uint32_t first_cluster;
    uint64_t data_length;
    bool no_fat_chain;
} exfat_path_hit;

static uint32_t g_cwd_cluster = 0;
static bool g_cwd_no_fat = false;

static uint32_t get_cwd_cluster(const exfat_vol *vol) {
    if (g_cwd_cluster >= 2) return g_cwd_cluster;
    return vol->boot.first_cluster;
}

static bool get_cwd_no_fat(void) {
    return g_cwd_no_fat;
}

static void set_cwd(const exfat_vol *vol, uint32_t cluster, bool no_fat) {
    (void)vol;
    g_cwd_cluster = cluster;
    g_cwd_no_fat = no_fat;
}

static bool find_child_in_cluster(const exfat_vol *vol, uint32_t dir_cluster, bool dir_no_fat,
                                  const char *name, size_t name_len, exfat_path_hit *out) {
    memset(out, 0, sizeof(*out));
    if (name_len == 0 || name_len > 255) return false;

    uint16_t up_utf16[255] = {0};
    for (size_t i = 0; i < name_len; i++) {
        up_utf16[i] = vol->upcase_table[(uint8_t)name[i]];
    }
    uint16_t target_hash = calc_name_hash(up_utf16, (uint8_t)name_len);

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, dir_cluster, dir_no_fat);

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) break;
        if ((slot->entry_type & 0x80) == 0 || slot->entry_type != 0x85) continue;

        file_entry f = *(const file_entry *)slot;
        if (f.secondary_count < 2) {
            for (uint8_t s = 0; s < f.secondary_count; s++) dir_cursor_next(&cur);
            continue;
        }

        const dir_slot *ext_slot = dir_cursor_next(&cur);
        if (!ext_slot || ext_slot->entry_type != 0xC0) break;
        stream_extension ext = *(const stream_extension *)ext_slot;

        uint8_t remaining = f.secondary_count - 1;
        if (ext.name_len == name_len && ext.name_hash == target_hash) {
            uint8_t matched = 0;
            bool same = true;
            while (remaining > 0) {
                const dir_slot *ns = dir_cursor_next(&cur);
                remaining--;
                if (!ns || ns->entry_type != 0xC1) { same = false; break; }
                const filename_entry *fn = (const filename_entry *)ns;
                for (uint8_t j = 0; j < 15 && matched < name_len; j++) {
                    if (vol->upcase_table[fn->filename[j]] != up_utf16[matched]) same = false;
                    matched++;
                }
            }
            if (same && matched == name_len && remaining == 0) {
                out->found = true;
                out->is_dir = (f.attribute & 0x10) != 0;
                out->first_cluster = ext.first_cluster;
                out->data_length = ext.data_length;
                out->no_fat_chain = (ext.secondary_flags & 0x02) != 0;
                return true;
            }
        } else {
            while (remaining-- > 0) dir_cursor_next(&cur);
        }
    }
    return false;
}

static int walk_to_parent(const exfat_vol *vol, const char *path,
                          uint32_t *out_parent_cl, bool *out_parent_nofat,
                          const char **out_leaf, size_t *out_leaf_len,
                          exfat_path_hit *out_leaf_hit) {
    if (!vol || !path || path[0] == '\0') return -1;

    uint32_t curr_cl = (path[0] == '/') ? vol->boot.first_cluster : get_cwd_cluster(vol);
    bool curr_nofat = (path[0] == '/') ? false : get_cwd_no_fat();
    const char *p = path;

    while (*p == '/') p++;
    if (*p == '\0') return -1;

    while (true) {
        const char *seg = p;
        while (*p != '\0' && *p != '/') p++;
        size_t seg_len = (size_t)(p - seg);

        const char *next_p = p;
        while (*next_p == '/') next_p++;

        if (*next_p == '\0') {
            *out_parent_cl = curr_cl;
            *out_parent_nofat = curr_nofat;
            *out_leaf = seg;
            *out_leaf_len = seg_len;
            if (out_leaf_hit) {
                find_child_in_cluster(vol, curr_cl, curr_nofat, seg, seg_len, out_leaf_hit);
            }
            return 0;
        }

        exfat_path_hit step;
        if (!find_child_in_cluster(vol, curr_cl, curr_nofat, seg, seg_len, &step) || !step.is_dir) {
            return -2;
        }
        curr_cl = step.first_cluster;
        curr_nofat = step.no_fat_chain;
        p = next_p;
    }
}

static int write_slot_bundle_to_dir(const exfat_vol *vol, uint32_t dir_cl, bool dir_nofat,
                                    const dir_slot *bundle, uint8_t total_slots) {
    if (!vol || !bundle || total_slots == 0 || dir_cl < 2) return -1;

    static dir_cursor cur;
    dir_cursor_init(&cur, vol, dir_cl, dir_nofat);

    uint32_t run_c = 0, run_s = 0;
    size_t run_i = 0;
    uint8_t run_n = 0;
    size_t slots_per_sec = vol->bytes_per_sector / 32;
    if (slots_per_sec == 0 || vol->bytes_per_sector > 4096) return -1;

    static uint8_t sec_buf[4096];

    const dir_slot *slot;
    while ((slot = dir_cursor_next(&cur)) != NULL) {
        if (slot->entry_type == 0x00) {
            break;
        }

        if ((slot->entry_type & 0x80) == 0) {
            if (run_n == 0) {
                run_c = cur.curr_cluster;
                run_s = cur.curr_sector;
                run_i = cur.slot_in_sector - 1;
            }
            run_n++;

            if (run_n == total_slots) {
                uint32_t c = run_c, s = run_s;
                size_t idx = run_i;
                for (uint8_t k = 0; k < total_slots; k++) {
                    if (idx >= slots_per_sec) {
                        idx = 0;
                        s++;
                        if (s >= vol->sectors_per_cluster) {
                            s = 0;
                            c = dir_nofat ? (c + 1) : next_fat_cluster(vol, c);
                            if (c < 2) return -5;
                        }
                    }
                    uint64_t lba = cluster_to_lba(vol, c) + s;
                    if (disk.read(vol->drive, lba, sec_buf) != 0) return -5;
                    ((dir_slot *)sec_buf)[idx] = bundle[k];
                    if (disk.write(vol->drive, lba, sec_buf) != 0) return -6;
                    idx++;
                }
                return 0;
            }
        } else {
            run_n = 0;
        }
    }

    return -7;
}

int mkdir(exfat_vol *vol, const char *path) {
    uint32_t parent_cl = 0;
    bool parent_nofat = false;
    const char *leaf = NULL;
    size_t leaf_len = 0;
    exfat_path_hit existing;

    if (walk_to_parent(vol, path, &parent_cl, &parent_nofat, &leaf, &leaf_len, &existing) != 0) {
        return -1;
    }
    if (leaf_len == 0 || leaf_len > 255) return -1;
    if (existing.found) return -2;

    uint16_t raw_utf16[255] = {0};
    uint16_t up_utf16[255] = {0};
    for (size_t i = 0; i < leaf_len; i++) {
        uint16_t ch = (uint8_t)leaf[i];
        raw_utf16[i] = ch;
        up_utf16[i] = vol->upcase_table[ch];
    }

    uint32_t dir_cluster = alloc_contiguous_clusters(vol, 1);
    if (dir_cluster < 2) return -3;

    static uint8_t zero_sec[4096];
    memset(zero_sec, 0, sizeof(zero_sec));
    uint64_t base_lba = cluster_to_lba(vol, dir_cluster);
    for (uint32_t s = 0; s < vol->sectors_per_cluster; s++) {
        if (disk.write(vol->drive, base_lba + s, zero_sec) != 0) {
            free_cluster_run(vol, dir_cluster, 1);
            return -3;
        }
    }

    uint16_t name_hash = calc_name_hash(up_utf16, (uint8_t)leaf_len);
    uint8_t name_entries = (uint8_t)((leaf_len + 14) / 15);
    uint8_t total_slots = (uint8_t)(2 + name_entries);

    static dir_slot bundle[19];
    memset(bundle, 0, sizeof(bundle));

    file_entry *f = (file_entry *)&bundle[0];
    f->entry = 0x85;
    f->secondary_count = (uint8_t)(total_slots - 1);
    f->attribute = 0x0010;
    f->created_tz_offset = encode_tz(480);
    f->last_modified_tz = encode_tz(480);

    stream_extension *ext = (stream_extension *)&bundle[1];
    ext->entry = 0xC0;
    ext->secondary_flags = 0x01;
    ext->name_len = (uint8_t)leaf_len;
    ext->name_hash = name_hash;
    ext->valid_data_length = 0;
    ext->first_cluster = dir_cluster;
    ext->data_length = vol->bytes_per_cluster;

    size_t char_idx = 0;
    for (uint8_t e = 0; e < name_entries; e++) {
        filename_entry *fn = (filename_entry *)&bundle[2 + e];
        fn->entry = 0xC1;
        for (uint8_t j = 0; j < 15 && char_idx < leaf_len; j++) {
            fn->filename[j] = raw_utf16[char_idx++];
        }
    }

    f->checksum = calc_entry_checksum(bundle, total_slots);

    int rc = write_slot_bundle_to_dir(vol, parent_cl, parent_nofat, bundle, total_slots);
    if (rc != 0) {
        free_cluster_run(vol, dir_cluster, 1);
        return rc;
    }
    return 0;
}

int chdir(exfat_vol *vol, const char *path) {
    if (!vol || !path) return -1;

    const char *p = path;
    while (*p == '/') p++;
    if (*p == '\0' && path[0] == '/') {
        set_cwd(vol, vol->boot.first_cluster, false);
        return 0;
    }

    uint32_t parent_cl = 0;
    bool parent_nofat = false;
    const char *leaf = NULL;
    size_t leaf_len = 0;
    exfat_path_hit hit;

    if (walk_to_parent(vol, path, &parent_cl, &parent_nofat, &leaf, &leaf_len, &hit) != 0) {
        return -1;
    }
    if (!hit.found || !hit.is_dir || hit.first_cluster < 2) {
        return -1;
    }

    set_cwd(vol, hit.first_cluster, hit.no_fat_chain);
    return 0;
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