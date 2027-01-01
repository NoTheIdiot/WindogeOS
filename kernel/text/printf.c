#include <dogeio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <fonts.h>
#include <limine.h>
#include <io.h>

extern volatile struct limine_framebuffer_request framebuffer_request;

static char     text_grid[TERMINAL_ROWS * TERMINAL_COLS];
static uint32_t text_color_grid[TERMINAL_ROWS * TERMINAL_COLS];
static uint32_t bg_color_grid[TERMINAL_ROWS * TERMINAL_COLS];

static char     front_char_grid[TERMINAL_ROWS * TERMINAL_COLS];
static uint32_t front_fg_grid[TERMINAL_ROWS * TERMINAL_COLS];
static uint32_t front_bg_grid[TERMINAL_ROWS * TERMINAL_COLS];
static uint32_t front_term_cols = 0;
static uint32_t front_term_rows = 0;
static uint32_t front_bg_clear_color = 0;
static int      front_fb_cleared = 0;

static uint32_t term_cols = 80;
static uint32_t term_rows = 25;
static uint32_t cursor_x = 0;
static uint32_t cursor_y = 0;
static uint32_t background_color = COLOR_BLACK;
static uint32_t text_color       = COLOR_GRAY;
static uint32_t default_text_color = COLOR_GRAY;
static const uint8_t *current_font = terminus;

static const uint32_t ansi_colors[16] = {
    0x00000000, 0x00AA0000, 0x0000AA00, 0x00AA5500,
    0x000000AA, 0x00AA00AA, 0x0000AAAA, 0x00AAAAAA,
    0x00555555, 0x00FF5555, 0x0055FF55, 0x00FFFF55,
    0x005555FF, 0x00FF55FF, 0x0055FFFF, 0x00FFFFFF
};

static int      ansi_state = 0;
static uint32_t ansi_params[8];
static int      ansi_param_count = 0;
static uint32_t ansi_cur_val = 0;
static int      ansi_has_val = 0;

#ifndef NO_FLOAT_PRINTF
typedef union {
    double d;
    uint64_t u;
} ieee754_double_t;
#endif

typedef struct {
    void (*emit)(char c, void *ctx);
    void *ctx;
    size_t count;
} fmt_out_t;

typedef struct {
    int flag_left;
    int flag_plus;
    int flag_space;
    int flag_alt;
    int flag_zero;
    int has_width;
    int width;
    int has_prec;
    int prec;
    int len_mod;
} fmt_spec_t;

