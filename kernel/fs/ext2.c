#include <dogeio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const char *find_last_slash(const char *s) {
    const char *last = NULL;
    for (const char *cur = s; *cur != '\0'; cur++) {
        if (*cur == '/') {
            last = cur;
        }
    }
    return last;
}

static int read_sectors(uint8_t drive_id, uint64_t lba, uint32_t count, void *dst) {
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0; i < count; i++) {
        if (disk.read(drive_id, lba + i, p + (uint64_t)i * SECTOR_SIZE) < 0)
            return -1;
    }
    return 0;
}

static int write_sectors(uint8_t drive_id, uint64_t lba, uint32_t count, const void *src) {
    const uint8_t *p = (const uint8_t *)src;
    for (uint32_t i = 0; i < count; i++) {
        if (disk.write(drive_id, lba + i, p + (uint64_t)i * SECTOR_SIZE) < 0)
            return -1;
    }
    return 0;
}

static int read_block(ext2_fs_t *fs, uint32_t block_num, void *buf) {
    if (!fs || !fs->mounted || block_num == 0 || fs->block_size > MAX_BLOCK_BYTES)
        return -1;
    uint32_t spb = fs->block_size / SECTOR_SIZE;
    uint64_t lba = fs->part_lba + (uint64_t)block_num * spb;
    return read_sectors(fs->drive_id, lba, spb, buf);
}

static int write_block(ext2_fs_t *fs, uint32_t block_num, const void *buf) {
    if (!fs || !fs->mounted || block_num == 0 || fs->block_size > MAX_BLOCK_BYTES)
        return -1;
    uint32_t spb = fs->block_size / SECTOR_SIZE;
    uint64_t lba = fs->part_lba + (uint64_t)block_num * spb;
    return write_sectors(fs->drive_id, lba, spb, buf);
}

static int sync_sb(ext2_fs_t *fs) {
    if (!fs || !fs->mounted) return -1;
    uint8_t buf[1024];
    uint64_t sb_lba = fs->part_lba + 2;
    if (read_sectors(fs->drive_id, sb_lba, 2, buf) < 0)
        return -1;
    memcpy(buf, &fs->sb, sizeof(ext2_superblock_t));
    return write_sectors(fs->drive_id, sb_lba, 2, buf);
}

static int read_bgd(ext2_fs_t *fs, uint32_t group, ext2_group_desc_t *out_bgd) {
    if (group >= fs->group_count)
        return -1;
    uint8_t blk[MAX_BLOCK_BYTES];
    uint32_t bgd_per_block = fs->block_size / sizeof(ext2_group_desc_t);
    uint32_t target_blk = fs->bgd_block + (group / bgd_per_block);
    uint32_t idx = group % bgd_per_block;
    if (read_block(fs, target_blk, blk) < 0)
        return -1;
    *out_bgd = ((ext2_group_desc_t *)blk)[idx];
    return 0;
}

static int write_bgd(ext2_fs_t *fs, uint32_t group, const ext2_group_desc_t *bgd) {
    if (group >= fs->group_count)
        return -1;
    uint8_t blk[MAX_BLOCK_BYTES];
    uint32_t bgd_per_block = fs->block_size / sizeof(ext2_group_desc_t);
    uint32_t target_blk = fs->bgd_block + (group / bgd_per_block);
    uint32_t idx = group % bgd_per_block;
    if (read_block(fs, target_blk, blk) < 0)
        return -1;
    ((ext2_group_desc_t *)blk)[idx] = *bgd;
    return write_block(fs, target_blk, blk);
}

static int read_inode(ext2_fs_t *fs, uint32_t ino, ext2_inode_t *out) {
    if (!fs || !fs->mounted || ino == 0 || ino > fs->sb.inodes_count)
        return -1;
    uint32_t group = (ino - 1) / fs->sb.inodes_per_group;
    uint32_t index = (ino - 1) % fs->sb.inodes_per_group;

    ext2_group_desc_t bgd;
    if (read_bgd(fs, group, &bgd) < 0)
        return -1;

    uint64_t byte_off = (uint64_t)index * fs->inode_size;
    uint32_t blk_off = (uint32_t)(byte_off / fs->block_size);
    uint32_t in_blk = (uint32_t)(byte_off % fs->block_size);

    uint8_t blk[MAX_BLOCK_BYTES];
    if (read_block(fs, bgd.inode_table + blk_off, blk) < 0)
        return -1;

    memcpy(out, blk + in_blk, sizeof(ext2_inode_t));
    return 0;
}

