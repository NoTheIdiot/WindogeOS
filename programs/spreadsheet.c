#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"
#include "../dogec/string.h"

#define ROWS 64
#define COLS 20
#define CELL 64
#define VIEW_ROWS 20
#define VIEW_COLS 8

#define SCREEN_ROWS 28
#define SCREEN_COLS 120

static char cells[ROWS][COLS][CELL];
static char filename[96];
static int rows = 1;
static int columns = 1;
static int row;
static int col;
static int dirty;

static char screen[SCREEN_ROWS][SCREEN_COLS];
static char front_screen[SCREEN_ROWS][SCREEN_COLS];
static int front_valid;

static char col_label_char(int c) {
    if (c < 0) return '?';
    if (c < 26) return (char)('A' + c);
    if (c < 52) return (char)('a' + (c - 26));
    return '?';
}

static void update_dimensions(void) {
    int max_r = 0;
    int max_c = 0;
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            if (cells[r][c][0] != '\0') {
                if (r + 1 > max_r) max_r = r + 1;
                if (c + 1 > max_c) max_c = c + 1;
            }
        }
    }
    rows = max_r > 0 ? max_r : 1;
    columns = max_c > 0 ? max_c : 1;
}

static void back_clear(void) {
    for (int y = 0; y < SCREEN_ROWS; y++) {
        for (int x = 0; x < SCREEN_COLS; x++) {
            screen[y][x] = ' ';
        }
    }
}

static void front_reset(void) {
    for (int y = 0; y < SCREEN_ROWS; y++) {
        for (int x = 0; x < SCREEN_COLS; x++) {
            front_screen[y][x] = ' ';
        }
    }
    front_valid = 0;
}

static void screen_put_char(int y, int x, char ch) {
    if (y >= 0 && y < SCREEN_ROWS && x >= 0 && x < SCREEN_COLS) {
        screen[y][x] = ch;
    }
}

static void screen_put_str(int y, int x, const char *s) {
    if (!s || y < 0 || y >= SCREEN_ROWS) return;
    for (int i = 0; s[i] && x + i < SCREEN_COLS; i++) {
        if (x + i >= 0) screen[y][x + i] = s[i];
    }
}

static void emit_move(int y, int x) {
    printf("\x1b[%d;%dH", y + 1, x + 1);
}

static void swap_buffers(int force_clear) {
    if (force_clear || !front_valid) {
        clear();
        front_reset();
        front_valid = 1;
    }

    for (int y = 0; y < SCREEN_ROWS; y++) {
        int row_changed = 0;
        for (int x = 0; x < SCREEN_COLS; x++) {
            if (screen[y][x] != front_screen[y][x]) {
                row_changed = 1;
                break;
            }
        }
        if (!row_changed) continue;

        int last = -1;
        for (int x = 0; x < SCREEN_COLS; x++) {
            if (screen[y][x] != ' ') last = x;
        }

        if (last >= 0) {
            emit_move(y, 0);
            for (int x = 0; x <= last; x++) {
                putchar(screen[y][x]);
                front_screen[y][x] = screen[y][x];
            }
            putchar('\n');
        }

        for (int x = last + 1; x < SCREEN_COLS; x++) {
            front_screen[y][x] = ' ';
        }
    }
}

static void buf_row_num(int y, int x, int n) {
    char buf[16];
    int len = 0;
    if (n <= 0) {
        buf[len++] = '0';
    } else {
        int val = n;
        while (val > 0 && len < (int)sizeof(buf) - 1) {
            buf[len++] = (char)('0' + (val % 10));
            val /= 10;
        }
    }
    int pos = x;
    for (int i = len; i < 3; i++) screen_put_char(y, pos++, ' ');
    for (int i = len - 1; i >= 0; i--) screen_put_char(y, pos++, buf[i]);
    screen_put_char(y, pos++, ' ');
    screen_put_char(y, pos, ' ');
}

static void buf_col_header(int y, int left_col) {
    screen_put_str(y, 0, "     ");
    int x = 5;
    for (int c = left_col; c < left_col + VIEW_COLS && c < COLS; c++) {
        char label = col_label_char(c);
        screen_put_char(y, x++, '[');
        screen_put_char(y, x++, label);
        for (int i = 0; i < 8; i++) screen_put_char(y, x++, '-');
        screen_put_char(y, x++, ']');
        screen_put_char(y, x++, ' ');
    }
}