static inline uint32_t read_u32_unaligned(const uint8_t *p) {
    uint32_t v = 0;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline struct limine_framebuffer *get_fb(void) {
    if (framebuffer_request.response == NULL ||
        framebuffer_request.response->framebuffer_count < 1) {
        return NULL;
    }
    return framebuffer_request.response->framebuffers[0];
}

static void get_glyph_info(char c, const uint8_t **out_glyph, uint32_t *out_rows, uint32_t *out_bpr) {
    uint8_t uc = ((uint8_t)c >= 128) ? (uint8_t)' ' : (uint8_t)c;
    uint32_t magic = read_u32_unaligned(current_font);

    if ((magic & 0xFFFFU) == 0x0436U) {
        uint32_t bpg = current_font[3];
        if (bpg == 0) bpg = 16;
        *out_rows = bpg;
        *out_bpr = 1;
        *out_glyph = &current_font[4 + (uc * bpg)];
        return;
    }

    if (magic == 0x864ab572U) {
        uint32_t header_size = read_u32_unaligned(&current_font[8]);
        uint32_t num_glyphs  = read_u32_unaligned(&current_font[16]);
        uint32_t bpg         = read_u32_unaligned(&current_font[20]);
        uint32_t height      = read_u32_unaligned(&current_font[24]);
        uint32_t width       = read_u32_unaligned(&current_font[28]);

        if (uc >= num_glyphs) uc = (uint8_t)' ';
        if (height == 0) height = 16;
        uint32_t bpr = (width + 7U) / 8U;
        if (bpr == 0) bpr = 1;
        if (bpg == 0) bpg = height * bpr;

        *out_rows = height;
        *out_bpr = bpr;
        *out_glyph = &current_font[header_size + (uc * bpg)];
        return;
    }

    *out_rows = 16;
    *out_bpr = 1;
    *out_glyph = &current_font[uc * 16];
}

static void render_glyph_fb(char c, uint32_t x, uint32_t y, uint32_t fg, uint32_t bg) {
    struct limine_framebuffer *fb = get_fb();
    if (!fb || !fb->address || !current_font) return;

    const uint8_t *glyph = NULL;
    uint32_t g_height = 16;
    uint32_t bpr = 1;
    get_glyph_info(c, &glyph, &g_height, &bpr);

    uint32_t glyph_w = bpr * 8U;
    uint32_t pixel_x = x * glyph_w;
    uint32_t pixel_y = y * g_height;
    uint64_t pitch32 = fb->pitch / sizeof(uint32_t);

    if ((uint64_t)pixel_x + glyph_w > fb->width || (uint64_t)pixel_y + g_height > fb->height) {
        return;
    }

    uint32_t *fb_ptr = (uint32_t *)fb->address;

    for (uint32_t r = 0; r < g_height; r++) {
        size_t row_offset = (size_t)(pixel_y + r) * pitch32 + pixel_x;
        for (uint32_t b = 0; b < bpr; b++) {
            uint8_t bits = glyph[r * bpr + b];
            size_t col_base = row_offset + (size_t)(b * 8U);
            for (int bit = 0; bit < 8; bit++) {
                fb_ptr[col_base + (size_t)bit] = ((bits >> (7 - bit)) & 1U) ? fg : bg;
            }
        }
    }
}

/* Flush back-buffer cells to framebuffer only when changed */
void term_present(void) {
    struct limine_framebuffer *fb = get_fb();
    if (!fb || !fb->address) return;

    if (!front_fb_cleared || front_bg_clear_color != background_color ||
        front_term_cols != term_cols || front_term_rows != term_rows) {
        uint32_t *fb_ptr = (uint32_t *)fb->address;
        uint64_t pitch32 = fb->pitch / sizeof(uint32_t);
        for (uint64_t y = 0; y < fb->height; y++) {
            for (uint64_t x = 0; x < fb->width; x++) {
                fb_ptr[y * pitch32 + x] = background_color;
            }
        }
        for (uint32_t i = 0; i < (TERMINAL_ROWS * TERMINAL_COLS); i++) {
            front_char_grid[i] = '\0';
            front_fg_grid[i]   = 0xFFFFFFFFU;
            front_bg_grid[i]   = 0xFFFFFFFFU;
        }
        front_bg_clear_color = background_color;
        front_term_cols = term_cols;
        front_term_rows = term_rows;
        front_fb_cleared = 1;
    }

    for (uint32_t y = 0; y < term_rows; y++) {
        for (uint32_t x = 0; x < term_cols; x++) {
            uint32_t idx = y * TERMINAL_COLS + x;
            char ch = text_grid[idx];
            uint32_t fg = text_color_grid[idx];
            uint32_t bg = bg_color_grid[idx];

            if (front_char_grid[idx] == ch &&
                front_fg_grid[idx] == fg &&
                front_bg_grid[idx] == bg) {
                continue;
            }

            render_glyph_fb(ch, x, y, fg, bg);
            front_char_grid[idx] = ch;
            front_fg_grid[idx]   = fg;
            front_bg_grid[idx]   = bg;
        }
    }
}

void clear(void) {
    struct limine_framebuffer *fb = get_fb();
    if (fb && fb->address) {
        const uint8_t *dummy_glyph = NULL;
        uint32_t g_height = 16;
        uint32_t bpr = 1;
        if (current_font) {
            get_glyph_info(' ', &dummy_glyph, &g_height, &bpr);
        }
        uint32_t glyph_w = bpr * 8U;
        if (glyph_w == 0) glyph_w = 8;
        if (g_height == 0) g_height = 16;

        term_cols = (uint32_t)(fb->width / glyph_w);
        term_rows = (uint32_t)(fb->height / g_height);
        if (term_cols > TERMINAL_COLS) term_cols = TERMINAL_COLS;
        if (term_rows > TERMINAL_ROWS) term_rows = TERMINAL_ROWS;
        if (term_cols == 0) term_cols = 1;
        if (term_rows == 0) term_rows = 1;
    }

    for (uint32_t i = 0; i < (TERMINAL_ROWS * TERMINAL_COLS); i++) {
        text_grid[i]       = ' ';
        text_color_grid[i] = text_color;
        bg_color_grid[i]   = background_color;
    }

    cursor_x = 0;
    cursor_y = 0;
    front_fb_cleared = 0;
    term_present();
}

void fb_draw_pixel(uint32_t x, uint32_t y, uint32_t color) {
    struct limine_framebuffer *fb = get_fb();
    if (!fb || !fb->address || fb->bpp != 32) return;
    if (x >= fb->width || y >= fb->height) return;
    uint32_t *pixels = (uint32_t *)fb->address;
    uint64_t pitch32 = fb->pitch / 4;
    pixels[y * pitch32 + x] = color;
}

void fb_draw_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    struct limine_framebuffer *fb = get_fb();
    if (!fb || w == 0 || h == 0) return;
    uint64_t x2 = (uint64_t)x + w;
    uint64_t y2 = (uint64_t)y + h;
    if (x2 > fb->width) x2 = fb->width;
    if (y2 > fb->height) y2 = fb->height;
    for (uint64_t py = y; py < y2; py++) {
        for (uint64_t px = x; px < x2; px++) {
            fb_draw_pixel((uint32_t)px, (uint32_t)py, color);
        }
    }
}

