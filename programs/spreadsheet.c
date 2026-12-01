#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"
#include "../dogec/string.h"

#define ROWS 24
#define COLS 8
#define CELL 48
#define VIEW_ROWS 12
#define VIEW_COLS 6

static char cells[ROWS][COLS][CELL];
static char filename[96];
static int rows = 1;
static int columns = 1;
static int row;
static int col;
static int dirty;

static int prompt(const char *label, char *out, int cap) {
    int n = 0;
    out[0] = '\0';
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
    int r = 0, c = 0, p = 0, quoted = 0, pending = -1, ch;
    for (;;) {
        ch = pending >= 0 ? pending : fgetc(fp);
        pending = -1;
        if (ch < 0 || r >= ROWS) break;
        if (quoted) {
            if (ch == '"') {
                int next = fgetc(fp);
                if (next == '"') {
                    if (p < CELL - 1) cells[r][c][p++] = '"';
                } else {
                    quoted = 0;
                    pending = next;
                }
            } else if (p < CELL - 1) cells[r][c][p++] = (char)ch;
            continue;
        }
        if (ch == '"' && p == 0) quoted = 1;
        else if (ch == ',' || ch == '\n' || ch == '\r') {
            cells[r][c][p] = '\0';
            if (ch == ',') {
                if (c < COLS - 1) {
                    c++;
                    if (c + 1 > columns) columns = c + 1;
                    p = 0;
                }
            } else if (ch == '\n' || ch == '\r') {
                if (r + 1 > rows) rows = r + 1;
                if (ch == '\r') {
                    int next = fgetc(fp);
                    if (next != '\n') pending = next;
                }
                if (r < ROWS - 1) { r++; c = 0; p = 0; }
            }
        } else if (p < CELL - 1) cells[r][c][p++] = (char)ch;
    }
    cells[r][c][p] = '\0';
    if ((p > 0 || c > 0) && r + 1 > rows) rows = r + 1;
    fclose(fp);
}

static int save_csv(void) {
    if (!filename[0] && !prompt("Save as: ", filename, sizeof(filename))) return 0;
    if (!filename[0]) return 0;
    FILE *fp = fopen(filename, "w");
    if (!fp) { puts("spreadsheet: cannot write file"); return 0; }
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < columns; c++) {
            if (c) fputc(',', fp);
            int quote = 0;
            for (int i = 0; cells[r][c][i]; i++)
                if (cells[r][c][i] == ',' || cells[r][c][i] == '"' ||
                    cells[r][c][i] == '\n') quote = 1;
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
    printf("Cell %c%d (Enter accepts, Escape cancels): %s",
           'A' + col, row + 1, value);
    for (;;) {
        int k = getkey();
        if (k < 0) { wait(10); continue; }
        if (k == 27) { putchar('\n'); return; }
        if (k == '\r' || k == '\n') break;
        if (k == 21) {
            while (n > 0) { n--; printf("\b \b"); }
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
    strcpy(cells[row][col], value);
    if (row >= rows) rows = row + 1;
    if (col >= columns) columns = col + 1;
    dirty = 1;
}

static void draw(int top_row, int left_col) {
    clear();
    printf("CSV %s%s  cell %c%d\n",
           filename[0] ? filename : "[Untitled]", dirty ? "*" : "",
           'A' + col, row + 1);
    puts("Arrows move  e edit cell  Ctrl-S save  q quit");
    for (int r = top_row; r < top_row + VIEW_ROWS && r < ROWS; r++) {
        printf("%3d ", r + 1);
        for (int c = left_col; c < left_col + VIEW_COLS && c < COLS; c++) {
            char value[13];
            int i = 0;
            while (i < 10 && cells[r][c][i]) { value[i] = cells[r][c][i]; i++; }
            value[i] = '\0';
            printf("%c%-11s", (r == row && c == col) ? '>' : ' ', value);
        }
        putchar('\n');
    }
}

void _start(int argc, char **argv) {
    memset(cells, 0, sizeof(cells));
    if (argc > 1 && argv && argv[1]) {
        strncpy(filename, argv[1], sizeof(filename) - 1);
        filename[sizeof(filename) - 1] = '\0';
        load_csv();
    }
    for (;;) {
        int top = row >= VIEW_ROWS ? row - VIEW_ROWS + 1 : 0;
        int left = col >= VIEW_COLS ? col - VIEW_COLS + 1 : 0;
        draw(top, left);
        int k = getkey();
        if (k < 0) { wait(10); continue; }
        switch (k) {
            case KEY_UP: if (row > 0) row--; break;
            case KEY_DOWN: if (row < ROWS - 1) { row++; if (row >= rows) rows = row + 1; } break;
            case KEY_LEFT: if (col > 0) col--; break;
            case KEY_RIGHT: if (col < COLS - 1) col++; break;
            case 'e': edit_cell(); break;
            case 19: if (save_csv()) puts("saved"); break;
            case 'q': case 17:
                if (!dirty) goto done;
                puts("Unsaved changes; save with Ctrl-S first");
                wait(700);
                break;
            default: break;
        }
    }
done:
    clear();
    doge_exit();
}
