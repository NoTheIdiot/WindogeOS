#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"
#include "../dogec/string.h"

#define MAX_LINES      1024
#define MAX_LINE_LEN   256
#define VIEW_LINES     20
#define VIEW_COLS      70

static char lines[MAX_LINES][MAX_LINE_LEN];
static char fname[64];
static char status_msg[80];

static int nlines = 1;

static int cur_line = 0;
static int cur_col  = 0;

static int top_line = 0;
static int left_col = 0;

static int dirty = 0;
static int quit_armed = 0;

static char clipboard[MAX_LINE_LEN];

static int str_len(const char *s)
{
    int n = 0;
    while (s && s[n])
        n++;
    return n;
}

static void copy_str(char *dst, const char *src, int cap)
{
    int i = 0;

    if (!dst || cap <= 0)
        return;

    if (src)
    {
        while (i < cap - 1 && src[i])
        {
            dst[i] = src[i];
            i++;
        }
    }

    dst[i] = 0;
}

static void set_status(const char *msg)
{
    copy_str(status_msg, msg ? msg : "", sizeof(status_msg));
}

static int prompt(const char *msg, char *out, int cap)
{
    int pos = 0;

    out[0] = 0;

    printf("\n%s", msg);

    while (1)
    {
        int k = getkey();

        if (k < 0)
        {
            wait(10);
            continue;
        }

        if (k == 27)
        {
            putchar('\n');
            return 0;
        }

        if (k == '\r' || k == '\n')
            break;

        if ((k == 8 || k == 127) && pos > 0)
        {
            pos--;
            out[pos] = 0;
            printf("\b \b");
        }
        else if (k >= 32 && k < 127 && pos < cap - 1)
        {
            out[pos++] = (char)k;
            out[pos] = 0;
            putchar(k);
        }
    }

    putchar('\n');

    return 1;
}

static void adjust_scroll(void)
{
    if (cur_line < top_line)
        top_line = cur_line;

    if (cur_line >= top_line + VIEW_LINES)
        top_line = cur_line - VIEW_LINES + 1;

    if (cur_col < left_col)
        left_col = cur_col;

    if (cur_col >= left_col + VIEW_COLS)
        left_col = cur_col - (VIEW_COLS - 1);
}

static void insert_char(char c)
{
    char *line = lines[cur_line];
    int len = str_len(line);

    if (len >= MAX_LINE_LEN - 1)
        return;

    for (int i = len; i >= cur_col; i--)
        line[i + 1] = line[i];

    line[cur_col] = c;
    cur_col++;
    dirty = 1;
    quit_armed = 0;
}

static void insert_newline(void)
{
    if (nlines >= MAX_LINES)
        return;

    char right[MAX_LINE_LEN];
    copy_str(right, lines[cur_line] + cur_col, MAX_LINE_LEN);
    lines[cur_line][cur_col] = 0;

    for (int i = nlines; i > cur_line + 1; i--)
        copy_str(lines[i], lines[i - 1], MAX_LINE_LEN);

    copy_str(lines[cur_line + 1], right, MAX_LINE_LEN);

    nlines++;
    cur_line++;
    cur_col = 0;
    dirty = 1;
    quit_armed = 0;
}

static void backspace(void)
{
    char *line = lines[cur_line];

    if (cur_col > 0)
    {
        int len = str_len(line);
        for (int i = cur_col - 1; i < len; i++)
            line[i] = line[i + 1];

        cur_col--;
        dirty = 1;
        quit_armed = 0;
        return;
    }

    if (cur_line == 0)
        return;

    int prev_len = str_len(lines[cur_line - 1]);
    int cur_len  = str_len(line);

    if (prev_len + cur_len >= MAX_LINE_LEN)
        return;

    copy_str(lines[cur_line - 1] + prev_len, line, MAX_LINE_LEN - prev_len);

    for (int i = cur_line; i < nlines - 1; i++)
        copy_str(lines[i], lines[i + 1], MAX_LINE_LEN);

    nlines--;
    cur_line--;
    cur_col = prev_len;
    dirty = 1;
    quit_armed = 0;
}

