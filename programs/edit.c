#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"
#include "../dogec/string.h"

#define TERMINAL_COLS   160
#define TERMINAL_ROWS   67

#define KEY_BACKSPACE   0x008
#define KEY_DEL         0x07F
#define KEY_ENTER       0x00A
#define KEY_ESC         0x01B
#define KEY_CTRL_O      15
#define KEY_CTRL_N      14
#define KEY_CTRL_X      24

#define MAX_LINES       4096
#define MAX_LINE_LEN    256
#define MAX_FILE_SIZE   65536

#define TOP_MARGIN      0
#define BOTTOM_MARGIN   1
#define VIEWPORT_ROWS   (TERMINAL_ROWS - TOP_MARGIN - BOTTOM_MARGIN)

static char lines[MAX_LINES][MAX_LINE_LEN];
static uint32_t line_lens[MAX_LINES];
static uint32_t total_lines;

static uint32_t cursor_col;
static uint32_t cursor_row;

static uint32_t scroll_row;
static uint32_t scroll_col;

static char current_filename[128];
static bool is_modified;
static bool should_quit;
static char status_message[128];

static size_t cstr_len(const char *s) {
    size_t n = 0;
    while (s && s[n] != '\0') {
        n++;
    }
    return n;
}

static void cstr_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (i + 1 < cap && src[i] != '\0') {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static uint32_t get_line_num_width(void) {
    uint32_t digits = 1;
    uint32_t n = (total_lines > 0) ? total_lines : 1;
    while (n >= 10) {
        n /= 10;
        digits++;
    }
    return (digits < 2) ? 2 : digits;
}

static uint32_t get_left_margin(void) {
    return get_line_num_width() + 1;
}

static uint32_t get_viewport_cols(void) {
    uint32_t left = get_left_margin();
    if (TERMINAL_COLS <= left + 1) return 1;
    return TERMINAL_COLS - left - 1;
}

static void format_line_number(char *out, size_t cap, uint32_t line_no, uint32_t width) {
    if (!out || cap == 0) return;
    if (width >= cap) width = (uint32_t)(cap - 1);

    char tmp[16];
    uint32_t d = 0;
    uint32_t v = line_no;
    if (v == 0) {
        tmp[d++] = '0';
    } else {
        while (v > 0 && d < 15) {
            tmp[d++] = (char)('0' + (v % 10));
            v /= 10;
        }
    }

    uint32_t pad = (width > d) ? (width - d) : 0;
    uint32_t pos = 0;
    for (uint32_t i = 0; i < pad && pos < width; i++) {
        out[pos++] = ' ';
    }
    for (uint32_t i = d; i > 0 && pos < width; i--) {
        out[pos++] = tmp[i - 1];
    }
    out[pos++] = ' ';
    out[pos] = '\0';
}

static void set_status_message(const char *message) {
    cstr_copy(status_message, sizeof(status_message), message ? message : "");
}

static int text_equal(const char *left, const char *right) {
    if (!left || !right) return 0;
    while (*left != '\0' && *right != '\0' && *left == *right) {
        left++;
        right++;
    }
    return *left == '\0' && *right == '\0';
}

static int copy_text(char *destination, size_t capacity, const char *source) {
    size_t length = cstr_len(source);
    if (length == 0 || length >= capacity) {
        return -1;
    }
    memcpy(destination, source, length + 1);
    return 0;
}

static void reset_editor_buffer(void) {
    for (size_t i = 0; i < MAX_LINES; i++) {
        lines[i][0] = '\0';
        line_lens[i] = 0;
    }
    total_lines = 1;
    cursor_col = 0;
    cursor_row = 0;
    scroll_row = 0;
    scroll_col = 0;
    is_modified = false;
}

static bool load_file_from_disk(const char *filename) {
    if (!filename || filename[0] == '\0') {
        return false;
    }

    size_t name_len = cstr_len(filename);
    if (name_len >= sizeof(current_filename)) {
        return false;
    }

    char requested_filename[sizeof(current_filename)];
    memcpy(requested_filename, filename, name_len + 1);

    static char raw_buf[MAX_FILE_SIZE + 1];
    int64_t bytes_read = 0;

    if (fs_exists(requested_filename)) {
        doge_fs_stat_t file_stat;
        memset(&file_stat, 0, sizeof(file_stat));
        if (fs_stat(requested_filename, &file_stat) < 0 ||
            file_stat.size > MAX_FILE_SIZE) {
            return false;
        }
        if (file_stat.size > 0) {
            bytes_read = fs_read(requested_filename, raw_buf, sizeof(raw_buf) - 1);
            if (bytes_read < 0) {
                return false;
            }
        }
        raw_buf[bytes_read] = '\0';
    }

    uint32_t required_lines = 1;
    for (int64_t i = 0; i < bytes_read; i++) {
        if (raw_buf[i] == '\n') {
            required_lines++;
        }
    }
    if (required_lines > MAX_LINES) {
        return false;
    }

    reset_editor_buffer();
    memcpy(current_filename, requested_filename, name_len + 1);
    if (bytes_read == 0) {
        return true;
    }

    uint32_t r = 0, c = 0;
    for (int64_t i = 0; i < bytes_read && r < MAX_LINES; i++) {
        char ch = raw_buf[i];
        if (ch == '\r') continue;

        if (ch == '\n') {
            lines[r][c] = '\0';
            line_lens[r] = c;
            r++;
            c = 0;
        } else if (c < MAX_LINE_LEN - 1) {
            lines[r][c++] = ch;
        }
    }

    if (r >= MAX_LINES) {
        total_lines = MAX_LINES;
        is_modified = false;
        return true;
    }

    lines[r][c] = '\0';
    line_lens[r] = c;
    total_lines = r + 1;
    is_modified = false;
    return true;
}

static bool save_file_to_disk(void) {
    static char save_buf[MAX_FILE_SIZE + 1];
    uint32_t ptr = 0;

    for (uint32_t i = 0; i < total_lines; i++) {
        for (uint32_t j = 0; j < line_lens[i]; j++) {
            if (ptr >= sizeof(save_buf) - 1) return false;
            save_buf[ptr++] = lines[i][j];
        }
        if (i < total_lines - 1) {
            if (ptr >= sizeof(save_buf) - 1) return false;
            save_buf[ptr++] = '\n';
        }
    }
    save_buf[ptr] = '\0';

    if (fs_write_all(current_filename, save_buf, ptr) != 0) {
        return false;
    }

    is_modified = false;
    return true;
}

static void build_full_bar(char *out, size_t cap, const char *left_text, const char *right_text) {
    if (!out || cap == 0) return;

    int bar_w = (TERMINAL_COLS > 1) ? (TERMINAL_COLS - 1) : 1;
    if ((size_t)bar_w >= cap) bar_w = (int)(cap - 1);

    char line_buf[TERMINAL_COLS + 1];
    for (int i = 0; i < bar_w; i++) {
        line_buf[i] = ' ';
    }
    line_buf[bar_w] = '\0';

    int pos = 0;
    if (left_text && pos < bar_w) {
        line_buf[pos++] = ' ';
        for (int i = 0; left_text[i] != '\0' && pos < bar_w; i++) {
            line_buf[pos++] = left_text[i];
        }
    }

    if (right_text && right_text[0] != '\0') {
        int rlen = (int)cstr_len(right_text);
        int rstart = bar_w - rlen - 1;
        if (rstart < pos + 1) {
            rstart = pos + 1;
        }
        for (int i = 0; i < rlen && (rstart + i) < bar_w; i++) {
            line_buf[rstart + i] = right_text[i];
        }
    }

    snprintf(out, cap, "\x1b[37;100m%s\x1b[0m", line_buf);
}

static void render_status_bar(void) {
    static char prev_bar[512];
    char cur_bar[512];
    const char *controls = "^S:Save ^X:Quit ^O:Open ^N:New ^G:Goto ^F:Find";

    if (status_message[0] != '\0') {
        build_full_bar(cur_bar, sizeof(cur_bar), status_message, controls);
    } else {
        char left_info[256];
        snprintf(left_info, sizeof(left_info), "%s%s  Ln %u, Col %u",
                 current_filename,
                 is_modified ? "[*]" : "",
                 cursor_row + 1,
                 cursor_col + 1);
        build_full_bar(cur_bar, sizeof(cur_bar), left_info, controls);
    }

    if (strcmp(cur_bar, prev_bar) == 0) {
        return;
    }

    strcpy(prev_bar, cur_bar);
    printf("\x1b[%u;1H%s", TERMINAL_ROWS, cur_bar);
}

static bool status_bar_prompt(const char *prompt_label, char *buf, size_t buf_size) {
    size_t len = 0;
    buf[0] = '\0';

    for (;;) {
        char prompt_text[256];
        int p = 0;
        for (int i = 0; prompt_label[i] != '\0' && p < (int)sizeof(prompt_text) - 2; i++) {
            prompt_text[p++] = prompt_label[i];
        }
        for (size_t i = 0; i < len && p < (int)sizeof(prompt_text) - 2; i++) {
            prompt_text[p++] = buf[i];
        }
        prompt_text[p++] = '_';
        prompt_text[p] = '\0';

        char bar_out[512];
        build_full_bar(bar_out, sizeof(bar_out), prompt_text, "ESC:Cancel  ENTER:OK");
        printf("\x1b[%u;1H%s", TERMINAL_ROWS, bar_out);

        int k = getkey();
        if (k < 0) {
            wait(10);
            continue;
        }

        if (k == KEY_ENTER || k == '\r' || k == '\n') {
            buf[len] = '\0';
            render_status_bar();
            return true;
        }
        if (k == KEY_ESC) {
            render_status_bar();
            return false;
        }
        if (k == KEY_BACKSPACE || k == KEY_DEL) {
            if (len > 0) {
                len--;
                buf[len] = '\0';
            }
        } else if (k >= 32 && k <= 126) {
            if (len + 1 < buf_size) {
                buf[len++] = (char)k;
                buf[len] = '\0';
            }
        }
    }
}

static void render_editor(void) {
    static char prev_rows[VIEWPORT_ROWS][TERMINAL_COLS + 64];
    static bool prev_valid = false;
    static uint32_t prev_gutter_w = 0;

    uint32_t num_w = get_line_num_width();
    uint32_t left_margin = get_left_margin();
    uint32_t view_cols = get_viewport_cols();

    if (prev_valid && prev_gutter_w != num_w) {
        prev_valid = false;
    }
    prev_gutter_w = num_w;

    if (cursor_row < scroll_row) {
        scroll_row = cursor_row;
    }
    if (cursor_row >= scroll_row + VIEWPORT_ROWS) {
        scroll_row = cursor_row - VIEWPORT_ROWS + 1;
    }
    if (cursor_col < scroll_col) {
        scroll_col = cursor_col;
    }
    if (cursor_col >= scroll_col + view_cols) {
        scroll_col = cursor_col - view_cols + 1;
    }

    char body_buf[TERMINAL_COLS + 2];

    for (uint32_t screen_y = 0; screen_y < VIEWPORT_ROWS; screen_y++) {
        uint32_t file_y = scroll_row + screen_y;
        char row_out[TERMINAL_COLS + 64];
        char num_prefix[32];

        if (file_y < total_lines) {
            char num_str[16];
            format_line_number(num_str, sizeof(num_str), file_y + 1, num_w);
            snprintf(num_prefix, sizeof(num_prefix), "\x1b[36m%s\x1b[0m", num_str);
        } else {
            uint32_t i = 0;
            while (i < left_margin && i < sizeof(num_prefix) - 1) {
                num_prefix[i++] = ' ';
            }
            num_prefix[i] = '\0';
        }

        uint32_t char_idx = 0;
        bool has_cursor_here = false;
        uint32_t cursor_slot = 0;

        if (file_y < total_lines) {
            uint32_t len = line_lens[file_y];
            if (scroll_col < len) {
                uint32_t render_len = len - scroll_col;
                if (render_len > view_cols) {
                    render_len = view_cols;
                }
                for (uint32_t x = 0; x < render_len; x++) {
                    body_buf[char_idx++] = lines[file_y][scroll_col + x];
                }
            }
            if (file_y == cursor_row && cursor_col >= scroll_col &&
                cursor_col <= scroll_col + view_cols) {
                has_cursor_here = true;
                cursor_slot = cursor_col - scroll_col;
                if (cursor_slot > char_idx) {
                    cursor_slot = char_idx;
                }
            }
        }

        while (char_idx < view_cols) {
            body_buf[char_idx++] = ' ';
        }
        body_buf[view_cols] = '\0';

        if (has_cursor_here && cursor_slot < view_cols) {
            char saved = body_buf[cursor_slot];
            body_buf[cursor_slot] = '\0';
            snprintf(row_out, sizeof(row_out), "%s%s\x1b[30;47m%c\x1b[0m%s",
                     num_prefix,
                     body_buf,
                     saved,
                     &body_buf[cursor_slot + 1]);
        } else {
            snprintf(row_out, sizeof(row_out), "%s%s", num_prefix, body_buf);
        }

        if (!prev_valid || strcmp(row_out, prev_rows[screen_y]) != 0) {
            strcpy(prev_rows[screen_y], row_out);
            printf("\x1b[%u;1H%s", screen_y + TOP_MARGIN + 1, row_out);
        }
    }

    prev_valid = true;
    render_status_bar();
}

static void insert_char(char c) {
    if (line_lens[cursor_row] >= MAX_LINE_LEN - 1) return;

    for (int i = (int)line_lens[cursor_row]; i >= (int)cursor_col; i--) {
        lines[cursor_row][i + 1] = lines[cursor_row][i];
    }

    lines[cursor_row][cursor_col] = c;
    line_lens[cursor_row]++;
    cursor_col++;
    is_modified = true;
}

static void insert_newline(void) {
    if (total_lines >= MAX_LINES) return;

    for (int i = (int)total_lines; i > (int)cursor_row + 1; i--) {
        memcpy(lines[i], lines[i - 1], MAX_LINE_LEN);
        line_lens[i] = line_lens[i - 1];
    }

    uint32_t tail_len = line_lens[cursor_row] - cursor_col;
    memcpy(lines[cursor_row + 1], &lines[cursor_row][cursor_col], tail_len);
    lines[cursor_row + 1][tail_len] = '\0';
    line_lens[cursor_row + 1] = tail_len;

    lines[cursor_row][cursor_col] = '\0';
    line_lens[cursor_row] = cursor_col;

    total_lines++;
    cursor_row++;
    cursor_col = 0;
    is_modified = true;
}

static void delete_char(void) {
    if (cursor_col > 0) {
        for (uint32_t i = cursor_col - 1; i < line_lens[cursor_row]; i++) {
            lines[cursor_row][i] = lines[cursor_row][i + 1];
        }
        line_lens[cursor_row]--;
        cursor_col--;
        is_modified = true;
    } else if (cursor_row > 0) {
        uint32_t prev_len = line_lens[cursor_row - 1];
        uint32_t curr_len = line_lens[cursor_row];

        if (prev_len + curr_len < MAX_LINE_LEN) {
            memcpy(&lines[cursor_row - 1][prev_len], lines[cursor_row], curr_len + 1);
            line_lens[cursor_row - 1] += curr_len;

            for (uint32_t i = cursor_row; i < total_lines - 1; i++) {
                memcpy(lines[i], lines[i + 1], MAX_LINE_LEN);
                line_lens[i] = line_lens[i + 1];
            }

            total_lines--;
            cursor_row--;
            cursor_col = prev_len;
            is_modified = true;
        }
    }
}

static void editor_goto_line(void) {
    char buf[16];
    memset(buf, 0, sizeof(buf));
    if (!status_bar_prompt("Goto line: ", buf, sizeof(buf)) || buf[0] == '\0') {
        return;
    }
    uint32_t target = 0;
    for (int i = 0; buf[i] >= '0' && buf[i] <= '9'; i++) {
        target = target * 10U + (uint32_t)(buf[i] - '0');
    }
    if (target > 0 && target <= total_lines) {
        cursor_row = target - 1;
        if (cursor_col > line_lens[cursor_row]) {
            cursor_col = line_lens[cursor_row];
        }
    }
}

static void editor_find(void) {
    char query[64];
    memset(query, 0, sizeof(query));
    if (!status_bar_prompt("Find: ", query, sizeof(query)) || query[0] == '\0') {
        return;
    }

    uint32_t q_len = (uint32_t)cstr_len(query);
    if (q_len == 0) return;

    uint32_t start_r = cursor_row;
    uint32_t start_c = cursor_col + 1;

    for (uint32_t r = 0; r < total_lines; r++) {
        uint32_t check_r = (start_r + r) % total_lines;
        uint32_t line_len = line_lens[check_r];
        if (line_len == 0) continue;

        for (uint32_t c = 0; c < line_len; c++) {
            if (r == 0 && c < start_c) continue;
            if (c + q_len > line_len) continue;

            bool match = true;
            for (uint32_t q = 0; q < q_len; q++) {
                if (lines[check_r][c + q] != query[q]) {
                    match = false;
                    break;
                }
            }
            if (match) {
                cursor_row = check_r;
                cursor_col = c;
                return;
            }
        }
    }
    set_status_message("Not found");
}

static bool editor_confirm_changes(void) {
    if (!is_modified) {
        return true;
    }

    char answer[8];
    memset(answer, 0, sizeof(answer));
    if (!status_bar_prompt("Save changes? (y/n): ", answer, sizeof(answer)) || answer[0] == '\0') {
        return false;
    }
    if (answer[0] == 'y' || answer[0] == 'Y') {
        if (!save_file_to_disk()) {
            set_status_message("Unable to save file (size limit or I/O error)");
            return false;
        }
        return true;
    }
    return answer[0] == 'n' || answer[0] == 'N';
}

static void editor_open_file(void) {
    char filename[sizeof(current_filename)];
    memset(filename, 0, sizeof(filename));
    if (!status_bar_prompt("Open file: ", filename, sizeof(filename)) || filename[0] == '\0') {
        return;
    }
    if (!fs_exists(filename)) {
        set_status_message("File not found");
        return;
    }
    if (!editor_confirm_changes()) {
        return;
    }
    if (!load_file_from_disk(filename)) {
        set_status_message("Unable to load: exceeds 64 KiB or 4096 lines");
    }
}

static void editor_new_file(void) {
    char filename[sizeof(current_filename)];
    memset(filename, 0, sizeof(filename));
    if (!status_bar_prompt("New file name: ", filename, sizeof(filename)) || filename[0] == '\0') {
        return;
    }
    if (fs_exists(filename)) {
        set_status_message("File already exists");
        return;
    }
    if (!editor_confirm_changes()) {
        return;
    }
    if (!load_file_from_disk(filename)) {
        set_status_message("Unable to create/open file");
    }
}

void _start(int argc, char **argv) {
    const char *target_arg = (argc > 1 && argv && argv[1]) ? argv[1] :
                             ((argc == 1 && argv && argv[0]) ? argv[0] : NULL);

    if (target_arg != NULL &&
        (text_equal(target_arg, "--help") || text_equal(target_arg, "--version"))) {
        printf("%s\n", text_equal(target_arg, "--help") ? "Usage: edit <file>" : "Dogeedit v2.3");
        doge_exit();
    }

    if (target_arg == NULL || target_arg[0] == '\0' ||
        copy_text(current_filename, sizeof(current_filename), target_arg) != 0) {
        printf("Usage: edit <file>\n");
        doge_exit();
    }

    clear();
    status_message[0] = '\0';
    should_quit = false;

    if (!load_file_from_disk(current_filename)) {
        printf("Unable to read file.\n");
        doge_exit();
    }

    bool needs_redraw = true;

    while (!should_quit) {
        if (needs_redraw) {
            render_editor();
            needs_redraw = false;
        }

        int k = getkey();
        if (k < 0) {
            wait(10);
            continue;
        }

        status_message[0] = '\0';

        switch (k) {
            case KEY_UP:
                if (cursor_row > 0) {
                    cursor_row--;
                    if (cursor_col > line_lens[cursor_row]) {
                        cursor_col = line_lens[cursor_row];
                    }
                    needs_redraw = true;
                }
                break;

            case KEY_DOWN:
                if (cursor_row < total_lines - 1) {
                    cursor_row++;
                    if (cursor_col > line_lens[cursor_row]) {
                        cursor_col = line_lens[cursor_row];
                    }
                    needs_redraw = true;
                }
                break;

            case KEY_LEFT:
                if (cursor_col > 0) {
                    cursor_col--;
                    needs_redraw = true;
                } else if (cursor_row > 0) {
                    cursor_row--;
                    cursor_col = line_lens[cursor_row];
                    needs_redraw = true;
                }
                break;

            case KEY_RIGHT:
                if (cursor_col < line_lens[cursor_row]) {
                    cursor_col++;
                    needs_redraw = true;
                } else if (cursor_row < total_lines - 1) {
                    cursor_row++;
                    cursor_col = 0;
                    needs_redraw = true;
                }
                break;

            case KEY_BACKSPACE:
            case KEY_DEL:
                delete_char();
                needs_redraw = true;
                break;

            case KEY_ENTER:
            case '\r':
                insert_newline();
                needs_redraw = true;
                break;

            case KEY_CTRL_S:
                if (!save_file_to_disk()) {
                    set_status_message("Unable to save file (size limit or I/O error)");
                } else {
                    set_status_message("Saved");
                }
                needs_redraw = true;
                break;

            case KEY_CTRL_X:
            case KEY_CTRL_Q:
                should_quit = true;
                break;

            case KEY_CTRL_O:
                editor_open_file();
                needs_redraw = true;
                break;

            case KEY_CTRL_N:
                editor_new_file();
                needs_redraw = true;
                break;

            case KEY_CTRL_F:
                editor_find();
                needs_redraw = true;
                break;

            case KEY_CTRL_G:
                editor_goto_line();
                needs_redraw = true;
                break;

            default:
                if (k >= 32 && k <= 126) {
                    insert_char((char)k);
                    needs_redraw = true;
                }
                break;
        }
    }

    clear();
    doge_exit();
}