static int write_inode(ext2_fs_t *fs, uint32_t ino, const ext2_inode_t *in) {
    if (!fs || !fs->mounted || ino == 0 || ino > fs->sb.inodes_count)
        return -1;
    uint32_t group = (ino - 1) / fs->sb.inodes_per_group;
    uint32_t index = (ino - 1) % fs->sb.inodes_per_group;

    ext2_group_desc_t bgd;
    if (read_bgd(fs, group, &bgd) < 0)
        return -1;

    uint64_t byte_off = (uint64_t)index * fs->inode_size;
    uint32_t blk_off = (uint32_t)(byte_off / fs->block_size);
    uint32_t in_blk = (uint32_t)(byte_off % fs->block_size);

    uint8_t blk[MAX_BLOCK_BYTES];
    if (read_block(fs, bgd.inode_table + blk_off, blk) < 0)
        return -1;

    memcpy(blk + in_blk, in, sizeof(ext2_inode_t));
    return write_block(fs, bgd.inode_table + blk_off, blk);
}

static uint32_t alloc_block(ext2_fs_t *fs) {
    uint8_t bmp[MAX_BLOCK_BYTES];
    for (uint32_t g = 0; g < fs->group_count; g++) {
        ext2_group_desc_t bgd;
        if (read_bgd(fs, g, &bgd) < 0 || bgd.free_blocks_count == 0)
            continue;
        if (read_block(fs, bgd.block_bitmap, bmp) < 0)
            return 0;
        uint32_t bits = fs->block_size * 8;
        for (uint32_t b = 0; b < bits; b++) {
            uint32_t byte_i = b / 8;
            uint8_t mask = (uint8_t)(1u << (b % 8));
            if (!(bmp[byte_i] & mask)) {
                bmp[byte_i] |= mask;
                if (write_block(fs, bgd.block_bitmap, bmp) < 0)
                    return 0;
                bgd.free_blocks_count--;
                write_bgd(fs, g, &bgd);
                fs->sb.free_blocks_count--;
                sync_sb(fs);
                uint32_t blk_num = fs->sb.first_data_block + g * fs->sb.blocks_per_group + b;
                uint8_t zero[MAX_BLOCK_BYTES];
                memset(zero, 0, fs->block_size);
                write_block(fs, blk_num, zero);
                return blk_num;
            }
        }
    }
    return 0;
}

static void free_block(ext2_fs_t *fs, uint32_t blk_num) {
    if (!blk_num || blk_num < fs->sb.first_data_block)
        return;
    uint32_t rel = blk_num - fs->sb.first_data_block;
    uint32_t g = rel / fs->sb.blocks_per_group;
    uint32_t b = rel % fs->sb.blocks_per_group;
    ext2_group_desc_t bgd;
    uint8_t bmp[MAX_BLOCK_BYTES];
    if (read_bgd(fs, g, &bgd) < 0 || read_block(fs, bgd.block_bitmap, bmp) < 0)
        return;
    uint32_t byte_i = b / 8;
    uint8_t mask = (uint8_t)(1u << (b % 8));
    if (bmp[byte_i] & mask) {
        bmp[byte_i] &= (uint8_t)~mask;
        write_block(fs, bgd.block_bitmap, bmp);
        bgd.free_blocks_count++;
        write_bgd(fs, g, &bgd);
        fs->sb.free_blocks_count++;
        sync_sb(fs);
    }
}

