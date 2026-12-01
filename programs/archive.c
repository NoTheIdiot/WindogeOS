#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"
#include "../dogec/stdint.h"
#include "../dogec/stddef.h"
#include "../dogec/string.h"

#define ARCHIVE_INPUT_MAX 32768U
#define ARCHIVE_OUTPUT_MAX 65536U
#define LZ4_BLOCK_MAX 65536U

static uint8_t input_buffer[ARCHIVE_INPUT_MAX];
static uint8_t output_buffer[ARCHIVE_OUTPUT_MAX];
static uint8_t decoded_buffer[ARCHIVE_INPUT_MAX];
static int32_t lz4_hash[65536];

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t get64(const uint8_t *p) {
    return (uint64_t)get32(p) | ((uint64_t)get32(p + 4) << 32);
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put64(uint8_t *p, uint64_t v) {
    put32(p, (uint32_t)v);
    put32(p + 4, (uint32_t)(v >> 32));
}

static uint32_t crc32_bytes(const uint8_t *data, size_t length) {
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; bit++)
            crc = (crc >> 1) ^ (0xedb88320U & (uint32_t)-(int32_t)(crc & 1U));
    }
    return ~crc;
}

static uint32_t rotl32(uint32_t value, unsigned count) {
    return (value << count) | (value >> (32U - count));
}

static uint32_t read32le(const uint8_t *p) {
    return get32(p);
}

static uint32_t xxhash32(const uint8_t *data, size_t length) {
    const uint32_t p1 = 2654435761U, p2 = 2246822519U;
    const uint32_t p3 = 3266489917U, p4 = 668265263U, p5 = 374761393U;
    size_t pos = 0;
    uint32_t hash;
    if (length >= 16) {
        uint32_t v1 = p1 + p2, v2 = p2, v3 = 0, v4 = 0U - p1;
        size_t limit = length - 16;
        do {
            v1 = rotl32(v1 + read32le(data + pos) * p2, 13) * p1; pos += 4;
            v2 = rotl32(v2 + read32le(data + pos) * p2, 13) * p1; pos += 4;
            v3 = rotl32(v3 + read32le(data + pos) * p2, 13) * p1; pos += 4;
            v4 = rotl32(v4 + read32le(data + pos) * p2, 13) * p1; pos += 4;
        } while (pos <= limit);
        hash = rotl32(v1, 1) + rotl32(v2, 7) + rotl32(v3, 12) + rotl32(v4, 18);
    } else {
        hash = p5;
    }
    hash += (uint32_t)length;
    while (pos + 4 <= length) {
        hash = rotl32(hash + read32le(data + pos) * p3, 17) * p4;
        pos += 4;
    }
    while (pos < length) {
        hash = rotl32(hash + data[pos++] * p5, 11) * p1;
    }
    hash ^= hash >> 15; hash *= p2;
    hash ^= hash >> 13; hash *= p3;
    hash ^= hash >> 16;
    return hash;
}

static int read_file(const char *path, uint8_t *buffer, size_t capacity, size_t *length) {
    doge_fs_stat_t st;
    memset(&st, 0, sizeof(st));
    if (fs_stat(path, &st) != 0 || st.size > capacity) return -1;
    if (st.size == 0) {
        *length = 0;
        return 0;
    }
    int64_t got = fs_read(path, buffer, st.size);
    if (got < 0 || (uint64_t)got != st.size) return -1;
    *length = (size_t)got;
    return 0;
}

static int write_file(const char *path, const uint8_t *buffer, size_t length) {
    return fs_write_all(path, buffer, length) == 0 ? 0 : -1;
}

static int add_byte(size_t *position, uint8_t value) {
    if (*position >= ARCHIVE_OUTPUT_MAX) return -1;
    output_buffer[(*position)++] = value;
    return 0;
}

static int add_bytes(size_t *position, const uint8_t *data, size_t length) {
    if (length > ARCHIVE_OUTPUT_MAX - *position) return -1;
    memcpy(output_buffer + *position, data, length);
    *position += length;
    return 0;
}

