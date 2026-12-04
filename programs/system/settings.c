#include "../../dogec/dogeio.h"
#include "../../dogec/stdio.h"
#include "../../dogec/string.h"

#define CONFIG_PATH ".windoge"
#define CONFIG_SIZE 256
#define INPUT_SIZE 16

typedef struct {
    const char *label;
    const char *path;
} setting_option_t;

static const setting_option_t shells[] = {
    {"Dogeshell", "/system/dogeshell"},
    {"sh", "/programs/sh"},
};

static const setting_option_t fonts[] = {
    {"VGA Text", "vga_text"},
    {"Terminus", "terminus"},
    {"Ubuntu Mono", "ubuntu_mono"},
    {"Tamzen", "tamzen"},
    {"Spleen", "spleen"},
    {"LinuxFont", "linuxfont"},
};

static const setting_option_t colors[] = {
    {"Gray", "gray"},
    {"Red", "red"},
    {"Green", "green"},
    {"Yellow", "yellow"},
    {"Blue", "blue"},
    {"Magenta", "magenta"},
    {"Cyan", "cyan"},
    {"White", "white"},
    {"Bright black", "bright_black"},
    {"Bright red", "bright_red"},
    {"Bright green", "bright_green"},
    {"Bright yellow", "bright_yellow"},
    {"Bright blue", "bright_blue"},
    {"Bright magenta", "bright_magenta"},
    {"Bright cyan", "bright_cyan"},
    {"Bright white", "bright_white"},
};

static int option_index(const setting_option_t *options, size_t count,
                        const char *value) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(options[i].path, value) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void load_settings(char *shell, size_t shell_size,
                          char *font, size_t font_size,
                          char *color, size_t color_size) {
    char config[CONFIG_SIZE];
    int64_t length = fs_read(CONFIG_PATH, config, sizeof(config) - 1);

    strncpy(shell, shells[0].path, shell_size - 1);
    shell[shell_size - 1] = '\0';
    strncpy(font, fonts[0].path, font_size - 1);
    font[font_size - 1] = '\0';
    strncpy(color, colors[0].path, color_size - 1);
    color[color_size - 1] = '\0';
    if (length <= 0 || (uint64_t)length >= sizeof(config)) {
        return;
    }
    config[length] = '\0';

    char *line = config;
    while (*line) {
        char *end = line;
        while (*end && *end != '\n' && *end != '\r') {
            end++;
        }
        if (*end) {
            *end++ = '\0';
        }
        if (strncmp(line, "shell=", 6) == 0 &&
            option_index(shells, sizeof(shells) / sizeof(shells[0]),
                         line + 6) >= 0) {
            strncpy(shell, line + 6, shell_size - 1);
            shell[shell_size - 1] = '\0';
        } else if (strncmp(line, "font=", 5) == 0 &&
                   option_index(fonts, sizeof(fonts) / sizeof(fonts[0]),
                                line + 5) >= 0) {
            strncpy(font, line + 5, font_size - 1);
            font[font_size - 1] = '\0';
        } else if (strncmp(line, "color=", 6) == 0 &&
                   option_index(colors, sizeof(colors) / sizeof(colors[0]),
                                line + 6) >= 0) {
            strncpy(color, line + 6, color_size - 1);
            color[color_size - 1] = '\0';
        }
        line = end;
    }
}

static int save_settings(const char *shell, const char *font,
                         const char *color) {
    char config[CONFIG_SIZE];
    int length = snprintf(config, sizeof(config),
                          "shell=%s\nfont=%s\ncolor=%s\n",
                          shell, font, color);
    if (length < 0 || (size_t)length >= sizeof(config)) {
        return -1;
    }
    return fs_write_all(CONFIG_PATH, config, (uint64_t)length);
}

static int choose_option(const char *title, const setting_option_t *options,
                         size_t count, const char *current) {
    char choice[INPUT_SIZE] = {0};

    clear();
    printf("Settings - %s\n\n", title);
    for (size_t i = 0; i < count; i++) {
        printf("  %u) %s%s\n", (unsigned)(i + 1), options[i].label,
               strcmp(current, options[i].path) == 0 ? " (current)" : "");
    }
    printf("  0) Cancel\n\n");
    printf("Choose an option: ");
    if (input(choice, sizeof(choice)) < 0) {
        return -1;
    }
    if (choice[0] < '1' || choice[0] > '9' || choice[1] != '\0') {
        return -1;
    }

    int selected = choice[0] - '1';
    return (size_t)selected < count ? selected : -1;
}

static void show_saved_message(const char *setting) {
    printf("\nSaved %s. Restart WindogeOS for the change to take effect.\n",
           setting);
    printf("Press any key to continue.");
    getkey();
}

void _start(void) {
    char shell[64];
    char font[32];
    char color[32];
    load_settings(shell, sizeof(shell), font, sizeof(font),
                  color, sizeof(color));

    while (1) {
        clear();
        int shell_index = option_index(
            shells, sizeof(shells) / sizeof(shells[0]), shell);
        int font_index = option_index(
            fonts, sizeof(fonts) / sizeof(fonts[0]), font);
        int color_index = option_index(
            colors, sizeof(colors) / sizeof(colors[0]), color);
        printf("WindogeOS Settings\n\n");
        printf("Default shell: %s\n", shell_index >= 0
                   ? shells[shell_index].label : "Unknown");
        printf("Default font:  %s\n\n", font_index >= 0
                   ? fonts[font_index].label : "Unknown");
        printf("Default color: %s\n\n", color_index >= 0
                   ? colors[color_index].label : "Unknown");
        printf("  1) Change default shell\n");
        printf("  2) Change default font\n");
        printf("  3) Change default color\n");
        printf("  4) Exit\n\n");

        char choice[INPUT_SIZE];
        memset(choice, 0, INPUT_SIZE);
        printf("Choose an option: ");
        if (input(choice, sizeof(choice)) < 0) {
            continue;
        }
        if (strcmp(choice, "1") == 0) {
            int selected = choose_option(
                "Default shell", shells,
                sizeof(shells) / sizeof(shells[0]), shell);
            if (selected >= 0) {
                strncpy(shell, shells[selected].path, sizeof(shell) - 1);
                shell[sizeof(shell) - 1] = '\0';
                if (save_settings(shell, font, color) != 0) {
                    printf("\nCould not save settings.\n");
                    getkey();
                } else {
                    show_saved_message("default shell");
                }
            }
        } else if (strcmp(choice, "2") == 0) {
            int selected = choose_option(
                "Default font", fonts,
                sizeof(fonts) / sizeof(fonts[0]), font);
            if (selected >= 0) {
                strncpy(font, fonts[selected].path, sizeof(font) - 1);
                font[sizeof(font) - 1] = '\0';
                if (save_settings(shell, font, color) != 0) {
                    printf("\nCould not save settings.\n");
                    getkey();
                } else {
                    show_saved_message("default font");
                }
            }
        } else if (strcmp(choice, "3") == 0) {
            int selected = choose_option(
                "Default color", colors,
                sizeof(colors) / sizeof(colors[0]), color);
            if (selected >= 0) {
                strncpy(color, colors[selected].path, sizeof(color) - 1);
                color[sizeof(color) - 1] = '\0';
                if (save_settings(shell, font, color) != 0) {
                    printf("\nCould not save settings.\n");
                    getkey();
                } else {
                    show_saved_message("default color");
                }
            }
        } else if (strcmp(choice, "4") == 0) {
            doge_exit();
        }
    }
}