static uint32_t alloc_inode(ext2_fs_t *fs, int is_dir) {
    uint8_t bmp[MAX_BLOCK_BYTES];
    for (uint32_t g = 0; g < fs->group_count; g++) {
        ext2_group_desc_t bgd;
        if (read_bgd(fs, g, &bgd) < 0 || bgd.free_inodes_count == 0)
            continue;
        if (read_block(fs, bgd.inode_bitmap, bmp) < 0)
            return 0;
        for (uint32_t i = 0; i < fs->sb.inodes_per_group; i++) {
            uint32_t ino = g * fs->sb.inodes_per_group + i + 1;
            if (ino < fs->sb.first_ino)
                continue;
            uint32_t byte_i = i / 8;
            uint8_t mask = (uint8_t)(1u << (i % 8));
            if (!(bmp[byte_i] & mask)) {
                bmp[byte_i] |= mask;
                write_block(fs, bgd.inode_bitmap, bmp);
                bgd.free_inodes_count--;
                if (is_dir)
                    bgd.used_dirs_count++;
                write_bgd(fs, g, &bgd);
                fs->sb.free_inodes_count--;
                sync_sb(fs);
                return ino;
            }
        }
    }
    return 0;
}

static void free_inode(ext2_fs_t *fs, uint32_t ino, int is_dir) {
    if (!ino || ino > fs->sb.inodes_count)
        return;
    uint32_t g = (ino - 1) / fs->sb.inodes_per_group;
    uint32_t i = (ino - 1) % fs->sb.inodes_per_group;
    ext2_group_desc_t bgd;
    uint8_t bmp[MAX_BLOCK_BYTES];
    if (read_bgd(fs, g, &bgd) < 0 || read_block(fs, bgd.inode_bitmap, bmp) < 0)
        return;
    uint32_t byte_i = i / 8;
    uint8_t mask = (uint8_t)(1u << (i % 8));
    if (bmp[byte_i] & mask) {
        bmp[byte_i] &= (uint8_t)~mask;
        write_block(fs, bgd.inode_bitmap, bmp);
        bgd.free_inodes_count++;
        if (is_dir && bgd.used_dirs_count > 0)
            bgd.used_dirs_count--;
        write_bgd(fs, g, &bgd);
        fs->sb.free_inodes_count++;
        sync_sb(fs);
    }
}

static uint32_t inode_get_block(ext2_fs_t *fs, ext2_inode_t *in, uint32_t lblk, int do_alloc) {
    uint32_t ptrs = fs->block_size / sizeof(uint32_t);
    uint8_t ind[MAX_BLOCK_BYTES];
    uint8_t dind[MAX_BLOCK_BYTES];

    if (lblk < EXT2_DIRECT_BLOCKS) {
        if (in->block[lblk] == 0 && do_alloc)
            in->block[lblk] = alloc_block(fs);
        return in->block[lblk];
    }

    lblk -= EXT2_DIRECT_BLOCKS;
    if (lblk < ptrs) {
        if (in->block[12] == 0) {
            if (!do_alloc) return 0;
            in->block[12] = alloc_block(fs);
            if (!in->block[12]) return 0;
        }
        if (read_block(fs, in->block[12], ind) < 0) return 0;
        uint32_t *p = (uint32_t *)ind;
        if (p[lblk] == 0 && do_alloc) {
            p[lblk] = alloc_block(fs);
            if (write_block(fs, in->block[12], ind) < 0) return 0;
        }
        return p[lblk];
    }

    lblk -= ptrs;
    uint32_t dind_cap = ptrs * ptrs;
    if (lblk < dind_cap) {
        uint32_t i1 = lblk / ptrs;
        uint32_t i2 = lblk % ptrs;
        if (in->block[13] == 0) {
            if (!do_alloc) return 0;
            in->block[13] = alloc_block(fs);
            if (!in->block[13]) return 0;
        }
        if (read_block(fs, in->block[13], dind) < 0) return 0;
        uint32_t *dp = (uint32_t *)dind;
        if (dp[i1] == 0) {
            if (!do_alloc) return 0;
            dp[i1] = alloc_block(fs);
            if (!dp[i1]) return 0;
            write_block(fs, in->block[13], dind);
        }
        if (read_block(fs, dp[i1], ind) < 0) return 0;
        uint32_t *ip = (uint32_t *)ind;
        if (ip[i2] == 0 && do_alloc) {
            ip[i2] = alloc_block(fs);
            write_block(fs, dp[i1], ind);
        }
        return ip[i2];
    }

    return 0;
}