static void cut_line(void)
{
    copy_str(clipboard, lines[cur_line], MAX_LINE_LEN);

    if (nlines > 1)
    {
        for (int i = cur_line; i < nlines - 1; i++)
            copy_str(lines[i], lines[i + 1], MAX_LINE_LEN);

        nlines--;
        if (cur_line >= nlines)
            cur_line = nlines - 1;
    }
    else
    {
        lines[0][0] = 0;
        cur_line = 0;
    }

    int len = str_len(lines[cur_line]);
    if (cur_col > len)
        cur_col = len;

    dirty = 1;
    quit_armed = 0;
    set_status("Cut line");
}

static void paste_line(void)
{
    if (nlines >= MAX_LINES)
    {
        set_status("Max lines reached");
        return;
    }

    for (int i = nlines; i > cur_line; i--)
        copy_str(lines[i], lines[i - 1], MAX_LINE_LEN);

    copy_str(lines[cur_line], clipboard, MAX_LINE_LEN);
    nlines++;

    int len = str_len(lines[cur_line]);
    if (cur_col > len)
        cur_col = len;

    dirty = 1;
    quit_armed = 0;
    set_status("Pasted line");
}

static void move_left(void)
{
    if (cur_col > 0)
    {
        cur_col--;
        return;
    }

    if (cur_line > 0)
    {
        cur_line--;
        cur_col = str_len(lines[cur_line]);
    }
}

static void move_right(void)
{
    int len = str_len(lines[cur_line]);

    if (cur_col < len)
    {
        cur_col++;
        return;
    }

    if (cur_line < nlines - 1)
    {
        cur_line++;
        cur_col = 0;
    }
}

static void move_up(void)
{
    if (cur_line > 0)
    {
        cur_line--;
        int len = str_len(lines[cur_line]);
        if (cur_col > len)
            cur_col = len;
    }
}

static void move_down(void)
{
    if (cur_line < nlines - 1)
    {
        cur_line++;
        int len = str_len(lines[cur_line]);
        if (cur_col > len)
            cur_col = len;
    }
}

static int save_file(void)
{
    if (!fname[0])
    {
        if (!prompt("Save as: ", fname, sizeof(fname)) || !fname[0])
        {
            set_status("Save cancelled");
            return 0;
        }
    }

    FILE *fp = fopen(fname, "w");
    if (!fp)
    {
        set_status("Error: cannot write file");
        return 0;
    }

    for (int i = 0; i < nlines; i++)
    {
        fwrite(lines[i], 1, str_len(lines[i]), fp);
        fputc('\n', fp);
    }

    fclose(fp);
    dirty = 0;
    quit_armed = 0;
    set_status("Saved");
    return 1;
}

static int find_line(const char *s, int start_line)
{
    if (!s || !s[0])
        return -1;

    for (int i = start_line; i < nlines; i++)
    {
        if (strstr(lines[i], s))
            return i;
    }

    for (int i = 0; i < start_line; i++)
    {
        if (strstr(lines[i], s))
            return i;
    }

    return -1;
}

static void draw_editor(void)
{
    clear();

    printf(
        " micro | %s%s | Ln %d, Col %d\n",
        fname[0] ? fname : "Untitled",
        dirty ? "*" : "",
        cur_line + 1,
        cur_col + 1
    );
    printf("------------------------------------------------------------------------\n");

    int end = top_line + VIEW_LINES;
    if (end > nlines)
        end = nlines;

    for (int y = top_line; y < end; y++)
    {
        printf("%4d%c ", y + 1, (y == cur_line) ? '>' : ' ');

        int len = str_len(lines[y]);
        int max_x = left_col + VIEW_COLS;
        if (max_x > len)
            max_x = len;

        for (int x = left_col; x < max_x; x++)
        {
            if (y == cur_line && x == cur_col)
                putchar('|');
            putchar(lines[y][x]);
        }

        if (y == cur_line && cur_col >= max_x)
            putchar('|');

        putchar('\n');
    }

    printf("------------------------------------------------------------------------\n");
    if (status_msg[0])
        printf("%s\n", status_msg);
    printf("^S Save  ^Q Quit  ^F Find  ^G Goto  ^K Cut  ^U Paste\n");
}

