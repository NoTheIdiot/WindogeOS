#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"
#include "../dogec/string.h"

#define VI_COLS         160
#define VI_ROWS         67
#define VI_LINES        256
#define VI_LINE_LEN     160
#define VI_SCREEN_LINES (VI_ROWS - 2)
#define VI_VIEW_COLS    (VI_COLS - 1)

enum {
    MODE_NORMAL,
    MODE_INSERT,
    MODE_REPLACE,
    MODE_REPLACE_CHAR
};

static char text[VI_LINES][VI_LINE_LEN];
static char filename[96];
static char message[128];
static int line_count;
static int row;
static int col;
static int dirty;

static int length(const char *s) {
    int n = 0;
    while (s && s[n]) n++;
    return n;
}

static void copy(char *dst, const char *src, int cap) {
    int i = 0;
    if (!dst || cap <= 0) return;
    if (src) {
        while (i < cap - 1 && src[i]) {
            dst[i] = src[i];
            i++;
        }
    }
    dst[i] = '\0';
}

static void set_message(const char *value) {
    copy(message, value ? value : "", sizeof(message));
}

static void append_str(char *dst, size_t cap, size_t *pos, const char *src) {
    if (!dst || !pos || !src || *pos + 1 >= cap) return;
    size_t i = 0;
    while (src[i] != '\0' && *pos + 1 < cap) {
        dst[(*pos)++] = src[i++];
    }
    dst[*pos] = '\0';
}

static void append_ch(char *dst, size_t cap, size_t *pos, char ch) {
    if (!dst || !pos || *pos + 1 >= cap) return;
    dst[(*pos)++] = ch;
    dst[(*pos)] = '\0';
}

static void format_screen_row(char *out, size_t cap, const char *s, int cursor_pos, bool add_nl) {
    size_t pos = 0;
    out[0] = '\0';

    int line_length = length(s);
    int left = 0;
    if (cursor_pos >= VI_VIEW_COLS) {
        left = cursor_pos - VI_VIEW_COLS + 1;
    }

    int printed = 0;
    for (int x = left; x <= line_length && printed < VI_VIEW_COLS; x++) {
        if (cursor_pos >= 0 && x == cursor_pos) {
            append_ch(out, cap, &pos, '|');
            printed++;
            if (printed >= VI_VIEW_COLS) break;
        }
        if (x < line_length) {
            append_ch(out, cap, &pos, s[x]);
            printed++;
        }
    }

    while (printed < VI_VIEW_COLS) {
        append_ch(out, cap, &pos, ' ');
        printed++;
    }

    if (add_nl) {
        append_ch(out, cap, &pos, '\n');
    }
}

static void write_row_if_changed(int screen_y, const char *new_row, char prev[VI_ROWS][VI_COLS + 4], bool *valid) {
    if (!(*valid) || strcmp(new_row, prev[screen_y]) != 0) {
        copy(prev[screen_y], new_row, VI_COLS + 4);
        char move_seq[32];
        snprintf(move_seq, sizeof(move_seq), "\x1b[%d;1H", screen_y + 1);
        print_str(move_seq);
        print_str(new_row);
    }
}

static int read_command(char *out, int cap) {
    int n = 0;
    out[0] = '\0';
    for (;;) {
        int key = getkey();
        if (key < 0) {
            wait(10);
            continue;
        }
        if (key == 27) return 0;
        if (key == '\r' || key == '\n') {
            return 1;
        }
        if ((key == 8 || key == 127) && n > 0) {
            out[--n] = '\0';
        } else if (key >= 32 && key < 127 && n < cap - 1) {
            out[n++] = (char)key;
            out[n] = '\0';
        }

        char cmd_line[VI_COLS + 4];
        size_t pos = 0;
        cmd_line[0] = '\0';
        append_ch(cmd_line, sizeof(cmd_line), &pos, ':');
        append_str(cmd_line, sizeof(cmd_line), &pos, out);
        while ((int)pos < VI_COLS - 1) {
            append_ch(cmd_line, sizeof(cmd_line), &pos, ' ');
        }

        char move_seq[32];
        snprintf(move_seq, sizeof(move_seq), "\x1b[%d;1H", VI_ROWS);
        print_str(move_seq);
        print_str(cmd_line);
    }
}

static void insert_char(char ch, int replace) {
    int line_length = length(text[row]);
    if (replace && col < line_length) {
        text[row][col++] = ch;
    } else {
        if (line_length >= VI_LINE_LEN - 1) return;
        for (int i = line_length; i >= col; i--) {
            text[row][i + 1] = text[row][i];
        }
        text[row][col++] = ch;
    }
    dirty = 1;
}