int ext2_mount(ext2_fs_t *fs, uint8_t drive_id, uint64_t part_lba) {
    if (!fs) return -1;
    memset(fs, 0, sizeof(*fs));

    uint8_t sb_raw[1024];
    if (read_sectors(drive_id, part_lba + 2, 2, sb_raw) < 0)
        return -1;

    memcpy(&fs->sb, sb_raw, sizeof(ext2_superblock_t));
    if (fs->sb.magic != EXT2_SUPER_MAGIC)
        return -1;

    fs->block_size = 1024u << fs->sb.log_block_size;
    if (fs->block_size == 0 || fs->block_size > MAX_BLOCK_BYTES || (fs->block_size % SECTOR_SIZE) != 0)
        return -1;

    fs->inode_size = (fs->sb.rev_level >= 1 && fs->sb.inode_size) ? fs->sb.inode_size : 128u;
    if (fs->inode_size < sizeof(ext2_inode_t) || fs->inode_size > fs->block_size)
        return -1;

    if (fs->sb.blocks_per_group == 0 || fs->sb.inodes_per_group == 0)
        return -1;

    uint32_t g1 = (fs->sb.blocks_count + fs->sb.blocks_per_group - 1) / fs->sb.blocks_per_group;
    uint32_t g2 = (fs->sb.inodes_count + fs->sb.inodes_per_group - 1) / fs->sb.inodes_per_group;
    fs->group_count = (g1 > g2) ? g1 : g2;
    fs->bgd_block = (fs->block_size == 1024) ? 2u : 1u;

    fs->drive_id = drive_id;
    fs->part_lba = part_lba;
    fs->mounted  = 1;
    return 0;
}

int ext2_auto_mount(ext2_fs_t *fs, uint8_t drive_id) {
    if (!fs) return -1;

    uint8_t sector[SECTOR_SIZE];
    uint8_t next_sector[SECTOR_SIZE];
    if (disk.read(drive_id, 1, sector) < 0) return -1;
    if (memcmp(sector, "EFI PART", 8) != 0) return -1;

    uint64_t entries_lba = *(uint64_t *)(sector + 0x48);
    uint32_t num_entries = *(uint32_t *)(sector + 0x50);
    uint32_t entry_size  = *(uint32_t *)(sector + 0x54);

    if (entry_size < 128 || entry_size > SECTOR_SIZE) return -1;

    uint64_t entries_start_byte = entries_lba * SECTOR_SIZE;
    uint64_t cached_lba = UINT64_MAX;
    uint32_t max_check = num_entries < 128 ? num_entries : 128;

    for (uint32_t i = 0; i < max_check; i++) {
        uint64_t ent_byte = entries_start_byte + ((uint64_t)i * entry_size);
        uint64_t lba      = ent_byte / SECTOR_SIZE;
        uint32_t off      = (uint32_t)(ent_byte % SECTOR_SIZE);

        if (lba != cached_lba) {
            if (disk.read(drive_id, lba, sector) < 0) return -1;
            cached_lba = lba;
        }

        uint8_t raw_first_lba[8];
        if (off + 0x20 + 8 <= SECTOR_SIZE) {
            memcpy(raw_first_lba, sector + off + 0x20, 8);
        } else {
            if (disk.read(drive_id, lba + 1, next_sector) < 0) return -1;
            for (uint32_t b = 0; b < 8; b++) {
                uint32_t p = off + 0x20 + b;
                raw_first_lba[b] = (p < SECTOR_SIZE) ? sector[p] : next_sector[p - SECTOR_SIZE];
            }
        }

        uint64_t first_lba = 0;
        memcpy(&first_lba, raw_first_lba, 8);
        if (first_lba == 0) continue;

        if (ext2_mount(fs, drive_id, first_lba) == 0)
            return 0;
    }
    return -1;
}

