#include "../../library/dogeio.h"
#include "../../library/string.h"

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
        printf("Welcome to WindogeOS v0.5 Beta 2\n");
        printf("I rewrote the whole thing again :/, but for now this is\n\
the test version of dogeshell, will be completed soon. Most stuff\n\
is incomplete for now.");
        printf("Built-in commands:\n");
        printf("  help                 Show this list\n");
        printf("  clear                Clear the screen\n");
        printf("  print / echo <text>  Print text\n");
        printf("  cd <dir>             Change directory\n");
        printf("  mkdir <dir>          Create directory\n");
        printf("  touch <file>         Create empty file\n");
        printf("  rm <file>            Delete file\n");
        printf("  cat <file>           Read file contents\n");
        printf("  write <file> <text>  Write text to file\n");
        printf("  time                 Show current date and time\n");
        printf("  sleep <ms>           Pause for milliseconds\n");
        printf("  pid                  Show current process ID\n");
        printf("  net                  Initialize and check network\n");
        printf("  dns <host>           Resolve domain to IPv4\n");
        printf("  http <host> [path]   Fetch HTTP GET response\n");
        printf("  reboot / shutdown    Power control\n");
        printf("  exit                 Exit DogeShell\n");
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
        printf("PID: %d\n", proccess.getpid());
        return;
    }

    /* --- Filesystem --- */
    if (strcmp(argv[0], "cd") == 0) {
        if (argc < 2) { printf("Usage: cd <dir>\n"); return; }
        if (fs.chdir(argv[1]) != 0) printf("cd: failed to open %s\n", argv[1]);
        return;
    }

    if (strcmp(argv[0], "mkdir") == 0) {
        if (argc < 2) { printf("Usage: mkdir <dir>\n"); return; }
        if (fs.mkdir(argv[1]) != 0) printf("mkdir: failed to create %s\n", argv[1]);
        return;
    }

    if (strcmp(argv[0], "touch") == 0) {
        if (argc < 2) { printf("Usage: touch <file>\n"); return; }
        if (fs.create(argv[1]) != 0) printf("touch: failed to create %s\n", argv[1]);
        return;
    }

    if (strcmp(argv[0], "rm") == 0) {
        if (argc < 2) { printf("Usage: rm <file>\n"); return; }
        if (fs.delete(argv[1]) != 0) printf("rm: failed to delete %s\n", argv[1]);
        return;
    }

    if (strcmp(argv[0], "cat") == 0) {
        if (argc < 2) { printf("Usage: cat <file>\n"); return; }
        if (!fs.exists(argv[1])) { printf("cat: %s not found\n", argv[1]); return; }
        char buf[1024];
        memset(buf, 0, sizeof(buf));
        int bytes = fs.read(argv[1], buf, sizeof(buf) - 1);
        if (bytes > 0) printf("%s\n", buf);
        return;
    }

    if (strcmp(argv[0], "write") == 0) {
        if (argc < 3) { printf("Usage: write <file> <text>\n"); return; }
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
            printf("write: failed writing to %s\n", argv[1]);
        }
        return;
    }

    if (strcmp(argv[0], "time") == 0) {
        time_data_t t;
        if (time.get(&t) == 0) {
            printf("%04u-%02u-%02u %02u:%02u:%02u\n",
                   t.year, t.month, t.day, t.hour, t.minutes, t.second);
        } else {
            printf("time: unavailable\n");
        }
        return;
    }

    if (strcmp(argv[0], "sleep") == 0) {
        if (argc < 2) { printf("Usage: sleep <ms>\n"); return; }
        system.sleep(parse_u64(argv[1]));
        return;
    }

    if (strcmp(argv[0], "reboot") == 0) {
        printf("Rebooting...\n");
        system.reboot();
        return;
    }

    if (strcmp(argv[0], "shutdown") == 0) {
        printf("Shutting down...\n");
        system.shutdown();
        return;
    }

    if (strcmp(argv[0], "net") == 0) {
        int st = network.status();
        if (st == 0) {
            printf("Initializing network...\n");
            network.init();
            st = network.status();
        }
        printf("Network status: %d\n", st);
        return;
    }

    if (strcmp(argv[0], "dns") == 0) {
        if (argc < 2) { printf("Usage: dns <host>\n"); return; }
        uint8_t ip[4] = {0};
        if (network.dns(argv[1], ip) == 0) {
            printf("%s -> %u.%u.%u.%u\n", argv[1], ip[0], ip[1], ip[2], ip[3]);
        } else {
            printf("dns: failed to resolve %s\n", argv[1]);
        }
        return;
    }

    if (strcmp(argv[0], "http") == 0) {
        if (argc < 2) { printf("Usage: http <host> [path]\n"); return; }
        char *req_path = (argc >= 3) ? argv[2] : "/";
        char resp[1024];
        memset(resp, 0, sizeof(resp));
        if (network.http(argv[1], req_path, resp, sizeof(resp) - 1) > 0) {
            printf("%s\n", resp);
        } else {
            printf("http: request failed\n");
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
        printf("Unknown command: %s (type 'help')\n", argv[0]);
        return;
    }

    proccess.start(path, 4194304, argc, argv);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("DogeShell 0.2 (type 'help' for commands)\n");

    for (;;) {
        char command[256];
        memset(command, 0, sizeof(command));
        size_t len = input("> ", command, sizeof(command));
        if (len == 0) continue;
        char *line = trim(command);
        if (line[0]) run_command(line);
    }
}
