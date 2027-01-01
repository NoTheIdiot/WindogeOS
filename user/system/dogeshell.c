#include "../../library/dogeio.h"
#include "../../library/string.h"

#define C_RESET   "\033[0m"
#define C_BOLD    "\033[1m"
#define C_RED     "\033[31m"
#define C_GREEN   "\033[32m"
#define C_YELLOW  "\033[33m"
#define C_CYAN    "\033[36m"
#define C_GRAY    "\033[90m"

#define MAX_VARS 16

typedef struct {
    char key[24];
    char val[96];
} env_var_t;

static env_var_t vars[MAX_VARS];
static int var_count = 0;

static void set_var(const char *key, const char *val) {
    for (int i = 0; i < var_count; i++) {
        if (strcmp(vars[i].key, key) == 0) {
            strncpy(vars[i].val, val, sizeof(vars[i].val) - 1);
            vars[i].val[sizeof(vars[i].val) - 1] = '\0';
            return;
        }
    }
    if (var_count < MAX_VARS) {
        strncpy(vars[var_count].key, key, sizeof(vars[var_count].key) - 1);
        vars[var_count].key[sizeof(vars[var_count].key) - 1] = '\0';
        strncpy(vars[var_count].val, val, sizeof(vars[var_count].val) - 1);
        vars[var_count].val[sizeof(vars[var_count].val) - 1] = '\0';
        var_count++;
    }
}

static const char *get_var(const char *key) {
    for (int i = 0; i < var_count; i++) {
        if (strcmp(vars[i].key, key) == 0) return vars[i].val;
    }
    return "";
}

static void expand_vars(const char *src, char *dst, size_t max) {
    size_t out = 0;
    for (size_t i = 0; src[i] && out + 1 < max; ) {
        if (src[i] == '$' && ((src[i + 1] >= 'A' && src[i + 1] <= 'Z') ||
                              (src[i + 1] >= 'a' && src[i + 1] <= 'z') ||
                              src[i + 1] == '_')) {
            i++;
            char name[24];
            size_t n = 0;
            while (((src[i] >= 'A' && src[i] <= 'Z') ||
                    (src[i] >= 'a' && src[i] <= 'z') ||
                    (src[i] >= '0' && src[i] <= '9') ||
                    src[i] == '_') && n + 1 < sizeof(name)) {
                name[n++] = src[i++];
            }
            name[n] = '\0';
            const char *val = get_var(name);
            for (size_t k = 0; val[k] && out + 1 < max; k++) {
                dst[out++] = val[k];
            }
        } else {
            dst[out++] = src[i++];
        }
    }
    dst[out] = '\0';
}

static char *trim(char *line) {
    while (*line == ' ' || *line == '\t') line++;
    size_t len = strlen(line);
    while (len && (line[len - 1] == ' ' || line[len - 1] == '\t' ||
                   line[len - 1] == '\r' || line[len - 1] == '\n')) {
        line[--len] = '\0';
    }
    return line;
}

static uint64_t parse_u64(const char *s) {
    uint64_t val = 0;
    while (*s >= '0' && *s <= '9') {
        val = val * 10 + (uint64_t)(*s - '0');
        s++;
    }
    return val;
}

static void print_args(int argc, char **argv, int start) {
    for (int i = start; i < argc; i++) {
        if (i > start) putchar(' ');
        printf("%s", argv[i]);
    }
    putchar('\n');
}

static int run_single_command(char *raw_line);

static int run_command(char *line) {
    int last_status = 0;
    char *p = line;

    while (*p) {
        char *cmd = p;
        int in_quotes = 0;
        while (*p) {
            if (*p == '"') {
                in_quotes = !in_quotes;
            } else if (*p == ';' && !in_quotes) {
                break;
            }
            p++;
        }
        if (*p == ';') {
            *p++ = '\0';
        }
        char *trimmed = trim(cmd);
        if (trimmed[0]) {
            last_status = run_single_command(trimmed);
        }
    }
    return last_status;
}