static void split_line(void) {
    if (line_count >= VI_LINES) return;

    char tail[VI_LINE_LEN];
    copy(tail, text[row] + col, VI_LINE_LEN);
    text[row][col] = '\0';
    for (int i = line_count; i > row + 1; i--) {
        copy(text[i], text[i - 1], VI_LINE_LEN);
    }
    copy(text[row + 1], tail, VI_LINE_LEN);
    line_count++;
    row++;
    col = 0;
    dirty = 1;
}

static void delete_line(void) {
    if (line_count > 1) {
        for (int i = row; i < line_count - 1; i++) {
            copy(text[i], text[i + 1], VI_LINE_LEN);
        }
        line_count--;
        if (row >= line_count) row = line_count - 1;
    } else {
        text[0][0] = '\0';
    }
    col = 0;
    dirty = 1;
}

static void delete_char_at_cursor(void) {
    int line_length = length(text[row]);
    if (col >= line_length) return;
    for (int i = col; i < line_length; i++) {
        text[row][i] = text[row][i + 1];
    }
    dirty = 1;
}

static void join_next_line(void) {
    if (row + 1 >= line_count) return;

    int line_length = length(text[row]);
    int next_length = length(text[row + 1]);
    int add_space = line_length > 0 && next_length > 0;
    if (line_length + add_space + next_length >= VI_LINE_LEN) return;
    if (add_space) text[row][line_length++] = ' ';
    copy(text[row] + line_length, text[row + 1], VI_LINE_LEN - line_length);
    for (int i = row + 1; i < line_count - 1; i++) {
        copy(text[i], text[i + 1], VI_LINE_LEN);
    }
    line_count--;
    col = line_length ? line_length - 1 : 0;
    dirty = 1;
}

static int save_file(const char *new_filename) {
    if (new_filename && new_filename[0]) {
        copy(filename, new_filename, sizeof(filename));
    }
    if (!filename[0]) {
        set_message("No file name");
        return 0;
    }

    FILE *fp = fopen(filename, "w");
    if (!fp) {
        set_message("Cannot write file");
        return 0;
    }
    for (int i = 0; i < line_count; i++) {
        size_t line_length = (size_t)length(text[i]);
        if (fwrite(text[i], 1, line_length, fp) != line_length ||
            fputc('\n', fp) == EOF) {
            fclose(fp);
            set_message("Write failed");
            return 0;
        }
    }
    if (fclose(fp) == EOF) {
        set_message("Write failed");
        return 0;
    }
    dirty = 0;
    set_message("\"written\"");
    return 1;
}

static void load_file(void) {
    FILE *fp = fopen(filename, "r");
    if (!fp) {
        set_message("New file");
        return;
    }

    int r = 0;
    int c = 0;
    int ch;
    while ((ch = fgetc(fp)) >= 0) {
        if (ch == '\r') continue;
        if (ch == '\n') {
            text[r][c] = '\0';
            if (r < VI_LINES - 1) {
                r++;
                c = 0;
            }
        } else if (c < VI_LINE_LEN - 1) {
            text[r][c++] = (char)ch;
            text[r][c] = '\0';
        }
    }
    text[r][c] = '\0';
    line_count = r + 1;
    fclose(fp);
    set_message("");
}

static int run_command(char *command) {
    while (*command == ' ' || *command == '\t') command++;
    char *argument = command;
    while (*argument && *argument != ' ' && *argument != '\t') argument++;
    if (*argument) {
        *argument++ = '\0';
        while (*argument == ' ' || *argument == '\t') argument++;
    }

    if (strcmp(command, "w") == 0) {
        save_file(argument);
        return 0;
    }
    if (strcmp(command, "wq") == 0 || strcmp(command, "x") == 0) {
        if (save_file(argument)) return 1;
        return 0;
    }
    if (strcmp(command, "q") == 0) {
        if (!dirty) return 1;
        set_message("No write since last change (use :q! to override)");
        return 0;
    }
    if (strcmp(command, "q!") == 0) return 1;

    set_message("Commands: :w  :q  :q!  :wq  :x");
    return 0;
}

static int is_word_char(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
           (ch >= '0' && ch <= '9') || ch == '_';
}

static void move_word_forward(void) {
    int line_length = length(text[row]);
    if (col < line_length && is_word_char(text[row][col])) {
        while (col < line_length && is_word_char(text[row][col])) col++;
    }
    while (col < line_length && !is_word_char(text[row][col])) col++;
    if (col >= line_length && row + 1 < line_count) {
        row++;
        col = 0;
        while (col < length(text[row]) && !is_word_char(text[row][col])) col++;
    }
}