static int dir_find_entry(ext2_fs_t *fs, ext2_inode_t *dir_ino, const char *name, uint32_t *out_ino) {
    uint8_t blk[MAX_BLOCK_BYTES];
    uint32_t total_blks = (dir_ino->size + fs->block_size - 1) / fs->block_size;
    size_t nlen = strlen(name);

    for (uint32_t lb = 0; lb < total_blks; lb++) {
        uint32_t pblk = inode_get_block(fs, dir_ino, lb, 0);
        if (!pblk || read_block(fs, pblk, blk) < 0)
            return -1;

        uint32_t off = 0;
        while (off + 8 <= fs->block_size) {
            ext2_dir_entry_t *de = (ext2_dir_entry_t *)(blk + off);
            if (de->rec_len < 8 || off + de->rec_len > fs->block_size)
                break;
            if (de->inode != 0 && de->name_len == nlen && memcmp(de->name, name, nlen) == 0) {
                if (out_ino) *out_ino = de->inode;
                return 0;
            }
            off += de->rec_len;
        }
    }
    return -1;
}

int ext2_lookup(ext2_fs_t *fs, const char *path, uint32_t *out_ino, ext2_inode_t *out_inode) {
    if (!fs || !fs->mounted || !path || path[0] != '/')
        return -1;

    uint32_t cur_ino = EXT2_ROOT_INO;
    ext2_inode_t cur;
    if (read_inode(fs, cur_ino, &cur) < 0)
        return -1;

    const char *p = path;
    while (*p == '/') p++;

    while (*p != '\0') {
        if ((cur.mode & EXT2_IFMT) != EXT2_IFDIR)
            return -1;
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (len == 0 || len > EXT2_MAX_NAME)
            return -1;

        char seg[EXT2_MAX_NAME + 1];
        memcpy(seg, p, len);
        seg[len] = '\0';

        uint32_t next_ino = 0;
        if (dir_find_entry(fs, &cur, seg, &next_ino) < 0)
            return -1;

        cur_ino = next_ino;
        if (read_inode(fs, cur_ino, &cur) < 0)
            return -1;

        p = slash ? slash : (p + len);
        while (*p == '/') p++;
    }

    if (out_ino) *out_ino = cur_ino;
    if (out_inode) *out_inode = cur;
    return 0;
}

static int ext2_open_impl(ext2_fs_t *fs, const char *path, ext2_file_t *out_file) {
    if (!out_file) return -1;
    uint32_t ino = 0;
    ext2_inode_t in;
    if (ext2_lookup(fs, path, &ino, &in) < 0)
        return -1;
    if ((in.mode & EXT2_IFMT) != EXT2_IFREG)
        return -1;
    out_file->fs = fs;
    out_file->ino = ino;
    out_file->inode = in;
    return 0;
}

static int64_t ext2_read_impl(ext2_file_t *f, uint64_t offset, void *buf, uint64_t len) {
    if (!f || !f->fs || !f->fs->mounted || !buf) return -1;
    if (offset >= f->inode.size || len == 0) return 0;
    if (offset + len > f->inode.size) len = f->inode.size - offset;

    uint8_t *dst = (uint8_t *)buf;
    uint8_t blk[MAX_BLOCK_BYTES];
    uint64_t done = 0;

    while (done < len) {
        uint64_t pos = offset + done;
        uint32_t lblk = (uint32_t)(pos / f->fs->block_size);
        uint32_t in_blk = (uint32_t)(pos % f->fs->block_size);
        uint32_t chunk = f->fs->block_size - in_blk;
        if (chunk > len - done) chunk = (uint32_t)(len - done);

        uint32_t pblk = inode_get_block(f->fs, &f->inode, lblk, 0);
        if (!pblk) {
            memset(dst + done, 0, chunk);
        } else {
            if (read_block(f->fs, pblk, blk) < 0)
                return -1;
            memcpy(dst + done, blk + in_blk, chunk);
        }
        done += chunk;
    }
    return (int64_t)done;
}