static int run_script_buffer(char *buf) {
    char *lines[64];
    int line_count = 0;
    char *p = buf;

    while (*p && line_count < 64) {
        lines[line_count++] = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') *p++ = '\0';
    }

    int skip_depth = 0;
    int loop_start = -1;
    int loop_rem = 0;

    for (int i = 0; i < line_count; i++) {
        char *line = trim(lines[i]);
        if (!line[0] || line[0] == '#') continue;

        if (strncmp(line, "if ", 3) == 0) {
            if (skip_depth > 0) {
                skip_depth++;
                continue;
            }
            char cond[128];
            expand_vars(line + 3, cond, sizeof(cond));
            char *c = trim(cond);
            int ok = 0;
            if (strncmp(c, "exists ", 7) == 0) {
                ok = fs.exists(trim(c + 7)) ? 1 : 0;
            } else if (strcmp(c, "net") == 0) {
                ok = network.status() ? 1 : 0;
            }
            if (!ok) skip_depth = 1;
            continue;
        }

        if (strcmp(line, "endif") == 0) {
            if (skip_depth > 0) skip_depth--;
            continue;
        }

        if (skip_depth > 0) continue;

        if (strncmp(line, "repeat ", 7) == 0) {
            char count_str[32];
            expand_vars(line + 7, count_str, sizeof(count_str));
            int count = (int)parse_u64(trim(count_str));
            if (count > 0) {
                loop_start = i;
                loop_rem = count;
            }
            continue;
        }

        if (strcmp(line, "endrepeat") == 0) {
            if (loop_start >= 0 && --loop_rem > 0) {
                i = loop_start;
            } else {
                loop_start = -1;
            }
            continue;
        }

        run_command(line);
    }
    return 0;
}

static int run_script_file(const char *path) {
    if (!fs.exists((char *)path)) {
        printf(C_RED "run: %s not found\n" C_RESET, path);
        return -1;
    }
    char buf[2048];
    memset(buf, 0, sizeof(buf));
    int bytes = fs.read((char *)path, buf, sizeof(buf) - 1);
    if (bytes <= 0) return -1;
    return run_script_buffer(buf);
}