static int add_zeroes(size_t *position, size_t length) {
    if (length > ARCHIVE_OUTPUT_MAX - *position) return -1;
    memset(output_buffer + *position, 0, length);
    *position += length;
    return 0;
}

static const char *base_name(const char *path) {
    const char *name = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    return name;
}

/* Raw DEFLATE bitstream reader and canonical Huffman decoder. */
typedef struct {
    const uint8_t *data;
    size_t length;
    size_t bit;
} bit_reader_t;

typedef struct {
    uint16_t count[16];
    uint16_t first_code[16];
    uint16_t first_symbol[16];
    uint16_t symbols[288];
    uint16_t symbol_count;
    uint8_t max_bits;
} huffman_t;

static int read_bits(bit_reader_t *reader, unsigned count, uint32_t *value) {
    if (count > 24 || reader->bit > reader->length * 8 ||
        count > reader->length * 8 - reader->bit) return -1;
    uint32_t result = 0;
    for (unsigned i = 0; i < count; i++) {
        size_t bit = reader->bit++;
        result |= (uint32_t)((reader->data[bit >> 3] >> (bit & 7U)) & 1U) << i;
    }
    *value = result;
    return 0;
}

static int huffman_build(huffman_t *tree, const uint8_t *lengths, unsigned count) {
    memset(tree, 0, sizeof(*tree));
    if (count > 288) return -1;
    for (unsigned i = 0; i < count; i++) {
        if (lengths[i] > 15) return -1;
        if (lengths[i]) {
            tree->count[lengths[i]]++;
            tree->symbol_count++;
            if (lengths[i] > tree->max_bits) tree->max_bits = lengths[i];
        }
    }
    if (!tree->symbol_count) return 0;
    int left = 1;
    uint16_t code = 0, symbol = 0;
    for (unsigned bits = 1; bits <= 15; bits++) {
        left = (left << 1) - tree->count[bits];
        if (left < 0) return -1;
        code = (uint16_t)((code + tree->count[bits - 1]) << 1);
        tree->first_code[bits] = code;
        tree->first_symbol[bits] = symbol;
        symbol = (uint16_t)(symbol + tree->count[bits]);
    }
    uint16_t next[16];
    for (unsigned bits = 1; bits <= 15; bits++)
        next[bits] = tree->first_symbol[bits];
    for (unsigned i = 0; i < count; i++)
        if (lengths[i]) tree->symbols[next[lengths[i]]++] = (uint16_t)i;
    return 0;
}

static int huffman_decode(bit_reader_t *reader, const huffman_t *tree, uint32_t *symbol) {
    uint32_t code = 0;
    for (unsigned bits = 1; bits <= tree->max_bits; bits++) {
        uint32_t bit;
        if (read_bits(reader, 1, &bit) != 0) return -1;
        code |= bit << (bits - 1);
        uint16_t first = tree->first_code[bits];
        if (code >= first && code - first < tree->count[bits]) {
            *symbol = tree->symbols[tree->first_symbol[bits] + code - first];
            return 0;
        }
    }
    return -1;
}

static huffman_t lit_tree, dist_tree, code_tree;
static uint8_t deflate_lengths[320];

static int inflate_codes(bit_reader_t *reader, const huffman_t *lit,
                         const huffman_t *dist, uint8_t *out, size_t capacity,
                         size_t *out_length) {
    static const uint16_t length_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,
        131,163,195,227,258
    };
    static const uint8_t length_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,
        1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dist_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    size_t produced = 0;
    for (;;) {
        uint32_t symbol;
        if (huffman_decode(reader, lit, &symbol) != 0) return -1;
        if (symbol < 256) {
            if (produced >= capacity) return -1;
            out[produced++] = (uint8_t)symbol;
        } else if (symbol == 256) {
            *out_length = produced;
            return 0;
        } else {
            if (symbol < 257 || symbol > 285) return -1;
            unsigned li = (unsigned)(symbol - 257);
            uint32_t extra = 0, length = length_base[li];
            if (read_bits(reader, length_extra[li], &extra) != 0) return -1;
            length += extra;
            if (huffman_decode(reader, dist, &symbol) != 0 || symbol > 29) return -1;
            extra = 0;
            uint32_t distance = dist_base[symbol];
            if (read_bits(reader, dist_extra[symbol], &extra) != 0) return -1;
            distance += extra;
            if (distance == 0 || distance > produced || length > capacity - produced) return -1;
            for (uint32_t i = 0; i < length; i++)
                out[produced + i] = out[produced + i - distance];
            produced += length;
        }
    }
}