uint64_t fb_width(void) {
    struct limine_framebuffer *fb = get_fb();
    return fb ? fb->width : 0;
}

uint64_t fb_height(void) {
    struct limine_framebuffer *fb = get_fb();
    return fb ? fb->height : 0;
}

uint16_t fb_bpp(void) {
    struct limine_framebuffer *fb = get_fb();
    return fb ? fb->bpp : 0;
}

void set_font(const uint8_t *font) {
    if (font != NULL) {
        current_font = font;
        front_fb_cleared = 0;
    }
}

void set_default_text_color(uint32_t color) {
    default_text_color = color;
    text_color = color;
}

void set_cursor(uint32_t x, uint32_t y) {
    if (x >= term_cols) x = term_cols ? term_cols - 1 : 0;
    if (y >= term_rows) y = term_rows ? term_rows - 1 : 0;
    cursor_x = x;
    cursor_y = y;
}

void putchar_at(char c, uint32_t x, uint32_t y) {
    if ((uint8_t)c >= 128) {
        c = ' ';
    }
    if (x >= term_cols || y >= term_rows) {
        return;
    }

    uint32_t idx = y * TERMINAL_COLS + x;
    text_grid[idx]       = c;
    text_color_grid[idx] = text_color;
    bg_color_grid[idx]   = background_color;
}

static void scroll(void) {
    for (uint32_t row = 1; row < term_rows; row++) {
        for (uint32_t col = 0; col < term_cols; col++) {
            uint32_t dst = ((row - 1) * TERMINAL_COLS) + col;
            uint32_t src = (row * TERMINAL_COLS) + col;
            text_grid[dst]       = text_grid[src];
            text_color_grid[dst] = text_color_grid[src];
            bg_color_grid[dst]   = bg_color_grid[src];
        }
    }

    uint32_t blank_row = term_rows - 1;
    for (uint32_t col = 0; col < term_cols; col++) {
        uint32_t idx = blank_row * TERMINAL_COLS + col;
        text_grid[idx]       = ' ';
        text_color_grid[idx] = text_color;
        bg_color_grid[idx]   = background_color;
    }

    term_present();
}

static void newline(void) {
    cursor_x = 0;
    cursor_y++;
    if (cursor_y >= term_rows) {
        scroll();
        cursor_y = term_rows - 1;
    }
}

static void apply_ansi_sgr(void) {
    if (ansi_param_count == 0) {
        text_color = default_text_color;
        background_color = COLOR_BLACK;
        return;
    }
    for (int i = 0; i < ansi_param_count; i++) {
        uint32_t code = ansi_params[i];
        if (code == 0) {
            text_color = default_text_color;
            background_color = COLOR_BLACK;
        } else if (code >= 30 && code <= 37) {
            text_color = ansi_colors[code - 30];
        } else if (code == 39) {
            text_color = default_text_color;
        } else if (code >= 40 && code <= 47) {
            background_color = ansi_colors[code - 40];
        } else if (code == 49) {
            background_color = COLOR_BLACK;
        } else if (code >= 90 && code <= 97) {
            text_color = ansi_colors[8 + (code - 90)];
        } else if (code >= 100 && code <= 107) {
            background_color = ansi_colors[8 + (code - 100)];
        }
    }
}