static void move_word_backward(void) {
    if (col > 0) col--;
    while (row >= 0) {
        while (col > 0 && !is_word_char(text[row][col])) col--;
        while (col > 0 && is_word_char(text[row][col - 1])) col--;
        if (is_word_char(text[row][col]) || row == 0) break;
        row--;
        col = length(text[row]);
        if (col > 0) col--;
    }
}

static void move_word_end(void) {
    int line_length = length(text[row]);
    if (col < line_length) col++;
    while (row < line_count) {
        while (col < length(text[row]) && !is_word_char(text[row][col])) col++;
        while (col + 1 < length(text[row]) && is_word_char(text[row][col + 1])) col++;
        if (col < length(text[row])) break;
        if (++row >= line_count) {
            row = line_count - 1;
            col = length(text[row]);
            return;
        }
        col = 0;
    }
}

static void draw(int top, int mode, bool force_redraw) {
    static char prev_rows[VI_ROWS][VI_COLS + 4];
    static bool prev_valid = false;
    if (force_redraw) {
        prev_valid = false;
    }

    char row_buf[VI_COLS + 4];

    for (int y = 0; y < VI_SCREEN_LINES; y++) {
        int at = top + y;
        if (at >= line_count) {
            format_screen_row(row_buf, sizeof(row_buf), "~", -1, true);
        } else {
            format_screen_row(row_buf, sizeof(row_buf), text[at], at == row ? col : -1, true);
        }
        write_row_if_changed(y, row_buf, prev_rows, &prev_valid);
    }

    char info_raw[VI_COLS + 1];
    snprintf(info_raw, sizeof(info_raw), "\"%s\"%s  line %d of %d",
             filename[0] ? filename : "[No Name]", dirty ? " [+]" : "",
             row + 1, line_count);
    format_screen_row(row_buf, sizeof(row_buf), info_raw, -1, true);
    write_row_if_changed(VI_SCREEN_LINES, row_buf, prev_rows, &prev_valid);

    const char *bottom_raw = message;
    if (mode == MODE_INSERT) bottom_raw = "-- INSERT --";
    else if (mode == MODE_REPLACE) bottom_raw = "-- REPLACE --";
    else if (mode == MODE_REPLACE_CHAR) bottom_raw = "Replace character:";
    format_screen_row(row_buf, sizeof(row_buf), bottom_raw ? bottom_raw : "", -1, false);
    write_row_if_changed(VI_SCREEN_LINES + 1, row_buf, prev_rows, &prev_valid);

    prev_valid = true;
}

