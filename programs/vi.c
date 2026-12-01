#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"
#include "../dogec/string.h"

#define VI_LINES 96
#define VI_LINE_LEN 96
#define VI_SCREEN_LINES 18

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
    while (s[n]) n++;
    return n;
}

static void copy(char *dst, const char *src, int cap) {
    int i = 0;
    while (i < cap - 1 && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void set_message(const char *value) {
    copy(message, value, sizeof(message));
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
            putchar('\n');
            return 1;
        }
        if ((key == 8 || key == 127) && n > 0) {
            out[--n] = '\0';
            printf("\b \b");
        } else if (key >= 32 && key < 127 && n < cap - 1) {
            out[n++] = (char)key;
            out[n] = '\0';
            putchar(key);
        }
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

static void draw(int top, int mode) {
    clear();
    for (int y = 0; y < VI_SCREEN_LINES; y++) {
        int at = top + y;
        if (at >= line_count) {
            puts("~");
            continue;
        }

        int line_length = length(text[at]);
        for (int x = 0; x <= line_length; x++) {
            if (at == row && x == col) putchar('|');
            if (x < line_length) putchar(text[at][x]);
        }
        putchar('\n');
    }

    printf("\"%s\"%s  line %d of %d\n",
           filename[0] ? filename : "[No Name]", dirty ? " [+]" : "",
           row + 1, line_count);
    if (mode == MODE_INSERT) puts("-- INSERT --");
    else if (mode == MODE_REPLACE) puts("-- REPLACE --");
    else if (mode == MODE_REPLACE_CHAR) puts("Replace character:");
    else puts(message);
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

    int mode = MODE_NORMAL;
    int pending = 0;
    for (;;) {
        int top = row >= VI_SCREEN_LINES ? row - VI_SCREEN_LINES + 1 : 0;
        draw(top, mode);
        int key = getkey();
        if (key < 0) {
            wait(10);
            continue;
        }

        if (mode == MODE_INSERT || mode == MODE_REPLACE) {
            if (key == 27) {
                mode = MODE_NORMAL;
                if (col > 0) col--;
            } else if (key == '\r' || key == '\n') {
                split_line();
            } else if (key == 8 || key == 127) {
                if (col > 0) {
                    int line_length = length(text[row]);
                    for (int i = col - 1; i < line_length; i++) {
                        text[row][i] = text[row][i + 1];
                    }
                    col--;
                    dirty = 1;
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
                    }
                }
            } else if (key >= 32 && key < 127) {
                insert_char((char)key, mode == MODE_REPLACE);
            }
            continue;
        }

        if (mode == MODE_REPLACE_CHAR) {
            if (key == 27) {
                mode = MODE_NORMAL;
            } else if (key >= 32 && key < 127) {
                int line_length = length(text[row]);
                if (col < line_length) {
                    text[row][col] = (char)key;
                    dirty = 1;
                }
                mode = MODE_NORMAL;
            }
            continue;
        }

        if (pending) {
            int previous = pending;
            pending = 0;
            if (previous == 'd' && key == 'd') {
                delete_line();
                continue;
            }
            if (previous == 'g' && key == 'g') {
                row = 0;
                col = 0;
                continue;
            }
            if (previous == 'Z' && key == 'Z') {
                if (!dirty || save_file(NULL)) goto done;
                continue;
            }
        }

        int line_length = length(text[row]);
        switch (key) {
            case 'h': case KEY_LEFT:
                if (col > 0) col--;
                break;
            case 'l': case KEY_RIGHT:
                if (col + 1 < line_length) col++;
                break;
            case 'j': case KEY_DOWN:
                if (row + 1 < line_count) {
                    row++;
                    if (col >= length(text[row]) && length(text[row]) > 0)
                        col = length(text[row]) - 1;
                }
                break;
            case 'k': case KEY_UP:
                if (row > 0) {
                    row--;
                    if (col >= length(text[row]) && length(text[row]) > 0)
                        col = length(text[row]) - 1;
                }
                break;
            case '0':
                col = 0;
                break;
            case '^':
                col = 0;
                while (text[row][col] == ' ' || text[row][col] == '\t') col++;
                if (col >= length(text[row]) && length(text[row]) > 0)
                    col = length(text[row]) - 1;
                break;
            case '$':
                col = line_length > 0 ? line_length - 1 : 0;
                break;
            case 'w':
                move_word_forward();
                break;
            case 'b':
                move_word_backward();
                break;
            case 'e':
                move_word_end();
                break;
            case 'G':
                row = line_count - 1;
                col = length(text[row]) > 0 ? length(text[row]) - 1 : 0;
                break;
            case 'g':
            case 'd':
            case 'Z':
                pending = key;
                break;
            case 'i':
                mode = MODE_INSERT;
                break;
            case 'a':
                if (col < line_length) col++;
                mode = MODE_INSERT;
                break;
            case 'I':
                col = 0;
                mode = MODE_INSERT;
                break;
            case 'A':
                col = line_length;
                mode = MODE_INSERT;
                break;
            case 'o':
                col = line_length;
                split_line();
                mode = MODE_INSERT;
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
                break;
            case 'x':
                delete_char_at_cursor();
                break;
            case 'X':
                if (col > 0) {
                    col--;
                    delete_char_at_cursor();
                }
                break;
            case 'D':
                if (col < line_length) {
                    text[row][col] = '\0';
                    dirty = 1;
                }
                break;
            case 'J':
                join_next_line();
                break;
            case 'r':
                mode = MODE_REPLACE_CHAR;
                break;
            case 'R':
                mode = MODE_REPLACE;
                break;
            case ':': {
                char command[128];
                putchar(':');
                if (read_command(command, sizeof(command)) &&
                    run_command(command)) {
                    goto done;
                }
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