static void buf_cell(int y, int x, int r, int c) {
    char value[10];
    int i = 0;
    while (i < 7 && cells[r][c][i]) {
        value[i] = cells[r][c][i];
        i++;
    }
    if (cells[r][c][i]) {
        value[i++] = '~';
    }
    value[i] = '\0';

    int selected = (r == row && c == col);
    screen_put_char(y, x++, selected ? '>' : ' ');
    screen_put_char(y, x++, selected ? '[' : '|');

    int printed = 0;
    for (int j = 0; value[j]; j++) {
        screen_put_char(y, x++, value[j]);
        printed++;
    }
    while (printed < 8) {
        screen_put_char(y, x++, ' ');
        printed++;
    }

    screen_put_char(y, x++, selected ? ']' : '|');
    screen_put_char(y, x++, ' ');
}

static int prompt(const char *label, char *out, int cap) {
    int n = 0;
    out[0] = '\0';
    clear();
    front_reset();
    printf("%s", label);
    for (;;) {
        int k = getkey();
        if (k < 0) { wait(10); continue; }
        if (k == 27) { putchar('\n'); return 0; }
        if (k == '\r' || k == '\n') break;
        if ((k == 8 || k == 127) && n > 0) {
            out[--n] = '\0';
            printf("\b \b");
        } else if (k >= 32 && k < 127 && n < cap - 1) {
            out[n++] = (char)k;
            out[n] = '\0';
            putchar(k);
        }
    }
    putchar('\n');
    return 1;
}

static void load_csv(void) {
    if (!filename[0]) return;
    FILE *fp = fopen(filename, "r");
    if (!fp) return;

    memset(cells, 0, sizeof(cells));
    rows = 1;
    columns = 1;

    int r = 0, c = 0, p = 0, quoted = 0, pending = -1, ch;
    for (;;) {
        ch = pending >= 0 ? pending : fgetc(fp);
        pending = -1;
        if (ch < 0 || r >= ROWS) break;

        if (quoted) {
            if (ch == '"') {
                int next = fgetc(fp);
                if (next == '"') {
                    if (c < COLS && p < CELL - 1) cells[r][c][p++] = '"';
                } else {
                    quoted = 0;
                    pending = next;
                }
            } else if (c < COLS && p < CELL - 1) {
                cells[r][c][p++] = (char)ch;
            }
            continue;
        }

        if (ch == '"' && p == 0) {
            quoted = 1;
        } else if (ch == ',') {
            if (c < COLS) cells[r][c][p] = '\0';
            c++;
            if (c < COLS && c + 1 > columns) columns = c + 1;
            p = 0;
        } else if (ch == '\n' || ch == '\r') {
            if (c < COLS) cells[r][c][p] = '\0';
            if (r + 1 > rows) rows = r + 1;
            if (ch == '\r') {
                int next = fgetc(fp);
                if (next != '\n') pending = next;
            }
            r++;
            c = 0;
            p = 0;
        } else if (c < COLS && p < CELL - 1) {
            cells[r][c][p++] = (char)ch;
        }
    }

    if (r < ROWS && c < COLS) {
        cells[r][c][p] = '\0';
        if ((p > 0 || c > 0) && r + 1 > rows) rows = r + 1;
    }
    fclose(fp);
    update_dimensions();
}

static int save_csv(void) {
    if (!filename[0] && !prompt("Save as: ", filename, sizeof(filename))) return 0;
    if (!filename[0]) return 0;

    update_dimensions();

    FILE *fp = fopen(filename, "w");
    if (!fp) {
        puts("spreadsheet: cannot write file");
        return 0;
    }

    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < columns; c++) {
            if (c) fputc(',', fp);
            int quote = 0;
            for (int i = 0; cells[r][c][i]; i++) {
                char ch = cells[r][c][i];
                if (ch == ',' || ch == '"' || ch == '\n' || ch == '\r') {
                    quote = 1;
                    break;
                }
            }
            if (quote) fputc('"', fp);
            for (int i = 0; cells[r][c][i]; i++) {
                if (cells[r][c][i] == '"') fputc('"', fp);
                fputc(cells[r][c][i], fp);
            }
            if (quote) fputc('"', fp);
        }
        fputc('\n', fp);
    }

    fclose(fp);
    dirty = 0;
    return 1;
}