static int inflate_raw(const uint8_t *data, size_t length, uint8_t *out,
                       size_t capacity, size_t *out_length) {
    bit_reader_t reader = { data, length, 0 };
    size_t produced = 0;
    int final = 0;
    while (!final) {
        uint32_t v;
        if (read_bits(&reader, 1, &v) != 0) return -1;
        final = (int)v;
        if (read_bits(&reader, 2, &v) != 0) return -1;
        if (v == 0) {
            reader.bit = (reader.bit + 7U) & ~(size_t)7U;
            uint32_t len, nlen;
            if (read_bits(&reader, 16, &len) || read_bits(&reader, 16, &nlen) ||
                ((len ^ nlen) & 0xffffU) != 0xffffU ||
                len > capacity - produced ||
                (size_t)len > length - (reader.bit / 8)) return -1;
            for (uint32_t i = 0; i < len; i++) {
                if (read_bits(&reader, 8, &v) != 0) return -1;
                out[produced++] = (uint8_t)v;
            }
        } else if (v == 1 || v == 2) {
            if (v == 1) {
                for (unsigned i = 0; i <= 287; i++)
                    deflate_lengths[i] = (uint8_t)(i <= 143 ? 8 : i <= 255 ? 9 : i <= 279 ? 7 : 8);
                for (unsigned i = 0; i < 32; i++) deflate_lengths[288 + i] = 5;
                if (huffman_build(&lit_tree, deflate_lengths, 288) ||
                    huffman_build(&dist_tree, deflate_lengths + 288, 32)) return -1;
            } else {
                uint32_t hlit, hdist, hclen;
                static const uint8_t order[19] = {
                    16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
                };
                uint8_t cl[19];
                memset(cl, 0, sizeof(cl));
                if (read_bits(&reader, 5, &hlit) || read_bits(&reader, 5, &hdist) ||
                    read_bits(&reader, 4, &hclen)) return -1;
                hlit += 257; hdist += 1; hclen += 4;
                if (hlit > 286 || hdist > 32) return -1;
                for (unsigned i = 0; i < hclen; i++) {
                    if (read_bits(&reader, 3, &v) != 0) return -1;
                    cl[order[i]] = (uint8_t)v;
                }
                if (huffman_build(&code_tree, cl, 19) != 0) return -1;
                unsigned total = (unsigned)(hlit + hdist), at = 0;
                while (at < total) {
                    uint32_t sym;
                    if (huffman_decode(&reader, &code_tree, &sym) != 0) return -1;
                    if (sym <= 15) {
                        deflate_lengths[at++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        uint32_t rep;
                        if (!at || read_bits(&reader, 2, &rep) != 0) return -1;
                        rep += 3;
                        if (rep > total - at) return -1;
                        uint8_t prev = deflate_lengths[at - 1];
                        while (rep--) deflate_lengths[at++] = prev;
                    } else if (sym == 17 || sym == 18) {
                        uint32_t rep;
                        unsigned bits = sym == 17 ? 3 : 7;
                        if (read_bits(&reader, bits, &rep) != 0) return -1;
                        rep += sym == 17 ? 3 : 11;
                        if (rep > total - at) return -1;
                        while (rep--) deflate_lengths[at++] = 0;
                    } else return -1;
                }
                if (deflate_lengths[256] == 0 ||
                    huffman_build(&lit_tree, deflate_lengths, (unsigned)hlit) ||
                    huffman_build(&dist_tree, deflate_lengths + hlit, (unsigned)hdist)) return -1;
            }
            size_t block_length = 0;
            if (inflate_codes(&reader, &lit_tree, &dist_tree, out + produced,
                              capacity - produced, &block_length) != 0) return -1;
            produced += block_length;
        } else return -1;
    }
    *out_length = produced;
    return 0;
}

static int deflate_store(const uint8_t *data, size_t length, size_t *position) {
    size_t at = 0;
    do {
        size_t block = length - at;
        if (block > 65535) block = 65535;
        if (add_byte(position, (uint8_t)(at + block == length ? 1 : 0)) != 0 ||
            add_byte(position, (uint8_t)block) != 0 ||
            add_byte(position, (uint8_t)(block >> 8)) != 0 ||
            add_byte(position, (uint8_t)~block) != 0 ||
            add_byte(position, (uint8_t)(~block >> 8)) != 0 ||
            add_bytes(position, data + at, block) != 0) return -1;
        at += block;
    } while (at < length);
    return 0;
}

static int zip_create(const char *source, const char *archive) {
    size_t input_length, position = 0;
    if (read_file(source, input_buffer, sizeof(input_buffer), &input_length) != 0) {
        puts("archive: input file missing or larger than 32 KiB");
        return -1;
    }
    const char *name = base_name(source);
    size_t name_length = strlen(name);
    if (!name_length || name_length > 255 || input_length > UINT32_MAX) return -1;
    size_t data_start = 30 + name_length;
    size_t compressed_length = input_length + 5;
    if (data_start + compressed_length + 46 + name_length + 22 > sizeof(output_buffer)) return -1;
    uint32_t crc = crc32_bytes(input_buffer, input_length);

    put32(output_buffer + position, 0x04034b50U); position += 4;
    put16(output_buffer + position, 20); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 8); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put32(output_buffer + position, crc); position += 4;
    put32(output_buffer + position, (uint32_t)compressed_length); position += 4;
    put32(output_buffer + position, (uint32_t)input_length); position += 4;
    put16(output_buffer + position, (uint16_t)name_length); position += 2;
    put16(output_buffer + position, 0); position += 2;
    if (add_bytes(&position, (const uint8_t *)name, name_length) != 0 ||
        deflate_store(input_buffer, input_length, &position) != 0) return -1;

    uint32_t central_offset = (uint32_t)position;
    put32(output_buffer + position, 0x02014b50U); position += 4;
    put16(output_buffer + position, 20); position += 2;
    put16(output_buffer + position, 20); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 8); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put32(output_buffer + position, crc); position += 4;
    put32(output_buffer + position, (uint32_t)compressed_length); position += 4;
    put32(output_buffer + position, (uint32_t)input_length); position += 4;
    put16(output_buffer + position, (uint16_t)name_length); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put32(output_buffer + position, 0); position += 4;
    put32(output_buffer + position, 0); position += 4;
    if (add_bytes(&position, (const uint8_t *)name, name_length) != 0) return -1;
    uint32_t central_size = (uint32_t)position - central_offset;
    put32(output_buffer + position, 0x06054b50U); position += 4;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 0); position += 2;
    put16(output_buffer + position, 1); position += 2;
    put16(output_buffer + position, 1); position += 2;
    put32(output_buffer + position, central_size); position += 4;
    put32(output_buffer + position, central_offset); position += 4;
    put16(output_buffer + position, 0); position += 2;
    return write_file(archive, output_buffer, position);
}