static int64_t ext2_write_impl(ext2_file_t *f, uint64_t offset, const void *buf, uint64_t len) {
    if (!f || !f->fs || !f->fs->mounted || (!buf && len > 0)) return -1;
    if (len == 0) return 0;

    const uint8_t *src = (const uint8_t *)buf;
    uint8_t blk[MAX_BLOCK_BYTES];
    uint64_t done = 0;

    while (done < len) {
        uint64_t pos = offset + done;
        uint32_t lblk = (uint32_t)(pos / f->fs->block_size);
        uint32_t in_blk = (uint32_t)(pos % f->fs->block_size);
        uint32_t chunk = f->fs->block_size - in_blk;
        if (chunk > len - done) chunk = (uint32_t)(len - done);

        uint32_t pblk = inode_get_block(f->fs, &f->inode, lblk, 1);
        if (!pblk) return -1;

        if (in_blk != 0 || chunk != f->fs->block_size) {
            if (read_block(f->fs, pblk, blk) < 0) return -1;
        }
        memcpy(blk + in_blk, src + done, chunk);
        if (write_block(f->fs, pblk, blk) < 0) return -1;
        done += chunk;
    }

    if (offset + len > f->inode.size)
        f->inode.size = (uint32_t)(offset + len);
    f->inode.blocks = (f->inode.size + 511u) / 512u;
    if (write_inode(f->fs, f->ino, &f->inode) < 0)
        return -1;

    return (int64_t)done;
}

static int dir_add_entry(ext2_fs_t *fs, uint32_t dir_ino_num, ext2_inode_t *dir_ino, const char *name, uint32_t child_ino, uint8_t ft) {
    uint8_t blk[MAX_BLOCK_BYTES];
    size_t nlen = strlen(name);
    if (nlen == 0 || nlen > EXT2_MAX_NAME) return -1;
    uint16_t needed = (uint16_t)((8u + nlen + 3u) & ~3u);

    uint32_t total_blks = (dir_ino->size + fs->block_size - 1) / fs->block_size;
    for (uint32_t lb = 0; lb < total_blks; lb++) {
        uint32_t pblk = inode_get_block(fs, dir_ino, lb, 0);
        if (!pblk || read_block(fs, pblk, blk) < 0) return -1;

        uint32_t off = 0;
        while (off < fs->block_size) {
            ext2_dir_entry_t *de = (ext2_dir_entry_t *)(blk + off);
            if (de->rec_len < 8 || off + de->rec_len > fs->block_size) break;
            uint16_t min_len = (uint16_t)((8u + de->name_len + 3u) & ~3u);
            if (de->rec_len >= min_len + needed) {
                uint16_t old_rec = de->rec_len;
                de->rec_len = min_len;
                ext2_dir_entry_t *nw = (ext2_dir_entry_t *)(blk + off + min_len);
                memset(nw, 0, needed);
                nw->inode = child_ino;
                nw->rec_len = (uint16_t)(old_rec - min_len);
                nw->name_len = (uint8_t)nlen;
                nw->file_type = ft;
                memcpy(nw->name, name, nlen);
                return write_block(fs, pblk, blk);
            }
            off += de->rec_len;
        }
    }

    uint32_t new_lb = total_blks;
    uint32_t pblk = inode_get_block(fs, dir_ino, new_lb, 1);
    if (!pblk) return -1;
    memset(blk, 0, fs->block_size);
    ext2_dir_entry_t *de = (ext2_dir_entry_t *)blk;
    de->inode = child_ino;
    de->rec_len = (uint16_t)fs->block_size;
    de->name_len = (uint8_t)nlen;
    de->file_type = ft;
    memcpy(de->name, name, nlen);
    if (write_block(fs, pblk, blk) < 0) return -1;

    dir_ino->size += fs->block_size;
    dir_ino->blocks = (dir_ino->size + 511u) / 512u;
    return write_inode(fs, dir_ino_num, dir_ino);
}