void putchar(char c) {
    if (ansi_state == 1) {
        if (c == '[') {
            ansi_state = 2;
            ansi_param_count = 0;
            ansi_cur_val = 0;
            ansi_has_val = 0;
        } else {
            ansi_state = 0;
        }
        return;
    }

    if (ansi_state == 2) {
        if (c >= '0' && c <= '9') {
            if (ansi_cur_val <= 1000000U) {
                ansi_cur_val = ansi_cur_val * 10U + (uint32_t)(c - '0');
            }
            ansi_has_val = 1;
            return;
        }
        if (c == ';') {
            if (ansi_param_count < 8) {
                ansi_params[ansi_param_count++] = ansi_has_val ? ansi_cur_val : 0;
            }
            ansi_cur_val = 0;
            ansi_has_val = 0;
            return;
        }
        if (c >= 0x40 && c <= 0x7E) {
            if (ansi_has_val && ansi_param_count < 8) {
                ansi_params[ansi_param_count++] = ansi_cur_val;
            }
            if (c == 'm') {
                apply_ansi_sgr();
            } else if (c == 'J' && ansi_param_count > 0 && ansi_params[0] == 2) {
                clear();
            } else if (c == 'H' || c == 'f') {
                uint32_t r = (ansi_param_count >= 1 && ansi_params[0] > 0) ? (ansi_params[0] - 1) : 0;
                uint32_t col_pos = (ansi_param_count >= 2 && ansi_params[1] > 0) ? (ansi_params[1] - 1) : 0;
                if (r >= term_rows) r = term_rows - 1;
                if (col_pos >= term_cols) col_pos = term_cols - 1;
                cursor_y = r;
                cursor_x = col_pos;
            }
            ansi_state = 0;
            return;
        }
        ansi_state = 0;
        return;
    }

    if (c == '\033') {
        ansi_state = 1;
        return;
    }

    if (c == '\r') {
        cursor_x = 0;
        return;
    }
    if (c == '\n') {
        newline();
        term_present();
        return;
    }
    if (c == '\b') {
        if (cursor_x > 0) {
            cursor_x--;
            putchar_at(' ', cursor_x, cursor_y);
            term_present();
        }
        return;
    }
    if (c == '\t') {
        uint32_t next = (cursor_x + 4) & ~3U;
        if (next >= term_cols) newline();
        else cursor_x = next;
        return;
    }

    if (cursor_x >= term_cols) {
        newline();
    }

    putchar_at(c, cursor_x, cursor_y);
    cursor_x++;
    if (cursor_x >= term_cols) {
        newline();
    }
}

static inline void out_char(fmt_out_t *out, char c) {
    out->count++;
    if (out->emit) {
        out->emit(c, out->ctx);
    }
}

static void out_repeat(fmt_out_t *out, char c, int n) {
    while (n > 0) {
        out_char(out, c);
        n--;
    }
}

static void out_nstr(fmt_out_t *out, const char *s, size_t max_len) {
    size_t i = 0;
    while (i < max_len && s[i] != '\0') {
        out_char(out, s[i]);
        i++;
    }
}

static size_t bounded_strlen(const char *s, size_t max_len) {
    size_t n = 0;
    while (n < max_len && s[n] != '\0') {
        n++;
    }
    return n;
}

static uint64_t read_signed_arg(va_list ap, int len_mod, int *is_neg) {
    int64_t v = 0;
    switch (len_mod) {
        case 1:  v = (int64_t)(signed char)va_arg(ap, int); break;
        case 2:  v = (int64_t)(short)va_arg(ap, int); break;
        case 3:  v = (int64_t)va_arg(ap, long); break;
        case 4:  v = (int64_t)va_arg(ap, long long); break;
        case 5:  v = (int64_t)va_arg(ap, intmax_t); break;
        case 6:  v = (int64_t)va_arg(ap, int); break;
        case 7:  v = (int64_t)va_arg(ap, ptrdiff_t); break;
        default: v = (int64_t)va_arg(ap, int); break;
    }
    if (v < 0) {
        *is_neg = 1;
        return (uint64_t)(-(v + 1)) + 1ULL;
    }
    *is_neg = 0;
    return (uint64_t)v;
}

static uint64_t read_unsigned_arg(va_list ap, int len_mod) {
    switch (len_mod) {
        case 1:  return (uint64_t)(unsigned char)va_arg(ap, unsigned int);
        case 2:  return (uint64_t)(unsigned short)va_arg(ap, unsigned int);
        case 3:  return (uint64_t)va_arg(ap, unsigned long);
        case 4:  return (uint64_t)va_arg(ap, unsigned long long);
        case 5:  return (uint64_t)va_arg(ap, uintmax_t);
        case 6:  return (uint64_t)va_arg(ap, size_t);
        case 7:  return (uint64_t)va_arg(ap, ptrdiff_t);
        default: return (uint64_t)va_arg(ap, unsigned int);
    }
}

static void fmt_string(fmt_out_t *out, const fmt_spec_t *spec, const char *s) {
    if (!s) s = "(null)";
    size_t len = spec->has_prec ? bounded_strlen(s, (size_t)spec->prec) : strlen(s);
    int pad = (spec->has_width && spec->width > (int)len) ? (spec->width - (int)len) : 0;

    if (!spec->flag_left) {
        out_repeat(out, ' ', pad);
    }
    out_nstr(out, s, len);
    if (spec->flag_left) {
        out_repeat(out, ' ', pad);
    }
}

static void fmt_char(fmt_out_t *out, const fmt_spec_t *spec, char c) {
    int pad = (spec->has_width && spec->width > 1) ? (spec->width - 1) : 0;
    if (!spec->flag_left) {
        out_repeat(out, ' ', pad);
    }
    out_char(out, c);
    if (spec->flag_left) {
        out_repeat(out, ' ', pad);
    }
}

