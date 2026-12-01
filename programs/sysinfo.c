#include "../dogec/dogeio.h"
#include "../dogec/string.h"

#define DOGE_ASCII_LINES 22
#define DOGE_ART_WIDTH   55
#define ROW_BUF_SIZE     256

static uint64_t bytes_to_mib(uint64_t bytes) {
    return bytes / (1024ULL * 1024ULL);
}

static int str_len(const char* s) {
    int n = 0;
    if (!s) return 0;
    while (s[n] != '\0') n++;
    return n;
}

static void buf_append(char* dst, int* pos, int cap, const char* src) {
    int i = 0;
    if (!src) return;
    while (src[i] != '\0' && (*pos) < cap - 1) {
        dst[(*pos)++] = src[i++];
    }
    dst[*pos] = '\0';
}

static void buf_append_u64(char* dst, int* pos, int cap, uint64_t val) {
    char tmp[32];
    int idx = 0;

    if (val == 0) {
        buf_append(dst, pos, cap, "0");
        return;
    }

    while (val > 0 && idx < (int)sizeof(tmp) - 1) {
        tmp[idx++] = (char)('0' + (val % 10ULL));
        val /= 10ULL;
    }

    while (idx > 0 && (*pos) < cap - 1) {
        dst[(*pos)++] = tmp[--idx];
    }
    dst[*pos] = '\0';
}

const char* doge_ascii[DOGE_ASCII_LINES] = {
    "                 ;i.                                   ",
    "                  M$L                    .;i.          ",
    "                  M$Y;                .;iii;;.         ",
    "                 ;$YY$i._           .iiii;;;;;         ",
    "                .iiiYYYYYYiiiii;;;;i;iii;; ;;;         ",
    "              .;iYYYYYYiiiiiiYYYiiiiiii;;  ;;;         ",
    "           .YYYY$$$$YYYYYYYYYYYYYYYYiii;; ;;;;         ",
    "         .YYY$$$$$$YYYYYY$$$$iiiY$$$$$$$ii;;;;         ",
    "        :YYYF`,  TYYYYY$$$$$YYYYYYYi$$$$$iiiii;        ",
    "       Y$MM: \\\\  :YYYY$$P\"````\"T$YYMMMMMMMMiiYY.       ",
    "     `.;\\\\[M\\\\]b.,dYY\\\\[Yi; .( .YYMMMMM$MMMMMMYY       ",
    "    .._MMMMM!YYYYYYYYYi;.`\\\\\"  .;iiMM$$MMMMMMMYY       ",
    "    ._$MMMP` ```\"\"4$$$$$iiiiiiii$MMMM$MMMMMMMMY;       ",
    "     MMMM$:       :$$$$$$$MMMMMMMMMMM$$MMMMMMMYYL      ",
    "    :MMMM$$.    .;PPb$$$$MMMMMMMMMM$$$$MMMMMMiYYU:     ",
    "     iMM$$;;: ;;;;i$$$$$$$MMMMM$$$$MMMMMMMMMMYYYYY     ",
    "     `$$$$i .. ``:iiii!*\"``.$$$$$$$$$MMMMMMM$YiYYY     ",
    "      :Y$$iii;;;.. ` ..;;i$$$$$$$$$MMMMMM$$YYYYiYY:    ",
    "       :$$$$$iiiiiii$$$$$$$$$$$MMMMMMMMMMYYYYiiYYYY.   ",
    "        `$$$$$$$$$$$$$$$$$$$$MMMMMMMM$YYYYYiiiYYYYYY   ",
    "         YY$$$$$$$$$$$$$$$$MMMMMMM$$YYYiiiiiiYYYYYYY   ",
    "        :YYYYYY$$$$$$$$$$$$$$$$$$YYYYYYYiiiiYYYYYYi'   "
};

void _start(void) {
    char cpu[64];
    char now[32];
    char ram_line[128];
    char uptime_line[64];
    char time_line[64];
    char row_buf[ROW_BUF_SIZE];

    memset((void*)cpu, 0, sizeof(cpu));
    memset((void*)now, 0, sizeof(now));

    uint64_t usable_ram = 0;
    uint64_t total_ram = get_ram_bytes(&usable_ram);
    uint64_t secs = uptime();

    if (get_cpu_name(cpu, sizeof(cpu)) < 0) {
        cpu[0] = '?';
        cpu[1] = '\0';
    }
    if (get_time_str(now, sizeof(now)) < 0) {
        now[0] = '?';
        now[1] = '\0';
    }

    int p = 0;
    ram_line[0] = '\0';
    buf_append(ram_line, &p, sizeof(ram_line), "RAM    : ");
    buf_append_u64(ram_line, &p, sizeof(ram_line), bytes_to_mib(usable_ram));
    buf_append(ram_line, &p, sizeof(ram_line), " MiB used / ");
    buf_append_u64(ram_line, &p, sizeof(ram_line), bytes_to_mib(total_ram));
    buf_append(ram_line, &p, sizeof(ram_line), " MiB total");

    p = 0;
    uptime_line[0] = '\0';
    buf_append(uptime_line, &p, sizeof(uptime_line), "Uptime : ");
    buf_append_u64(uptime_line, &p, sizeof(uptime_line), secs);
    buf_append(uptime_line, &p, sizeof(uptime_line), " s");

    p = 0;
    time_line[0] = '\0';
    buf_append(time_line, &p, sizeof(time_line), "Time   : ");
    buf_append(time_line, &p, sizeof(time_line), now);

    const char* info_lines[6] = {
        "=== WindogeOS System Information ===",
        "",
        ram_line,
        uptime_line,
        time_line,
        "-------------------"
    };

    char cpu_line[128];
    p = 0;
    cpu_line[0] = '\0';
    buf_append(cpu_line, &p, sizeof(cpu_line), "CPU    : ");
    buf_append(cpu_line, &p, sizeof(cpu_line), cpu);
    info_lines[1] = cpu_line;

    int info_count = 6;
    int info_start = (DOGE_ASCII_LINES - info_count) / 2;
    if (info_start < 0) info_start = 0;

    for (int row = 0; row < DOGE_ASCII_LINES; row++) {
        int pos = 0;
        row_buf[0] = '\0';

        const char* art = doge_ascii[row];
        int art_len = str_len(art);
        if (art_len > DOGE_ART_WIDTH) art_len = DOGE_ART_WIDTH;

        for (int i = 0; i < art_len && pos < ROW_BUF_SIZE - 1; i++) {
            row_buf[pos++] = art[i];
        }
        for (int i = art_len; i < DOGE_ART_WIDTH && pos < ROW_BUF_SIZE - 1; i++) {
            row_buf[pos++] = ' ';
        }
        row_buf[pos] = '\0';

        int info_idx = row - info_start;
        if (info_idx >= 0 && info_idx < info_count) {
            buf_append(row_buf, &pos, ROW_BUF_SIZE, "   ");
            buf_append(row_buf, &pos, ROW_BUF_SIZE, info_lines[info_idx]);
        }

        printlnf("%s", row_buf);
    }

    doge_exit();
    while (1);
}