static int zip_extract(const char *archive, const char *destination) {
    size_t archive_length, output_length = 0;
    if (read_file(archive, input_buffer, sizeof(input_buffer), &archive_length) != 0) return -1;
    if (archive_length < 22) return -1;
    size_t eocd = archive_length - 22;
    size_t min_eocd = archive_length > 65557 ? archive_length - 65557 : 0;
    for (;;) {
        if (get32(input_buffer + eocd) == 0x06054b50U) break;
        if (eocd == min_eocd) return -1;
        eocd--;
    }
    uint16_t entries = get16(input_buffer + eocd + 10);
    uint32_t central_size = get32(input_buffer + eocd + 12);
    uint32_t central_offset = get32(input_buffer + eocd + 16);
    uint16_t comment_length = get16(input_buffer + eocd + 20);
    if (!entries || entries == 0xffff || central_size == UINT32_MAX ||
        central_offset == UINT32_MAX || eocd + 22U + comment_length > archive_length ||
        central_offset > archive_length || central_size > archive_length - central_offset ||
        central_offset + central_size > eocd) return -1;
    size_t central = central_offset;
    uint32_t local_offset = 0, compressed = 0, uncompressed = 0, expected_crc = 0;
    uint16_t method = 0, flags = 0, name_len = 0, extra_len = 0, comment_len = 0;
    int found = 0;
    for (uint16_t entry = 0; entry < entries; entry++) {
        if (central + 46 > archive_length || get32(input_buffer + central) != 0x02014b50U)
            return -1;
        flags = get16(input_buffer + central + 8);
        method = get16(input_buffer + central + 10);
        expected_crc = get32(input_buffer + central + 16);
        compressed = get32(input_buffer + central + 20);
        uncompressed = get32(input_buffer + central + 24);
        name_len = get16(input_buffer + central + 28);
        extra_len = get16(input_buffer + central + 30);
        comment_len = get16(input_buffer + central + 32);
        local_offset = get32(input_buffer + central + 42);
        size_t record = 46U + name_len + extra_len + comment_len;
        if (record > archive_length - central) return -1;
        if (!(name_len && input_buffer[central + 46 + name_len - 1] == '/')) {
            found = 1;
            break;
        }
        central += record;
    }
    if (!found || (flags & 1U) || (method != 0 && method != 8) ||
        compressed == UINT32_MAX || uncompressed == UINT32_MAX ||
        uncompressed > sizeof(decoded_buffer)) return -1;
    if (local_offset > archive_length || archive_length - local_offset < 30 ||
        get32(input_buffer + local_offset) != 0x04034b50U) return -1;
    size_t data_offset = (size_t)local_offset + 30 +
                         get16(input_buffer + local_offset + 26) +
                         get16(input_buffer + local_offset + 28);
    if (data_offset > archive_length || compressed > archive_length - data_offset) return -1;
    if (method == 0) {
        if (compressed != uncompressed) return -1;
        memcpy(decoded_buffer, input_buffer + data_offset, uncompressed);
        output_length = uncompressed;
    } else if (inflate_raw(input_buffer + data_offset, compressed, decoded_buffer,
                           sizeof(decoded_buffer), &output_length) != 0 ||
               output_length != uncompressed) return -1;
    if (crc32_bytes(decoded_buffer, output_length) != expected_crc) return -1;
    return write_file(destination, decoded_buffer, output_length);
}