static void fmt_integer(fmt_out_t *out, const fmt_spec_t *spec, uint64_t val,
                        int base, int upper, int is_signed, int is_neg) {
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[72];
    int n_digits = 0;

    int prec_zero_val = (spec->has_prec && spec->prec == 0 && val == 0);
    if (!prec_zero_val) {
        if (val == 0) {
            rev[n_digits++] = '0';
        } else {
            while (val > 0 && n_digits < 70) {
                rev[n_digits++] = digits[val % (uint64_t)base];
                val /= (uint64_t)base;
            }
        }
    }

    int prec_zeros = (spec->has_prec && spec->prec > n_digits) ? (spec->prec - n_digits) : 0;
    int eff_digits = n_digits + prec_zeros;

    char prefix[3];
    int n_prefix = 0;
    if (is_signed) {
        if (is_neg) {
            prefix[n_prefix++] = '-';
        } else if (spec->flag_plus) {
            prefix[n_prefix++] = '+';
        } else if (spec->flag_space) {
            prefix[n_prefix++] = ' ';
        }
    } else if (spec->flag_alt) {
        if (base == 16 && val != 0) {
            prefix[n_prefix++] = '0';
            prefix[n_prefix++] = upper ? 'X' : 'x';
        } else if (base == 8 && prec_zeros == 0 && (n_digits == 0 || rev[n_digits - 1] != '0')) {
            prefix[n_prefix++] = '0';
        }
    }

    int total_content = eff_digits + n_prefix;
    int pad = (spec->has_width && spec->width > total_content) ? (spec->width - total_content) : 0;
    int zero_pad = (!spec->flag_left && !spec->has_prec && spec->flag_zero) ? pad : 0;
    int space_pad = pad - zero_pad;

    if (!spec->flag_left) {
        out_repeat(out, ' ', space_pad);
    }
    for (int i = 0; i < n_prefix; i++) {
        out_char(out, prefix[i]);
    }
    out_repeat(out, '0', zero_pad + prec_zeros);
    for (int i = n_digits - 1; i >= 0; i--) {
        out_char(out, rev[i]);
    }
    if (spec->flag_left) {
        out_repeat(out, ' ', space_pad);
    }
}

static void fmt_pointer(fmt_out_t *out, const fmt_spec_t *spec, const void *ptr) {
    if (!ptr) {
        fmt_spec_t s_spec = *spec;
        s_spec.flag_zero = 0;
        fmt_string(out, &s_spec, "(nil)");
        return;
    }

    uintptr_t u = (uintptr_t)ptr;
    char rev[20];
    int n_digits = 0;
    while (u > 0 && n_digits < 18) {
        rev[n_digits++] = "0123456789abcdef"[u & 0xFULL];
        u >>= 4;
    }
    if (n_digits == 0) rev[n_digits++] = '0';

    int prec_zeros = (spec->has_prec && spec->prec > n_digits) ? (spec->prec - n_digits) : 0;
    int eff_digits = n_digits + prec_zeros;
    int total = eff_digits + 2;
    int pad = (spec->has_width && spec->width > total) ? (spec->width - total) : 0;
    int zero_pad = (!spec->flag_left && !spec->has_prec && spec->flag_zero) ? pad : 0;
    int space_pad = pad - zero_pad;

    if (!spec->flag_left) out_repeat(out, ' ', space_pad);
    out_char(out, '0');
    out_char(out, 'x');
    out_repeat(out, '0', zero_pad + prec_zeros);
    for (int i = n_digits - 1; i >= 0; i--) {
        out_char(out, rev[i]);
    }
    if (spec->flag_left) out_repeat(out, ' ', space_pad);
}

#ifndef NO_FLOAT_PRINTF
static void fmt_float_special_or_finish(fmt_out_t *out, const fmt_spec_t *spec,
                                        int sign, const char *body, int body_len) {
    char sign_ch = 0;
    if (sign) sign_ch = '-';
    else if (spec->flag_plus) sign_ch = '+';
    else if (spec->flag_space) sign_ch = ' ';

    int total = body_len + (sign_ch ? 1 : 0);
    int pad = (spec->has_width && spec->width > total) ? (spec->width - total) : 0;
    char pad_ch = (!spec->flag_left && spec->flag_zero) ? '0' : ' ';

    if (!spec->flag_left && pad_ch == ' ') out_repeat(out, ' ', pad);
    if (sign_ch) out_char(out, sign_ch);
    if (!spec->flag_left && pad_ch == '0') out_repeat(out, '0', pad);
    out_nstr(out, body, (size_t)body_len);
    if (spec->flag_left) out_repeat(out, ' ', pad);
}