static int run_single_command(char *raw_line) {
    char expanded[256];
    expand_vars(raw_line, expanded, sizeof(expanded));
    char *line = trim(expanded);
    if (!line[0] || line[0] == '#') return 0;

    char *argv[32];
    int argc = 0;
    char *p = line;

    while (*p && argc < 31) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (*p == '"') {
            p++;
            argv[argc++] = p;
            while (*p && *p != '"') p++;
            if (*p) *p++ = '\0';
        } else {
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = '\0';
        }
    }
    argv[argc] = NULL;
    if (argc == 0) return 0;

    if (strcmp(argv[0], "set") == 0) {
        if (argc < 3) { printf(C_YELLOW "Usage: set <VAR> <value>\n" C_RESET); return -1; }
        set_var(argv[1], argv[2]);
        return 0;
    }

    if (strcmp(argv[0], "env") == 0) {
        for (int i = 0; i < var_count; i++) {
            printf(C_CYAN "%s" C_RESET "=%s\n", vars[i].key, vars[i].val);
        }
        return 0;
    }

    if (strcmp(argv[0], "run") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: run <script.sh>\n" C_RESET); return -1; }
        return run_script_file(argv[1]);
    }

    if (strcmp(argv[0], "help") == 0) {
        printf(C_BOLD C_CYAN "DogeShell 0.3\n" C_RESET);
        printf("  " C_GREEN "run" C_RESET " " C_CYAN "<script>" C_RESET "         Execute script file\n");
        printf("  " C_GREEN "set / env" C_RESET "            Set or list $VARIABLES\n");
        printf("  " C_GREEN "print / echo" C_RESET " " C_CYAN "<text>" C_RESET "  Print text\n");
        printf("  " C_GREEN "clear" C_RESET "                Clear screen\n");
        printf("  " C_GREEN "cd / mkdir / touch / rm / cat / write\n" C_RESET);
        printf("  " C_GREEN "time / sleep / pid / net / dns / http\n" C_RESET);
        printf("  " C_GREEN "reboot / shutdown / exit\n" C_RESET);
        printf("  " C_GRAY "Chain commands with ; (e.g. cmd1 ; cmd2)\n" C_RESET);
        return 0;
    }

    if (strcmp(argv[0], "clear") == 0) {
        gfx.clear();
        gfx.set_cursor(0, 0);
        return 0;
    }

    if (strcmp(argv[0], "print") == 0 || strcmp(argv[0], "echo") == 0) {
        print_args(argc, argv, 1);
        return 0;
    }

    if (strcmp(argv[0], "exit") == 0) {
        proccess.exit();
        return 0;
    }

    if (strcmp(argv[0], "pid") == 0) {
        printf(C_CYAN "PID: " C_BOLD "%d\n" C_RESET, proccess.getpid());
        return 0;
    }

    if (strcmp(argv[0], "cd") == 0) {
        if (argc < 2) return -1;
        return fs.chdir(argv[1]);
    }

    if (strcmp(argv[0], "mkdir") == 0) {
        if (argc < 2) return -1;
        return fs.mkdir(argv[1]);
    }

    if (strcmp(argv[0], "touch") == 0) {
        if (argc < 2) return -1;
        return fs.create(argv[1]);
    }

    if (strcmp(argv[0], "rm") == 0) {
        if (argc < 2) return -1;
        return fs.delete(argv[1]);
    }

    if (strcmp(argv[0], "cat") == 0) {
        if (argc < 2 || !fs.exists(argv[1])) return -1;
        char buf[1024];
        memset(buf, 0, sizeof(buf));
        int bytes = fs.read(argv[1], buf, sizeof(buf) - 1);
        if (bytes > 0) printf("%s\n", buf);
        return 0;
    }

    if (strcmp(argv[0], "write") == 0) {
        if (argc < 3) return -1;
        char buf[512];
        memset(buf, 0, sizeof(buf));
        size_t pos = 0;
        for (int i = 2; i < argc && pos < sizeof(buf) - 2; i++) {
            if (i > 2) buf[pos++] = ' ';
            size_t alen = strlen(argv[i]);
            if (pos + alen >= sizeof(buf) - 1) alen = sizeof(buf) - 1 - pos;
            memcpy(buf + pos, argv[i], alen);
            pos += alen;
        }
        if (!fs.exists(argv[1])) fs.create(argv[1]);
        return fs.write(argv[1], buf, pos);
    }

    if (strcmp(argv[0], "time") == 0) {
        time_data_t t;
        if (time.get(&t) == 0) {
            printf(C_CYAN "%04u-%02u-%02u " C_GREEN "%02u:%02u:%02u\n" C_RESET,
                   t.year, t.month, t.day, t.hour, t.minutes, t.second);
            return 0;
        }
        return -1;
    }

    if (strcmp(argv[0], "sleep") == 0) {
        if (argc < 2) return -1;
        system.sleep(parse_u64(argv[1]));
        return 0;
    }

    if (strcmp(argv[0], "reboot") == 0) {
        system.reboot();
        return 0;
    }

    if (strcmp(argv[0], "shutdown") == 0) {
        system.shutdown();
        return 0;
    }

    if (strcmp(argv[0], "net") == 0) {
        if (network.status() == 0) network.init();
        printf("Network status: %d\n", network.status());
        return 0;
    }

    if (strcmp(argv[0], "dns") == 0) {
        if (argc < 2) return -1;
        uint8_t ip[4] = {0};
        if (network.dns(argv[1], ip) == 0) {
            printf("%s -> %u.%u.%u.%u\n", argv[1], ip[0], ip[1], ip[2], ip[3]);
            return 0;
        }
        return -1;
    }

    if (strcmp(argv[0], "http") == 0) {
        if (argc < 2) return -1;
        char *req_path = (argc >= 3) ? argv[2] : "/";
        char resp[1024];
        memset(resp, 0, sizeof(resp));
        if (network.http(argv[1], req_path, resp, sizeof(resp) - 1) > 0) {
            printf("%s\n", resp);
            return 0;
        }
        return -1;
    }

    size_t cmd_len = strlen(argv[0]);
    if (cmd_len > 3 && strcmp(argv[0] + cmd_len - 3, ".sh") == 0) {
        return run_script_file(argv[0]);
    }

    char path[128];
    if (argv[0][0] == '/') {
        strncpy(path, argv[0], sizeof(path) - 1);
        path[sizeof(path) - 1] = '\0';
    } else {
        strncpy(path, get_var("PATH"), sizeof(path) - 1);
        path[sizeof(path) - 1] = '\0';
        size_t used = strlen(path);
        strncpy(path + used, argv[0], sizeof(path) - used - 1);
        path[sizeof(path) - 1] = '\0';
        size_t len = strlen(path);
        if (len < sizeof(path) - 5 && !strstr(path, ".elf")) {
            strncpy(path + len, ".elf", sizeof(path) - len - 1);
            path[sizeof(path) - 1] = '\0';
        }
    }

    if (!fs.exists(path)) {
        printf(C_RED "Unknown command: " C_BOLD "%s\n" C_RESET, argv[0]);
        return -1;
    }

    proccess.start(path, 4194304, argc, argv);
    return 0;
}

int main(int argc, char **argv) {
    set_var("PATH", "/programs/");
    set_var("OS", "WindogeOS");
    set_var("VER", "0.5-beta2");

    if (argc >= 2) {
        return run_script_file(argv[1]);
    }

    printf(C_BOLD C_CYAN "DogeShell 0.3" C_RESET C_GRAY " (type 'help' for commands)\n" C_RESET);

    for (;;) {
        char command[256];
        memset(command, 0, sizeof(command));
        size_t len = input(C_BOLD C_GREEN "> " C_RESET, command, sizeof(command));
        if (len == 0) continue;
        run_command(command);
    }
}
