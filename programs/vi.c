#include "../dogec/dogeio.h"
#include "../dogec/stdio.h"
#include "../dogec/string.h"

#define VI_LINES 96
#define VI_LINE_LEN 96
#define VI_SCREEN_LINES 18

static char text[VI_LINES][VI_LINE_LEN];
static char filename[96];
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

static void insert_char(char ch) {
    int n = length(text[row]);
    if (n >= VI_LINE_LEN - 1) return;
    for (int i = n; i >= col; i--) text[row][i + 1] = text[row][i];
    text[row][col++] = ch;
    dirty = 1;
}

static void split_line(void) {
    if (line_count >= VI_LINES) return;
    char tail[VI_LINE_LEN];
    copy(tail, text[row] + col, VI_LINE_LEN);
    text[row][col] = '\0';
    for (int i = line_count; i > row + 1; i--)
        copy(text[i], text[i - 1], VI_LINE_LEN);
    copy(text[row + 1], tail, VI_LINE_LEN);
    line_count++;
    row++;
    col = 0;
    dirty = 1;
}

static int save(void) {
    if (!filename[0] && !prompt("Write file: ", filename, sizeof(filename)))
        return 0;
    if (!filename[0]) return 0;
    FILE *fp = fopen(filename, "w");
    if (!fp) { puts("vi: cannot write file"); return 0; }
    for (int i = 0; i < line_count; i++) {
        fwrite(text[i], 1, (size_t)length(text[i]), fp);
        fputc('\n', fp);
    }
    fclose(fp);
    dirty = 0;
    return 1;
}

static void load(void) {
    FILE *fp = fopen(filename, "r");
    if (!fp) return;
    int r = 0, c = 0, ch;
    while ((ch = fgetc(fp)) >= 0) {
        if (ch == '\r') continue;
        if (ch == '\n') {
            text[r][c] = '\0';
            if (r < VI_LINES - 1) { r++; c = 0; }
        } else if (c < VI_LINE_LEN - 1) {
            text[r][c++] = (char)ch;
            text[r][c] = '\0';
        }
    }
    text[r][c] = '\0';
    line_count = r + 1;
    fclose(fp);
}

static int command(char *cmd) {
    if (strcmp(cmd, "w") == 0) {
        if (save()) puts("written");
        return 0;
    }
    if (strcmp(cmd, "wq") == 0) {
        save();
        return 1;
    }
    if (strcmp(cmd, "q") == 0) {
        if (!dirty) return 1;
        puts("Unsaved changes; use :q! to discard");
        return 0;
    }
    if (strcmp(cmd, "q!") == 0) return 1;
    puts("Commands: :w, :q, :q!, :wq");
    return 0;
}

static void draw(int top, int insert) {
    clear();
    printf("vi  %s%s  %s  line %d/%d\n",
           filename[0] ? filename : "[No Name]", dirty ? "*" : "",
           insert ? "INSERT" : "NORMAL", row + 1, line_count);
    puts("------------------------------------------------------------");
    for (int y = 0; y < VI_SCREEN_LINES; y++) {
        int at = top + y;
        if (at < line_count) {
            printf("%c %3d ", at == row ? '>' : ' ', at + 1);
            int n = length(text[at]);
            for (int x = 0; x <= n; x++) {
                if (at == row && x == col) putchar('|');
                if (x < n) putchar(text[at][x]);
            }
        }
        putchar('\n');
    }
    if (insert)
        puts("Type to insert  Backspace deletes  Enter splits line  Escape to normal");
    else
        puts("h/j/k/l move  i insert  a append  o line  x delete  dd delete line");
    if (!insert) puts(":w save  :q quit  :q! discard");
}

void _start(int argc, char **argv) {
    memset(text, 0, sizeof(text));
    line_count = 1;
    filename[0] = '\0';
    if (argc > 1 && argv && argv[1]) {
        copy(filename, argv[1], sizeof(filename));
        load();
    }
    int insert = 0, pending_delete = 0;
    for (;;) {
        int top = row >= VI_SCREEN_LINES ? row - VI_SCREEN_LINES + 1 : 0;
        draw(top, insert);
        int k = getkey();
        if (k < 0) { wait(10); continue; }
        if (insert) {
            if (k == 27) insert = 0;
            else if (k == '\r' || k == '\n') split_line();
            else if (k == 8 || k == 127) {
                if (col > 0) {
                    int n = length(text[row]);
                    for (int i = col - 1; i < n; i++) text[row][i] = text[row][i + 1];
                    col--; dirty = 1;
                }
            } else if (k >= 32 && k < 127) insert_char((char)k);
            continue;
        }
        if (pending_delete) {
            pending_delete = 0;
            if (k == 'd') {
                if (line_count > 1) {
                    for (int i = row; i < line_count - 1; i++)
                        copy(text[i], text[i + 1], VI_LINE_LEN);
                    line_count--;
                    if (row >= line_count) row = line_count - 1;
                    col = 0;
                    dirty = 1;
                } else {
                    text[0][0] = '\0';
                    col = 0;
                    dirty = 1;
                }
            }
            continue;
        }
        switch (k) {
            case 'h': case KEY_LEFT: if (col > 0) col--; break;
            case 'l': case KEY_RIGHT: if (col < length(text[row])) col++; break;
            case 'k': case KEY_UP: if (row > 0) { row--; if (col > length(text[row])) col = length(text[row]); } break;
            case 'j': case KEY_DOWN: if (row + 1 < line_count) { row++; if (col > length(text[row])) col = length(text[row]); } break;
            case 'i': insert = 1; break;
            case 'a': if (col < length(text[row])) col++; insert = 1; break;
            case 'o': col = length(text[row]); split_line(); insert = 1; break;
            case 'x': {
                int n = length(text[row]);
                if (col < n) {
                    for (int i = col; i < n; i++) text[row][i] = text[row][i + 1];
                    dirty = 1;
                }
                break;
            }
            case 'd': pending_delete = 1; break;
            case ':': {
                char cmd[24];
                if (prompt(":", cmd, sizeof(cmd)) && command(cmd)) goto done;
                break;
            }
            case 'q': if (!dirty) goto done; break;
            default: break;
        }
    }
done:
    clear();
    doge_exit();
}