static void load_file(const char *path)
{
    FILE *fp = fopen(path, "r");
    if (!fp)
    {
        set_status("New buffer (file not found)");
        return;
    }

    int line = 0;
    int pos = 0;
    int ch;

    lines[0][0] = 0;

    while ((ch = fgetc(fp)) >= 0)
    {
        if (ch == '\r')
            continue;

        if (ch == '\n')
        {
            lines[line][pos] = 0;
            if (line < MAX_LINES - 1)
            {
                line++;
                pos = 0;
                lines[line][0] = 0;
            }
            continue;
        }

        if (pos < MAX_LINE_LEN - 1)
        {
            lines[line][pos++] = (char)ch;
            lines[line][pos] = 0;
        }
    }

    nlines = line + 1;
    if (nlines < 1)
        nlines = 1;

    fclose(fp);
}

void _start(int argc, char **argv)
{
    fname[0] = 0;
    status_msg[0] = 0;
    clipboard[0] = 0;
    nlines = 1;
    cur_line = 0;
    cur_col = 0;
    top_line = 0;
    left_col = 0;
    dirty = 0;
    quit_armed = 0;

    for (int i = 0; i < MAX_LINES; i++)
        lines[i][0] = 0;

    if (argc > 1 && argv && argv[1] && argv[1][0])
    {
        copy_str(fname, argv[1], sizeof(fname));
        load_file(fname);
    }

    int needs_redraw = 1;

    while (1)
    {
        if (needs_redraw)
        {
            adjust_scroll();
            draw_editor();
            needs_redraw = 0;
        }

        int k = getkey();
        if (k < 0)
        {
            wait(10);
            continue;
        }

        switch (k)
        {
            case KEY_LEFT:
                move_left();
                quit_armed = 0;
                needs_redraw = 1;
                break;

            case KEY_RIGHT:
                move_right();
                quit_armed = 0;
                needs_redraw = 1;
                break;

            case KEY_UP:
                move_up();
                quit_armed = 0;
                needs_redraw = 1;
                break;

            case KEY_DOWN:
                move_down();
                quit_armed = 0;
                needs_redraw = 1;
                break;

            case '\r':
            case '\n':
                insert_newline();
                needs_redraw = 1;
                break;

            case 8:
            case 127:
                backspace();
                needs_redraw = 1;
                break;

            case 19: /* Ctrl+S */
                save_file();
                needs_redraw = 1;
                break;

            case 17: /* Ctrl+Q */
                if (!dirty || quit_armed)
                    goto quit;
                quit_armed = 1;
                set_status("Unsaved changes! Press ^Q again to quit or ^S to save");
                needs_redraw = 1;
                break;

            case 11: /* Ctrl+K */
                cut_line();
                needs_redraw = 1;
                break;

            case 21: /* Ctrl+U */
                paste_line();
                needs_redraw = 1;
                break;

            case 6: /* Ctrl+F */
            {
                char search[64];
                if (prompt("Find: ", search, sizeof(search)))
                {
                    int line = find_line(search, cur_line);
                    if (line >= 0)
                    {
                        cur_line = line;
                        cur_col = 0;
                        set_status("Found");
                    }
                    else
                    {
                        set_status("Not found");
                    }
                }
                else
                {
                    set_status("Find cancelled");
                }
                needs_redraw = 1;
                break;
            }

            case 7: /* Ctrl+G */
            {
                char num[16];
                if (prompt("Goto line: ", num, sizeof(num)))
                {
                    int line = atoi(num);
                    if (line > 0 && line <= nlines)
                    {
                        cur_line = line - 1;
                        cur_col = 0;
                        set_status("");
                    }
                    else
                    {
                        set_status("Line out of range");
                    }
                }
                needs_redraw = 1;
                break;
            }

            default:
                if (k >= 32 && k < 127)
                {
                    insert_char((char)k);
                    needs_redraw = 1;
                }
                break;
        }
    }

quit:
    clear();
    doge_exit();
}