static void fmt_double(fmt_out_t *out, const fmt_spec_t *spec, double val, char conv) {
    ieee754_double_t u;
    u.d = val;
    int sign = (int)((u.u >> 63) & 1ULL);
    uint64_t exp_bits = (u.u >> 52) & 0x7FFULL;
    uint64_t frac_bits = u.u & ((1ULL << 52) - 1ULL);
    int upper = (conv == 'F' || conv == 'E' || conv == 'G');

    if (exp_bits == 0x7FFULL) {
        if (frac_bits != 0ULL) {
            const char *nan_s = upper ? "NAN" : "nan";
            fmt_spec_t no_sign = *spec;
            no_sign.flag_plus = 0;
            no_sign.flag_space = 0;
            fmt_float_special_or_finish(out, &no_sign, 0, nan_s, 3);
        } else {
            const char *inf_s = upper ? "INF" : "inf";
            fmt_float_special_or_finish(out, spec, sign, inf_s, 3);
        }
        return;
    }

    int prec = spec->has_prec ? spec->prec : 6;
    if (prec < 0) prec = 6;
    if (prec > 12) prec = 12;

    char mode = conv;
    if (conv == 'g' || conv == 'G') {
        int sig = (prec == 0) ? 1 : prec;
        double abs_v = sign ? -val : val;
        int exp10 = 0;
        if (abs_v > 0.0) {
            double tmp = abs_v;
            while (tmp >= 10.0) { tmp /= 10.0; exp10++; }
            while (tmp < 1.0)   { tmp *= 10.0; exp10--; }
        }
        if (exp10 < -4 || exp10 >= sig) {
            mode = upper ? 'E' : 'e';
            prec = sig - 1;
        } else {
            mode = upper ? 'F' : 'f';
            prec = sig - 1 - exp10;
            if (prec < 0) prec = 0;
        }
    }

    double mag = sign ? -val : val;
    char buf[128];
    int len = 0;

    char sign_ch = 0;
    if (sign) sign_ch = '-';
    else if (spec->flag_plus) sign_ch = '+';
    else if (spec->flag_space) sign_ch = ' ';

    if (mode == 'e' || mode == 'E') {
        int exp10 = 0;
        if (mag > 0.0) {
            while (mag >= 10.0) { mag /= 10.0; exp10++; }
            while (mag < 1.0)   { mag *= 10.0; exp10--; }
        }
        double scale = 1.0;
        for (int i = 0; i < prec; i++) scale *= 10.0;
        uint64_t scaled = (uint64_t)(mag * scale + 0.5);
        uint64_t limit = (uint64_t)scale * 10ULL;
        if (scaled >= limit) {
            scaled /= 10ULL;
            exp10++;
        }
        uint64_t int_part = (prec > 0) ? (scaled / (uint64_t)scale) : scaled;
        uint64_t frac_part = (prec > 0) ? (scaled % (uint64_t)scale) : 0ULL;

        buf[len++] = (char)('0' + (int)(int_part % 10ULL));
        if (prec > 0 || spec->flag_alt) {
            buf[len++] = '.';
        }
        if (prec > 0) {
            char fbuf[16];
            for (int i = prec - 1; i >= 0; i--) {
                fbuf[i] = (char)('0' + (int)(frac_part % 10ULL));
                frac_part /= 10ULL;
            }
            for (int i = 0; i < prec; i++) buf[len++] = fbuf[i];
        }
        buf[len++] = upper ? 'E' : 'e';
        int e_neg = (exp10 < 0);
        buf[len++] = e_neg ? '-' : '+';
        int e_abs = e_neg ? -exp10 : exp10;
        if (e_abs >= 100) buf[len++] = (char)('0' + (e_abs / 100) % 10);
        buf[len++] = (char)('0' + (e_abs / 10) % 10);
        buf[len++] = (char)('0' + e_abs % 10);
    } else {
        double scale = 1.0;
        for (int i = 0; i < prec; i++) scale *= 10.0;

        if (mag > 1e15) {
            uint64_t ip = (uint64_t)mag;
            char ibuf[24];
            int ilen = 0;
            while (ip > 0 && ilen < 22) {
                ibuf[ilen++] = (char)('0' + (int)(ip % 10ULL));
                ip /= 10ULL;
            }
            for (int i = ilen - 1; i >= 0; i--) buf[len++] = ibuf[i];
            if (prec > 0 || spec->flag_alt) buf[len++] = '.';
            for (int i = 0; i < prec && len < 126; i++) buf[len++] = '0';
        } else {
            uint64_t scaled = (uint64_t)(mag * scale + 0.5);
            uint64_t int_part = (prec > 0) ? (scaled / (uint64_t)scale) : scaled;
            uint64_t frac_part = (prec > 0) ? (scaled % (uint64_t)scale) : 0ULL;

            char ibuf[24];
            int ilen = 0;
            if (int_part == 0) {
                ibuf[ilen++] = '0';
            } else {
                while (int_part > 0 && ilen < 22) {
                    ibuf[ilen++] = (char)('0' + (int)(int_part % 10ULL));
                    int_part /= 10ULL;
                }
            }
            for (int i = ilen - 1; i >= 0; i--) buf[len++] = ibuf[i];

            if (prec > 0 || spec->flag_alt) {
                buf[len++] = '.';
            }
            if (prec > 0) {
                char fbuf[16];
                for (int i = prec - 1; i >= 0; i--) {
                    fbuf[i] = (char)('0' + (int)(frac_part % 10ULL));
                    frac_part /= 10ULL;
                }
                for (int i = 0; i < prec && len < 126; i++) buf[len++] = fbuf[i];
            }
        }
    }

    int total = len + (sign_ch ? 1 : 0);
    int pad = (spec->has_width && spec->width > total) ? (spec->width - total) : 0;
    char pad_ch = (!spec->flag_left && spec->flag_zero) ? '0' : ' ';

    if (!spec->flag_left && pad_ch == ' ') out_repeat(out, ' ', pad);
    if (sign_ch) out_char(out, sign_ch);
    if (!spec->flag_left && pad_ch == '0') out_repeat(out, '0', pad);
    out_nstr(out, buf, (size_t)len);
    if (spec->flag_left) out_repeat(out, ' ', pad);
}
#endif

