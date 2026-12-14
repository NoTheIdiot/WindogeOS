#include "../../dogec/dogeio.h"
#include "../../dogec/string.h"

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *end = s;
    while (*end) end++;
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) {
        *--end = '\0';
    }
    return s;
}

static int startswith(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s++ != *prefix++) return 0;
    }
    return 1;
}

void _start(void) {
    clear();

    char script[4096];
    fs_read("/data/start_script.rc", script, sizeof(script) - 1);

    char *p = script;
    while (*p) {
        char *line = p;
        while (*p && *p != '\n') p++;
        if (*p == '\n') *p++ = '\0';

        line = trim(line);
        if (*line == '\0' || *line == '#') continue;

        if (startswith(line, "out ")) {
            char *path = trim(line + 4);
            char file_buf[4096];
            fs_read(path, file_buf, sizeof(file_buf) - 1);
            printf("%s\n\n", file_buf);
        } else if (startswith(line, "spawn ")) {
            char *bin = trim(line + 6);
            run(bin, 65536, 0, NULL);
        }
    }

    doge_exit();
}
