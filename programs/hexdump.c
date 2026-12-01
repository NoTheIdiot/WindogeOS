#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"
#include "../dogec/stdint.h"
#include "../dogec/stddef.h"
#include "../dogec/string.h"

#define HEXDUMP_BYTES_PER_LINE 16

static const char hex_digits[] = "0123456789abcdef";

static int text_equal(const char *left, const char *right) {
    while (*left != '\0' && *right != '\0' && *left == *right) {
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

static void append_hex_byte(char *line, size_t *position, uint8_t value) {
    line[(*position)++] = hex_digits[value >> 4];
    line[(*position)++] = hex_digits[value & 0x0f];
}

static void append_hex_u64(char *line, size_t *position, uint64_t value) {
    for (int shift = 60; shift >= 0; shift -= 4) {
        line[(*position)++] = hex_digits[(value >> (uint32_t)shift) & 0x0f];
    }
}

static void print_hex_line(uint64_t offset, const uint8_t *bytes, size_t count) {
    char line[96];
    size_t position = 0;

    append_hex_u64(line, &position, offset);
    line[position++] = ' ';
    line[position++] = ' ';

    for (size_t i = 0; i < HEXDUMP_BYTES_PER_LINE; i++) {
        if (i < count) {
            append_hex_byte(line, &position, bytes[i]);
        } else {
            line[position++] = ' ';
            line[position++] = ' ';
        }
        line[position++] = ' ';
    }

    line[position++] = '|';
    for (size_t i = 0; i < count; i++) {
        uint8_t value = bytes[i];
        line[position++] = (value >= 32 && value <= 126) ? (char)value : '.';
    }
    line[position++] = '|';
    line[position] = '\0';
    puts(line);
}

static int dump_file(const char *path) {
    fs_t file_stat;
    memset(&file_stat, 0, sizeof(file_stat));
    int stat_rc = fs_stat(path, &file_stat);

    printf("dbg: stat_rc=%d is_dir=%llu size=%llu\n",
           stat_rc,
           (unsigned long long)file_stat.is_dir,
           (unsigned long long)file_stat.size);

    if (stat_rc != 0) {
        printf("hexdump: unable to access %s\n", path);
        return 1;
    }
    if (file_stat.is_dir != 0) {
        puts("hexdump: path is a directory");
        return 1;
    }

    FILE *fp = fopen(path, "r");
    if (!fp) {
        printf("hexdump: unable to open %s\n", path);
        return 1;
    }

    printf("Hex dump of %s\n", path);

    uint64_t offset = 0;
    uint64_t total_dumped = 0;

    for (;;) {
        uint8_t bytes[HEXDUMP_BYTES_PER_LINE];
        memset(bytes, 0, sizeof(bytes));

        size_t bytes_read = fread(bytes, 1, HEXDUMP_BYTES_PER_LINE, fp);
        if (bytes_read > 0) {
            print_hex_line(offset, bytes, bytes_read);
            offset += (uint64_t)bytes_read;
            total_dumped += (uint64_t)bytes_read;
        }

        if (bytes_read < HEXDUMP_BYTES_PER_LINE) {
            if (ferror(fp)) {
                printf("hexdump: read error at offset %llu\n",
                       (unsigned long long)offset);
                fclose(fp);
                return 1;
            }
            break;
        }
    }

    printf("Total bytes: %llu\n", (unsigned long long)total_dumped);
    fclose(fp);
    return 0;
}

void _start(int argc, char **argv) {
    if (argc < 2 || argv == NULL || argv[1] == NULL || argv[1][0] == '\0') {
        puts("Usage: hexdump <file>");
        doge_exit();
        return;
    }

    if (text_equal(argv[1], "--help")) {
        puts("Usage: hexdump <file>");
        doge_exit();
        return;
    }

    if (text_equal(argv[1], "--version")) {
        puts("WindogeOS hexdump 1.0");
        doge_exit();
        return;
    }

    (void)dump_file(argv[1]);
    doge_exit();
}