#include "../../library/dogeio.h"
#include "../../library/string.h"

#define C_RESET   "\033[0m"
#define C_BOLD    "\033[1m"
#define C_RED     "\033[31m"
#define C_GREEN   "\033[32m"
#define C_YELLOW  "\033[33m"
#define C_BLUE    "\033[34m"
#define C_MAGENTA "\033[35m"
#define C_CYAN    "\033[36m"
#define C_GRAY    "\033[90m"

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

static void run_command(char *line) {
    char *argv[32];
    int argc = 0;
    char *p = line;

    while (*p && argc < 31) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    argv[argc] = NULL;
    if (argc == 0) return;

    if (strcmp(argv[0], "help") == 0) {
        printf(C_BOLD C_CYAN "Welcome to WindogeOS v0.5 Beta 2\n" C_RESET);
        printf(C_GRAY "I rewrote the whole thing again :/, but for now this is\n\
the test version of dogeshell, will be completed soon. Most stuff\n\
is incomplete for now.\n\n" C_RESET);
        printf(C_BOLD C_YELLOW "Built-in commands:\n" C_RESET);
        printf("  " C_GREEN "help" C_RESET "                 Show this list\n");
        printf("  " C_GREEN "clear" C_RESET "                Clear the screen\n");
        printf("  " C_GREEN "print / echo" C_RESET " " C_CYAN "<text>" C_RESET "  Print text\n");
        printf("  " C_GREEN "cd" C_RESET " " C_CYAN "<dir>" C_RESET "             Change directory\n");
        printf("  " C_GREEN "mkdir" C_RESET " " C_CYAN "<dir>" C_RESET "          Create directory\n");
        printf("  " C_GREEN "touch" C_RESET " " C_CYAN "<file>" C_RESET "         Create empty file\n");
        printf("  " C_GREEN "rm" C_RESET " " C_CYAN "<file>" C_RESET "            Delete file\n");
        printf("  " C_GREEN "cat" C_RESET " " C_CYAN "<file>" C_RESET "           Read file contents\n");
        printf("  " C_GREEN "write" C_RESET " " C_CYAN "<file> <text>" C_RESET "  Write text to file\n");
        printf("  " C_GREEN "time" C_RESET "                 Show current date and time\n");
        printf("  " C_GREEN "sleep" C_RESET " " C_CYAN "<ms>" C_RESET "           Pause for milliseconds\n");
        printf("  " C_GREEN "pid" C_RESET "                  Show current process ID\n");
        printf("  " C_GREEN "net" C_RESET "                  Initialize and check network\n");
        printf("  " C_GREEN "dns" C_RESET " " C_CYAN "<host>" C_RESET "           Resolve domain to IPv4\n");
        printf("  " C_GREEN "http" C_RESET " " C_CYAN "<host> [path]" C_RESET "   Fetch HTTP GET response\n");
        printf("  " C_GREEN "reboot / shutdown" C_RESET "    Power control\n");
        printf("  " C_GREEN "exit" C_RESET "                 Exit DogeShell\n");
        return;
    }

    if (strcmp(argv[0], "clear") == 0) {
        gfx.clear();
        gfx.set_cursor(0, 0);
        return;
    }

    if (strcmp(argv[0], "print") == 0 || strcmp(argv[0], "echo") == 0) {
        print_args(argc, argv, 1);
        return;
    }

    if (strcmp(argv[0], "exit") == 0) {
        proccess.exit();
        return;
    }

    if (strcmp(argv[0], "pid") == 0) {
        printf(C_CYAN "PID: " C_BOLD "%d\n" C_RESET, proccess.getpid());
        return;
    }

    if (strcmp(argv[0], "cd") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: cd <dir>\n" C_RESET); return; }
        if (fs.chdir(argv[1]) != 0) printf(C_RED "cd: failed to open %s\n" C_RESET, argv[1]);
        return;
    }

    if (strcmp(argv[0], "mkdir") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: mkdir <dir>\n" C_RESET); return; }
        if (fs.mkdir(argv[1]) != 0) printf(C_RED "mkdir: failed to create %s\n" C_RESET, argv[1]);
        return;
    }

    if (strcmp(argv[0], "touch") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: touch <file>\n" C_RESET); return; }
        if (fs.create(argv[1]) != 0) printf(C_RED "touch: failed to create %s\n" C_RESET, argv[1]);
        return;
    }

    if (strcmp(argv[0], "rm") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: rm <file>\n" C_RESET); return; }
        if (fs.delete(argv[1]) != 0) printf(C_RED "rm: failed to delete %s\n" C_RESET, argv[1]);
        return;
    }

    if (strcmp(argv[0], "cat") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: cat <file>\n" C_RESET); return; }
        if (!fs.exists(argv[1])) { printf(C_RED "cat: %s not found\n" C_RESET, argv[1]); return; }
        char buf[1024];
        memset(buf, 0, sizeof(buf));
        int bytes = fs.read(argv[1], buf, sizeof(buf) - 1);
        if (bytes > 0) printf("%s\n", buf);
        return;
    }

    if (strcmp(argv[0], "write") == 0) {
        if (argc < 3) { printf(C_YELLOW "Usage: write <file> <text>\n" C_RESET); return; }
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
        if (fs.write(argv[1], buf, pos) < 0) {
            printf(C_RED "write: failed writing to %s\n" C_RESET, argv[1]);
        }
        return;
    }

    if (strcmp(argv[0], "time") == 0) {
        time_data_t t;
        if (time.get(&t) == 0) {
            printf(C_CYAN "%04u-%02u-%02u " C_GREEN "%02u:%02u:%02u\n" C_RESET,
                   t.year, t.month, t.day, t.hour, t.minutes, t.second);
        } else {
            printf(C_RED "time: unavailable\n" C_RESET);
        }
        return;
    }

    if (strcmp(argv[0], "sleep") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: sleep <ms>\n" C_RESET); return; }
        system.sleep(parse_u64(argv[1]));
        return;
    }

    if (strcmp(argv[0], "reboot") == 0) {
        printf(C_YELLOW "Rebooting...\n" C_RESET);
        system.reboot();
        return;
    }

    if (strcmp(argv[0], "shutdown") == 0) {
        printf(C_YELLOW "Shutting down...\n" C_RESET);
        system.shutdown();
        return;
    }

    if (strcmp(argv[0], "net") == 0) {
        int st = network.status();
        if (st == 0) {
            printf(C_YELLOW "Initializing network...\n" C_RESET);
            network.init();
            st = network.status();
        }
        printf("Network status: %s%d\n" C_RESET, st ? C_GREEN : C_RED, st);
        return;
    }

    if (strcmp(argv[0], "dns") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: dns <host>\n" C_RESET); return; }
        uint8_t ip[4] = {0};
        if (network.dns(argv[1], ip) == 0) {
            printf("%s -> " C_GREEN "%u.%u.%u.%u\n" C_RESET, argv[1], ip[0], ip[1], ip[2], ip[3]);
        } else {
            printf(C_RED "dns: failed to resolve %s\n" C_RESET, argv[1]);
        }
        return;
    }

    if (strcmp(argv[0], "http") == 0) {
        if (argc < 2) { printf(C_YELLOW "Usage: http <host> [path]\n" C_RESET); return; }
        char *req_path = (argc >= 3) ? argv[2] : "/";
        char resp[1024];
        memset(resp, 0, sizeof(resp));
        if (network.http(argv[1], req_path, resp, sizeof(resp) - 1) > 0) {
            printf("%s\n", resp);
        } else {
            printf(C_RED "http: request failed\n" C_RESET);
        }
        return;
    }

    char path[128];
    if (argv[0][0] == '/') {
        strncpy(path, argv[0], sizeof(path) - 1);
        path[sizeof(path) - 1] = '\0';
    } else {
        strncpy(path, "/programs/", sizeof(path) - 1);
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
        printf(C_RED "Unknown command: " C_BOLD "%s" C_RESET C_GRAY " (type 'help')\n" C_RESET, argv[0]);
        return;
    }

    proccess.start(path, 4194304, argc, argv);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf(C_BOLD C_CYAN "DogeShell 0.2" C_RESET C_GRAY " (type 'help' for commands)\n" C_RESET);

    for (;;) {
        char command[256];
        memset(command, 0, sizeof(command));
        size_t len = input(C_BOLD C_GREEN "> " C_RESET, command, sizeof(command));
        if (len == 0) continue;
        char *line = trim(command);
        if (line[0]) run_command(line);
    }
}
