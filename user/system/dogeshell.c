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

static void run_command(char *line) {
    char *argv[32];
    int argc = 0;
    char *p = line;
    while (*p && argc < 31) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) {
            *p++ = '\0';
        }
    }
    argv[argc] = NULL;
    if (argc == 0) return;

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
    if (strcmp(argv[0], "print") == 0) {
        if (argv[1] == NULL) return;

        printf("%s\n", argv[1]);
        return;
    }

    proccess.start(path, 4194304, argc, argv);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("DogeShell 0.1\n");

    for (;;) {
        char command[256];
        memset(command, 0, sizeof(command));
        size_t len = input("> ", command, sizeof(command));
        if (len == 0) continue;
        char *line = trim(command);
        if (line[0]) run_command(line);
    }
}