static int resolve_parent(ext2_fs_t *fs, const char *path, uint32_t *out_parent_ino, ext2_inode_t *out_parent, char *leaf) {
    if (!fs || !fs->mounted || !path || path[0] != '/') return -1;
    const char *p = path;
    while (*p == '/') p++;
    if (*p == '\0') return -1;

    const char *last_slash = find_last_slash(path);
    const char *base = last_slash ? last_slash + 1 : path;
    size_t blen = strlen(base);
    if (blen == 0 || blen > EXT2_MAX_NAME) return -1;
    memcpy(leaf, base, blen + 1);

    if (last_slash == path) {
        *out_parent_ino = EXT2_ROOT_INO;
        return read_inode(fs, EXT2_ROOT_INO, out_parent);
    }

    char parent_path[512];
    size_t plen = (size_t)(last_slash - path);
    if (plen == 0 || plen >= sizeof(parent_path)) return -1;
    memcpy(parent_path, path, plen);
    parent_path[plen] = '\0';
    return ext2_lookup(fs, parent_path, out_parent_ino, out_parent);
}

static int ext2_create_impl(ext2_fs_t *fs, const char *path, ext2_file_t *out_file) {
    uint32_t pino = 0;
    ext2_inode_t pin;
    char leaf[EXT2_MAX_NAME + 1];
    if (resolve_parent(fs, path, &pino, &pin, leaf) < 0) return -1;
    if ((pin.mode & EXT2_IFMT) != EXT2_IFDIR) return -1;
    if (dir_find_entry(fs, &pin, leaf, NULL) == 0) return -1;

    uint32_t ino = alloc_inode(fs, 0);
    if (!ino) return -1;

    ext2_inode_t in;
    memset(&in, 0, sizeof(in));
    in.mode = EXT2_IFREG | 0644u;
    in.links_count = 1;
    if (write_inode(fs, ino, &in) < 0) {
        free_inode(fs, ino, 0);
        return -1;
    }
    if (dir_add_entry(fs, pino, &pin, leaf, ino, EXT2_FT_REG_FILE) < 0) {
        free_inode(fs, ino, 0);
        return -1;
    }
    if (out_file) {
        out_file->fs = fs;
        out_file->ino = ino;
        out_file->inode = in;
    }
    return 0;
}

static int ext2_mkdir_impl(ext2_fs_t *fs, const char *path) {
    uint32_t pino = 0;
    ext2_inode_t pin;
    char leaf[EXT2_MAX_NAME + 1];
    if (resolve_parent(fs, path, &pino, &pin, leaf) < 0) return -1;
    if ((pin.mode & EXT2_IFMT) != EXT2_IFDIR) return -1;
    if (dir_find_entry(fs, &pin, leaf, NULL) == 0) return -1;

    uint32_t ino = alloc_inode(fs, 1);
    if (!ino) return -1;
    uint32_t dblk = alloc_block(fs);
    if (!dblk) {
        free_inode(fs, ino, 1);
        return -1;
    }

    uint8_t blk[MAX_BLOCK_BYTES];
    memset(blk, 0, fs->block_size);
    ext2_dir_entry_t *dot = (ext2_dir_entry_t *)blk;
    dot->inode = ino;
    dot->rec_len = 12;
    dot->name_len = 1;
    dot->file_type = EXT2_FT_DIR;
    dot->name[0] = '.';

    ext2_dir_entry_t *ddot = (ext2_dir_entry_t *)(blk + 12);
    ddot->inode = pino;
    ddot->rec_len = (uint16_t)(fs->block_size - 12);
    ddot->name_len = 2;
    ddot->file_type = EXT2_FT_DIR;
    ddot->name[0] = '.';
    ddot->name[1] = '.';

    if (write_block(fs, dblk, blk) < 0) {
        free_block(fs, dblk);
        free_inode(fs, ino, 1);
        return -1;
    }

    ext2_inode_t in;
    memset(&in, 0, sizeof(in));
    in.mode = EXT2_IFDIR | 0755u;
    in.links_count = 2;
    in.size = fs->block_size;
    in.blocks = fs->block_size / 512u;
    in.block[0] = dblk;
    if (write_inode(fs, ino, &in) < 0) {
        free_block(fs, dblk);
        free_inode(fs, ino, 1);
        return -1;
    }

    pin.links_count++;
    write_inode(fs, pino, &pin);
    return dir_add_entry(fs, pino, &pin, leaf, ino, EXT2_FT_DIR);
}