static size_t format_core(fmt_out_t *out, const char *fmt, va_list ap) {
    if (!fmt) return 0;

    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            out_char(out, *fmt);
            continue;
        }

        fmt++;
        if (!*fmt) break;

        if (*fmt == '%') {
            out_char(out, '%');
            continue;
        }

        fmt_spec_t spec;
        memset(&spec, 0, sizeof(spec));

        for (;;) {
            if (*fmt == '-')      { spec.flag_left = 1;  fmt++; }
            else if (*fmt == '+') { spec.flag_plus = 1;  fmt++; }
            else if (*fmt == ' ') { spec.flag_space = 1; fmt++; }
            else if (*fmt == '#') { spec.flag_alt = 1;   fmt++; }
            else if (*fmt == '0') { spec.flag_zero = 1;  fmt++; }
            else break;
        }

        if (*fmt == '*') {
            int w = va_arg(ap, int);
            fmt++;
            if (w < 0) {
                spec.flag_left = 1;
                spec.width = -w;
            } else {
                spec.width = w;
            }
            spec.has_width = 1;
        } else if (*fmt >= '0' && *fmt <= '9') {
            spec.has_width = 1;
            while (*fmt >= '0' && *fmt <= '9') {
                if (spec.width < 1000000) {
                    spec.width = spec.width * 10 + (*fmt - '0');
                }
                fmt++;
            }
        }

        if (*fmt == '.') {
            fmt++;
            spec.has_prec = 1;
            if (*fmt == '*') {
                int p = va_arg(ap, int);
                fmt++;
                if (p < 0) {
                    spec.has_prec = 0;
                    spec.prec = 0;
                } else {
                    spec.prec = p;
                }
            } else {
                while (*fmt >= '0' && *fmt <= '9') {
                    if (spec.prec < 1000000) {
                        spec.prec = spec.prec * 10 + (*fmt - '0');
                    }
                    fmt++;
                }
            }
        }

        if (*fmt == 'h') {
            fmt++;
            if (*fmt == 'h') { spec.len_mod = 1; fmt++; }
            else             { spec.len_mod = 2; }
        } else if (*fmt == 'l') {
            fmt++;
            if (*fmt == 'l') { spec.len_mod = 4; fmt++; }
            else             { spec.len_mod = 3; }
        } else if (*fmt == 'j') {
            spec.len_mod = 5; fmt++;
        } else if (*fmt == 'z') {
            spec.len_mod = 6; fmt++;
        } else if (*fmt == 't') {
            spec.len_mod = 7; fmt++;
        }

        if (!*fmt) break;

        char conv = *fmt;
        switch (conv) {
            case 'c': {
                char ch = (spec.len_mod == 3) ? (char)va_arg(ap, int) : (char)va_arg(ap, int);
                fmt_char(out, &spec, ch);
                break;
            }
            case 's': {
                const char *s = va_arg(ap, const char *);
                fmt_string(out, &spec, s);
                break;
            }
            case 'd':
            case 'i': {
                int is_neg = 0;
                uint64_t mag = read_signed_arg(ap, spec.len_mod, &is_neg);
                fmt_integer(out, &spec, mag, 10, 0, 1, is_neg);
                break;
            }
            case 'u': {
                uint64_t u = read_unsigned_arg(ap, spec.len_mod);
                fmt_integer(out, &spec, u, 10, 0, 0, 0);
                break;
            }
            case 'o': {
                uint64_t u = read_unsigned_arg(ap, spec.len_mod);
                fmt_integer(out, &spec, u, 8, 0, 0, 0);
                break;
            }
            case 'x': {
                uint64_t u = read_unsigned_arg(ap, spec.len_mod);
                fmt_integer(out, &spec, u, 16, 0, 0, 0);
                break;
            }
            case 'X': {
                uint64_t u = read_unsigned_arg(ap, spec.len_mod);
                fmt_integer(out, &spec, u, 16, 1, 0, 0);
                break;
            }
            case 'p': {
                fmt_pointer(out, &spec, va_arg(ap, const void *));
                break;
            }
            case 'n': {
                int *np = va_arg(ap, int *);
                if (np) *np = (int)out->count;
                break;
            }
#ifndef NO_FLOAT_PRINTF
            case 'f':
            case 'F':
            case 'e':
            case 'E':
            case 'g':
            case 'G': {
                double d = (spec.len_mod == 3) ? va_arg(ap, double) : va_arg(ap, double);
                fmt_double(out, &spec, d, conv);
                break;
            }
#endif
            default:
                out_char(out, '%');
                out_char(out, conv);
                break;
        }
    }

    return out->count;
}