void _start(int argc, char **argv) {
    memset(text, 0, sizeof(text));
    line_count = 1;
    filename[0] = '\0';
    message[0] = '\0';
    if (argc > 1 && argv && argv[1]) {
        copy(filename, argv[1], sizeof(filename));
        load_file();
    }

    clear();
    int mode = MODE_NORMAL;
    int pending = 0;
    bool needs_redraw = true;
    bool force_redraw = true;

    for (;;) {
        int top = row >= VI_SCREEN_LINES ? row - VI_SCREEN_LINES + 1 : 0;
        if (needs_redraw) {
            draw(top, mode, force_redraw);
            needs_redraw = false;
            force_redraw = false;
        }

        int key = getkey();
        if (key < 0) {
            wait(10);
            continue;
        }

        if (mode == MODE_INSERT || mode == MODE_REPLACE) {
            if (key == 27) {
                mode = MODE_NORMAL;
                if (col > 0) col--;
                needs_redraw = true;
            } else if (key == '\r' || key == '\n') {
                split_line();
                needs_redraw = true;
            } else if (key == 8 || key == 127) {
                if (col > 0) {
                    int line_length = length(text[row]);
                    for (int i = col - 1; i < line_length; i++) {
                        text[row][i] = text[row][i + 1];
                    }
                    col--;
                    dirty = 1;
                    needs_redraw = true;
                } else if (row > 0) {
                    int previous_length = length(text[row - 1]);
                    if (previous_length + length(text[row]) < VI_LINE_LEN) {
                        copy(text[row - 1] + previous_length, text[row],
                             VI_LINE_LEN - previous_length);
                        for (int i = row; i < line_count - 1; i++) {
                            copy(text[i], text[i + 1], VI_LINE_LEN);
                        }
                        row--;
                        col = previous_length;
                        line_count--;
                        dirty = 1;
                        needs_redraw = true;
                    }
                }
            } else if (key >= 32 && key < 127) {
                insert_char((char)key, mode == MODE_REPLACE);
                needs_redraw = true;
            }
            continue;
        }

        if (mode == MODE_REPLACE_CHAR) {
            if (key == 27) {
                mode = MODE_NORMAL;
                needs_redraw = true;
            } else if (key >= 32 && key < 127) {
                int line_length = length(text[row]);
                if (col < line_length) {
                    text[row][col] = (char)key;
                    dirty = 1;
                }
                mode = MODE_NORMAL;
                needs_redraw = true;
            }
            continue;
        }

        if (pending) {
            int previous = pending;
            pending = 0;
            if (previous == 'd' && key == 'd') {
                delete_line();
                needs_redraw = true;
                continue;
            }
            if (previous == 'g' && key == 'g') {
                row = 0;
                col = 0;
                needs_redraw = true;
                continue;
            }
            if (previous == 'Z' && key == 'Z') {
                if (!dirty || save_file(NULL)) goto done;
                needs_redraw = true;
                continue;
            }
        }

        int line_length = length(text[row]);
        switch (key) {
            case 'h': case KEY_LEFT:
                if (col > 0) { col--; needs_redraw = true; }
                break;
            case 'l': case KEY_RIGHT:
                if (col + 1 < line_length) { col++; needs_redraw = true; }
                break;
            case 'j': case KEY_DOWN:
                if (row + 1 < line_count) {
                    row++;
                    if (col >= length(text[row]) && length(text[row]) > 0)
                        col = length(text[row]) - 1;
                    needs_redraw = true;
                }
                break;
            case 'k': case KEY_UP:
                if (row > 0) {
                    row--;
                    if (col >= length(text[row]) && length(text[row]) > 0)
                        col = length(text[row]) - 1;
                    needs_redraw = true;
                }
                break;
            case '0':
                col = 0;
                needs_redraw = true;
                break;
            case '^':
                col = 0;
                while (text[row][col] == ' ' || text[row][col] == '\t') col++;
                if (col >= length(text[row]) && length(text[row]) > 0)
                    col = length(text[row]) - 1;
                needs_redraw = true;
                break;
            case '$':
                col = line_length > 0 ? line_length - 1 : 0;
                needs_redraw = true;
                break;
            case 'w':
                move_word_forward();
                needs_redraw = true;
                break;
            case 'b':
                move_word_backward();
                needs_redraw = true;
                break;
            case 'e':
                move_word_end();
                needs_redraw = true;
                break;
            case 'G':
                row = line_count - 1;
                col = length(text[row]) > 0 ? length(text[row]) - 1 : 0;
                needs_redraw = true;
                break;
            case 'g':
            case 'd':
            case 'Z':
                pending = key;
                break;
            case 'i':
                mode = MODE_INSERT;
                needs_redraw = true;
                break;
            case 'a':
                if (col < line_length) col++;
                mode = MODE_INSERT;
                needs_redraw = true;
                break;
            case 'I':
                col = 0;
                mode = MODE_INSERT;
                needs_redraw = true;
                break;
            case 'A':
                col = line_length;
                mode = MODE_INSERT;
                needs_redraw = true;
                break;
            case 'o':
                col = line_length;
                split_line();
                mode = MODE_INSERT;
                needs_redraw = true;
                break;
            case 'O':
                col = 0;
                for (int i = line_count; i > row; i--) {
                    copy(text[i], text[i - 1], VI_LINE_LEN);
                }
                text[row][0] = '\0';
                line_count++;
                dirty = 1;
                mode = MODE_INSERT;
                needs_redraw = true;
                break;
            case 'x':
                delete_char_at_cursor();
                needs_redraw = true;
                break;
            case 'X':
                if (col > 0) {
                    col--;
                    delete_char_at_cursor();
                    needs_redraw = true;
                }
                break;
            case 'D':
                if (col < line_length) {
                    text[row][col] = '\0';
                    dirty = 1;
                    needs_redraw = true;
                }
                break;
            case 'J':
                join_next_line();
                needs_redraw = true;
                break;
            case 'r':
                mode = MODE_REPLACE_CHAR;
                needs_redraw = true;
                break;
            case 'R':
                mode = MODE_REPLACE;
                needs_redraw = true;
                break;
            case ':': {
                char command[128];
                char cmd_prompt[VI_COLS + 4];
                size_t p = 0;
                cmd_prompt[0] = '\0';
                append_ch(cmd_prompt, sizeof(cmd_prompt), &p, ':');
                while ((int)p < VI_COLS - 1) {
                    append_ch(cmd_prompt, sizeof(cmd_prompt), &p, ' ');
                }
                char move_seq[32];
                snprintf(move_seq, sizeof(move_seq), "\x1b[%d;1H", VI_ROWS);
                print_str(move_seq);
                print_str(cmd_prompt);

                if (read_command(command, sizeof(command)) &&
                    run_command(command)) {
                    goto done;
                }
                force_redraw = true;
                needs_redraw = true;
                break;
            }
            default:
                break;
        }
    }

done:
    clear();
    doge_exit();
}