static int ext2_unlink_impl(ext2_fs_t *fs, const char *path) {
    uint32_t pino = 0;
    ext2_inode_t pin;
    char leaf[EXT2_MAX_NAME + 1];
    if (resolve_parent(fs, path, &pino, &pin, leaf) < 0) return -1;

    uint8_t blk[MAX_BLOCK_BYTES];
    uint32_t total_blks = (pin.size + fs->block_size - 1) / fs->block_size;
    size_t nlen = strlen(leaf);

    for (uint32_t lb = 0; lb < total_blks; lb++) {
        uint32_t pblk = inode_get_block(fs, &pin, lb, 0);
        if (!pblk || read_block(fs, pblk, blk) < 0) continue;

        uint32_t off = 0;
        ext2_dir_entry_t *prev = NULL;
        while (off < fs->block_size) {
            ext2_dir_entry_t *de = (ext2_dir_entry_t *)(blk + off);
            if (de->rec_len < 8 || off + de->rec_len > fs->block_size) break;
            if (de->inode != 0 && de->name_len == nlen && memcmp(de->name, leaf, nlen) == 0) {
                uint32_t target_ino = de->inode;
                ext2_inode_t tin;
                if (read_inode(fs, target_ino, &tin) == 0 && (tin.mode & EXT2_IFMT) == EXT2_IFREG) {
                    uint32_t fblks = (tin.size + fs->block_size - 1) / fs->block_size;
                    for (uint32_t i = 0; i < fblks; i++) {
                        uint32_t b = inode_get_block(fs, &tin, i, 0);
                        if (b) free_block(fs, b);
                    }
                    if (tin.block[12]) free_block(fs, tin.block[12]);
                    if (tin.block[13]) free_block(fs, tin.block[13]);
                    free_inode(fs, target_ino, 0);
                }
                if (prev) {
                    prev->rec_len = (uint16_t)(prev->rec_len + de->rec_len);
                } else {
                    de->inode = 0;
                }
                return write_block(fs, pblk, blk);
            }
            prev = de;
            off += de->rec_len;
        }
    }
    return -1;
}

static int ext2_list_impl(ext2_fs_t *fs, const char *path, char out_names[][EXT2_MAX_NAME + 1], size_t max_names) {
    if (!fs || !fs->mounted || !path || !out_names || max_names == 0) return -1;
    ext2_inode_t dir;
    if (ext2_lookup(fs, path, NULL, &dir) < 0) return -1;
    if ((dir.mode & EXT2_IFMT) != EXT2_IFDIR) return -1;

    uint8_t blk[MAX_BLOCK_BYTES];
    uint32_t total_blks = (dir.size + fs->block_size - 1) / fs->block_size;
    size_t count = 0;

    for (uint32_t lb = 0; lb < total_blks && count < max_names; lb++) {
        uint32_t pblk = inode_get_block(fs, &dir, lb, 0);
        if (!pblk || read_block(fs, pblk, blk) < 0) return -1;

        uint32_t off = 0;
        while (off + 8 <= fs->block_size && count < max_names) {
            ext2_dir_entry_t *de = (ext2_dir_entry_t *)(blk + off);
            if (de->rec_len < 8 || off + de->rec_len > fs->block_size) break;
            if (de->inode != 0 && de->name_len > 0) {
                size_t cpy = (de->name_len < EXT2_MAX_NAME) ? de->name_len : EXT2_MAX_NAME;
                if (!(cpy == 1 && de->name[0] == '.') && !(cpy == 2 && de->name[0] == '.' && de->name[1] == '.')) {
                    memcpy(out_names[count], de->name, cpy);
                    out_names[count][cpy] = '\0';
                    count++;
                }
            }
            off += de->rec_len;
        }
    }
    return (int)count;
}

const ext2_vtable_t ext2 = {
    .name       = "ext2",
    .mount      = ext2_mount,
    .auto_mount = ext2_auto_mount,
    .open       = ext2_open_impl,
    .create     = ext2_create_impl,
    .read       = ext2_read_impl,
    .write      = ext2_write_impl,
    .mkdir      = ext2_mkdir_impl,
    .unlink     = ext2_unlink_impl,
    .list       = ext2_list_impl,
};