static void term_emit_cb(char c, void *ctx) {
    (void)ctx;
    putchar(c);
}

void vprintf(const char *fmt, va_list ap) {
    fmt_out_t out = { .emit = term_emit_cb, .ctx = NULL, .count = 0 };
    format_core(&out, fmt, ap);
    term_present();
}

void printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
}

typedef struct {
    char *buf;
    size_t size;
    size_t pos;
} str_buf_ctx_t;

static void buf_emit_cb(char c, void *ctx) {
    str_buf_ctx_t *b = (str_buf_ctx_t *)ctx;
    if (b->buf && b->size > 0 && b->pos + 1 < b->size) {
        b->buf[b->pos] = c;
    }
    b->pos++;
}

int vsnprintf(char *str, size_t size, const char *fmt, va_list ap) {
    str_buf_ctx_t b = { .buf = str, .size = size, .pos = 0 };
    fmt_out_t out = { .emit = buf_emit_cb, .ctx = &b, .count = 0 };
    size_t total = format_core(&out, fmt, ap);
    if (str && size > 0) {
        size_t term_idx = (b.pos < size) ? b.pos : (size - 1);
        str[term_idx] = '\0';
    }
    return (int)total;
}

int snprintf(char *str, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(str, size, fmt, ap);
    va_end(ap);
    return n;
}

#define COM1_PORT 0x3F8

void init_serial(void) {
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x80);
    outb(COM1_PORT + 0, 0x03);
    outb(COM1_PORT + 1, 0x00);
    outb(COM1_PORT + 3, 0x03);
    outb(COM1_PORT + 2, 0xC7);
    outb(COM1_PORT + 4, 0x0B);
}

int sis_transmit_empty(void) {
    return inb(COM1_PORT + 5) & 0x20;
}

static void serial_putc(char c) {
    while (!sis_transmit_empty()) {}
    outb(COM1_PORT, (uint8_t)c);
}

static void serial_out(char c) {
    if (c == '\n') serial_putc('\r');
    serial_putc(c);
}

static void serial_emit_cb(char c, void *ctx) {
    (void)ctx;
    serial_out(c);
}

void serial_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fmt_out_t out = { .emit = serial_emit_cb, .ctx = NULL, .count = 0 };
    format_core(&out, fmt, ap);
    va_end(ap);
}

void sprintf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fmt_out_t out = { .emit = serial_emit_cb, .ctx = NULL, .count = 0 };
    format_core(&out, fmt, ap);
    va_end(ap);
}

size_t input(char *prompt, char *buf, size_t max) {
    if (!buf || max == 0) {
        return 0;
    }

    if (prompt) {
        printf("%s", prompt);
    }

    size_t len = 0;

    while (1) {
        int k = 0;
        while ((k = xhci.hid->get_key()) <= 0) {
            sleep_ms(1);
        }

        char ch = (char)k;

        if (ch == '\r' || ch == '\n') {
            printf("\n");
            break;
        }

        if (ch == '\b' || ch == 0x7f) {
            if (len > 0) {
                len--;
                printf("\b \b");
            }
            continue;
        }

        if (len + 1 < max && ch >= 32 && ch < 127) {
            buf[len++] = ch;
            printf("%c", ch);
        }
    }

    buf[len] = '\0';
    return len;
}