static void edit_cell(void) {
    char value[CELL];
    strncpy(value, cells[row][col], sizeof(value) - 1);
    value[sizeof(value) - 1] = '\0';
    int n = (int)strlen(value);

    clear();
    front_reset();
    printf("Cell %c%d (Enter accepts, Escape cancels, Ctrl-U clears): %s",
           col_label_char(col), row + 1, value);

    for (;;) {
        int k = getkey();
        if (k < 0) { wait(10); continue; }
        if (k == 27) { putchar('\n'); return; }
        if (k == '\r' || k == '\n') break;
        if (k == 21) {
            while (n > 0) {
                n--;
                printf("\b \b");
            }
            value[0] = '\0';
        } else if ((k == 8 || k == 127) && n > 0) {
            value[--n] = '\0';
            printf("\b \b");
        } else if (k >= 32 && k < 127 && n < CELL - 1) {
            value[n++] = (char)k;
            value[n] = '\0';
            putchar(k);
        }
    }
    putchar('\n');

    strncpy(cells[row][col], value, CELL - 1);
    cells[row][col][CELL - 1] = '\0';
    update_dimensions();
    dirty = 1;
}

static void draw(int top_row, int left_col, const char *status, int force_clear) {
    char header[160];
    char col_tag = col_label_char(col);
    snprintf(header, sizeof(header), "CSV %s%s  cell %c%d",
             filename[0] ? filename : "[Untitled]",
             dirty ? "*" : "",
             col_tag, row + 1);

    back_clear();
    screen_put_str(0, 0, header);
    screen_put_str(1, 0, "Arrows move  e edit cell  Ctrl-S save  q quit  Q discard");
    if (status && status[0]) {
        screen_put_str(2, 0, status);
    }

    buf_col_header(3, left_col);

    int grid_top = 4;
    for (int r = top_row; r < top_row + VIEW_ROWS && r < ROWS; r++) {
        int y = grid_top + (r - top_row);
        buf_row_num(y, 0, r + 1);
        int x = 5;
        for (int c = left_col; c < left_col + VIEW_COLS && c < COLS; c++) {
            buf_cell(y, x, r, c);
            x += 12;
        }
    }

    swap_buffers(force_clear);
}

void _start(int argc, char **argv) {
    memset(cells, 0, sizeof(cells));
    front_reset();

    if (argc > 1 && argv && argv[1]) {
        strncpy(filename, argv[1], sizeof(filename) - 1);
        filename[sizeof(filename) - 1] = '\0';
        load_csv();
    }

    const char *status = "";
    int force_clear = 1;
    int needs_redraw = 1;

    for (;;) {
        if (needs_redraw) {
            int top = row >= VIEW_ROWS ? row - VIEW_ROWS + 1 : 0;
            int left = col >= VIEW_COLS ? col - VIEW_COLS + 1 : 0;
            draw(top, left, status, force_clear);
            force_clear = 0;
            status = "";
            needs_redraw = 0;
        }

        int k = getkey();
        if (k < 0) { wait(10); continue; }
        switch (k) {
            case KEY_UP:
                if (row > 0) { row--; needs_redraw = 1; }
                break;
            case KEY_DOWN:
                if (row < ROWS - 1) { row++; needs_redraw = 1; }
                break;
            case KEY_LEFT:
                if (col > 0) { col--; needs_redraw = 1; }
                break;
            case KEY_RIGHT:
                if (col < COLS - 1) { col++; needs_redraw = 1; }
                break;
            case 'e':
                edit_cell();
                force_clear = 1;
                needs_redraw = 1;
                break;
            case 19:
                if (save_csv()) status = "saved";
                force_clear = 1;
                needs_redraw = 1;
                break;
            case 'Q': goto done;
            case 'q': case 17:
                if (!dirty) goto done;
                status = "Unsaved changes; save with Ctrl-S or press Q to discard";
                needs_redraw = 1;
                break;
            default:
                break;
        }
    }
done:
    clear();
    doge_exit();
}