static uint32_t lz4_hash4(const uint8_t *p) {
    return (get32(p) * 2654435761U) >> 16;
}

static int lz4_length(size_t *position, size_t length) {
    while (length >= 255) {
        if (add_byte(position, 255) != 0) return -1;
        length -= 255;
    }
    return add_byte(position, (uint8_t)length);
}

static int lz4_compress_block(const uint8_t *src, size_t length,
                              size_t *position, size_t output_limit) {
    for (size_t i = 0; i < 65536; i++) lz4_hash[i] = -1;
    size_t anchor = 0, at = 0;
    while (at + 12 <= length) {
        uint32_t hash = lz4_hash4(src + at);
        int32_t previous = lz4_hash[hash];
        lz4_hash[hash] = (int32_t)at;
        if (previous < 0 || at - (size_t)previous > 65535 ||
            get32(src + previous) != get32(src + at)) {
            at++;
            continue;
        }
        size_t match = 4;
        while (at + match < length - 5 && src[previous + match] == src[at + match])
            match++;
        size_t literals = at - anchor;
        if (*position + literals + (literals / 255) + (match / 255) + 8 > output_limit)
            return -1;
        size_t token_pos = *position;
        if (add_byte(position, 0) != 0) return -1;
        uint8_t token = (uint8_t)((literals < 15 ? literals : 15) << 4);
        if (literals >= 15 && lz4_length(position, literals - 15) != 0) return -1;
        if (add_bytes(position, src + anchor, literals) != 0) return -1;
        uint16_t offset = (uint16_t)(at - (size_t)previous);
        if (add_byte(position, (uint8_t)offset) || add_byte(position, (uint8_t)(offset >> 8)))
            return -1;
        size_t match_code = match - 4;
        token |= (uint8_t)(match_code < 15 ? match_code : 15);
        if (match_code >= 15 && lz4_length(position, match_code - 15) != 0) return -1;
        output_buffer[token_pos] = token;
        at += match;
        anchor = at;
        if (at + 4 <= length) lz4_hash[lz4_hash4(src + at - 2)] = (int32_t)(at - 2);
    }
    size_t literals = length - anchor;
    if (*position + literals + literals / 255 + 2 > output_limit) return -1;
    uint8_t token = (uint8_t)((literals < 15 ? literals : 15) << 4);
    if (add_byte(position, token) != 0 ||
        (literals >= 15 && lz4_length(position, literals - 15) != 0) ||
        add_bytes(position, src + anchor, literals) != 0) return -1;
    return 0;
}

static int lz4_decompress_block(const uint8_t *src, size_t length, uint8_t *out,
                                size_t capacity, size_t *out_length) {
    size_t in = 0, produced = *out_length;
    while (in < length) {
        uint8_t token = src[in++];
        size_t literals = token >> 4;
        if (literals == 15) {
            uint8_t extra;
            do {
                if (in >= length) return -1;
                extra = src[in++];
                if (extra > capacity - literals) return -1;
                literals += extra;
            } while (extra == 255);
        }
        if (literals > length - in || literals > capacity - produced) return -1;
        memcpy(out + produced, src + in, literals);
        in += literals; produced += literals;
        if (in == length) {
            *out_length = produced;
            return 0;
        }
        if (length - in < 2) return -1;
        uint16_t offset = get16(src + in); in += 2;
        if (!offset || offset > produced) return -1;
        size_t match = (token & 15U) + 4U;
        if ((token & 15U) == 15U) {
            uint8_t extra;
            do {
                if (in >= length) return -1;
                extra = src[in++];
                if (extra > capacity - match) return -1;
                match += extra;
            } while (extra == 255);
        }
        if (match > capacity - produced) return -1;
        for (size_t i = 0; i < match; i++)
            out[produced + i] = out[produced + i - offset];
        produced += match;
    }
    *out_length = produced;
    return 0;
}

static int lz4_create(const char *source, const char *frame) {
    size_t input_length, position = 0;
    if (read_file(source, input_buffer, sizeof(input_buffer), &input_length) != 0) return -1;
    if (input_length > LZ4_BLOCK_MAX || input_length > UINT32_MAX) return -1;
    if (add_byte(&position, 0x04) || add_byte(&position, 0x22) ||
        add_byte(&position, 0x4d) || add_byte(&position, 0x18)) return -1;
    uint8_t descriptor[10];
    descriptor[0] = 0x6c;
    descriptor[1] = 0x40;
    put64(descriptor + 2, input_length);
    if (add_bytes(&position, descriptor, sizeof(descriptor)) != 0 ||
        add_byte(&position, (uint8_t)(xxhash32(descriptor, sizeof(descriptor)) >> 8)) != 0)
        return -1;
    if (add_zeroes(&position, 4) != 0) return -1;
    size_t block_start = position;
    if (lz4_compress_block(input_buffer, input_length, &position,
                           sizeof(output_buffer) - 8) != 0) {
        position = block_start;
        if (add_bytes(&position, input_buffer, input_length) != 0) return -1;
        put32(output_buffer + block_start - 4, (uint32_t)input_length | 0x80000000U);
    } else {
        put32(output_buffer + block_start - 4, (uint32_t)(position - block_start));
    }
    if (position - block_start > LZ4_BLOCK_MAX + 512U ||
        add_zeroes(&position, 4) != 0 || position + 4 > sizeof(output_buffer)) return -1;
    put32(output_buffer + position, xxhash32(input_buffer, input_length));
    position += 4;
    return write_file(frame, output_buffer, position);
}

static int lz4_extract(const char *frame, const char *destination) {
    size_t frame_length;
    if (read_file(frame, input_buffer, sizeof(input_buffer), &frame_length) != 0 ||
        frame_length < 7 || get32(input_buffer) != 0x184d2204U) return -1;
    size_t in = 4, descriptor_start = in;
    uint8_t flg = input_buffer[in++], bd = input_buffer[in++];
    if ((flg >> 6) != 1 || (flg & 0x02U) || (flg & 0x01U) ||
        (bd & 0x8fU) || ((bd >> 4) & 7U) < 4 || ((bd >> 4) & 7U) > 7)
        return -1;
    uint64_t expected_size = UINT64_MAX;
    if (flg & 0x08U) {
        if (frame_length - in < 8) return -1;
        expected_size = get64(input_buffer + in);
        in += 8;
    }
    size_t descriptor_length = in - descriptor_start;
    if (in >= frame_length ||
        input_buffer[in++] != (uint8_t)(xxhash32(input_buffer + descriptor_start,
                                                 descriptor_length) >> 8)) return -1;
    size_t total = 0;
    for (;;) {
        if (frame_length - in < 4) return -1;
        uint32_t block_word = get32(input_buffer + in);
        in += 4;
        if (block_word == 0) break;
        uint32_t block_length = block_word & 0x7fffffffU;
        if (!block_length || block_length > frame_length - in) return -1;
        const uint8_t *block = input_buffer + in;
        in += block_length;
        if (flg & 0x10U) {
            if (frame_length - in < 4 ||
                get32(input_buffer + in) != xxhash32(block, block_length)) return -1;
            in += 4;
        }
        size_t before = total;
        if (block_word & 0x80000000U) {
            if (block_length > sizeof(decoded_buffer) - total) return -1;
            memcpy(decoded_buffer + total, block, block_length);
            total += block_length;
        } else {
            if (lz4_decompress_block(block, block_length, decoded_buffer,
                                     sizeof(decoded_buffer), &total) != 0 ||
                total < before) return -1;
        }
        if (total > sizeof(decoded_buffer) ||
            (expected_size != UINT64_MAX && total > expected_size)) return -1;
    }
    if (expected_size != UINT64_MAX && total != expected_size) return -1;
    if (flg & 0x04U) {
        if (frame_length - in < 4 ||
            get32(input_buffer + in) != xxhash32(decoded_buffer, total)) return -1;
        in += 4;
    }
    if (in != frame_length) return -1;
    return write_file(destination, decoded_buffer, total);
}

static void usage(void) {
    puts("Usage:");
    puts("  archive zip <input> <archive.zip>");
    puts("  archive unzip <archive.zip> <output>");
    puts("  archive lz4 <input> <frame.lz4>");
    puts("  archive unlz4 <frame.lz4> <output>");
    puts("ZIP archives contain one file; files are limited to 32 KiB.");
}

__attribute__((noreturn, used)) void _start(int argc, char **argv) {
    int result = -1;
    if (argc == 4 && argv && argv[1] && argv[2] && argv[3]) {
        if (strcmp(argv[1], "zip") == 0)
            result = zip_create(argv[2], argv[3]);
        else if (strcmp(argv[1], "unzip") == 0)
            result = zip_extract(argv[2], argv[3]);
        else if (strcmp(argv[1], "lz4") == 0)
            result = lz4_create(argv[2], argv[3]);
        else if (strcmp(argv[1], "unlz4") == 0)
            result = lz4_extract(argv[2], argv[3]);
    } else if (argc == 2 && argv && argv[1] &&
               (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        usage();
        doge_exit();
    } else {
        usage();
    }
    if (result != 0) puts("archive: unsupported format, invalid data, or file I/O/size error");
    else puts("archive: done");
    doge_exit();
}
