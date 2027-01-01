#include "../../library/dogeio.h"
#include "../../library/string.h"

#define INIT_SCRIPT_PATH "/system/init.script"
#define DEFAULT_SCRIPT \
    "# WindogeOS 0.5: 2027 Init Script\n" \
    "print Welcome to WindogeOS v0.5 Beta 2\n" \
    "print Yay welcome to 2027!1!, though i rewrote the whole thing since well\n"\
    "print everything just broke, for now this is a test shell to poke around, so\n"\
    "print most things are still incomplete (including http and https)\n"\
    "start /system/dogeshell.elf\n"

static char *trim_line(char *line) {
    while (*line == ' ' || *line == '\t' || *line == '\r' || *line == '\n') {
        line++;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t' ||
                       line[len - 1] == '\r' || line[len - 1] == '\n')) {
        line[--len] = '\0';
    }
    return line;
}

static void run_line(char *raw) {
    char *line = trim_line(raw);

    if (line[0] == '\0' || line[0] == '#') {
        return;
    }

    if (strncmp(line, "print ", 5) == 0) {
        printf("%s\n", line + 6);
    } else if (strncmp(line, "wait ", 5) == 0) {
        uint64_t ms = 0;
        char *p = trim_line(line + 5);
        while (*p >= '0' && *p <= '9') {
            ms = ms * 10 + (uint64_t)(*p - '0');
            p++;
        }
        if (ms > 0) wait(ms);
    } else if (strncmp(line, "start ", 6) == 0) {
        char *path = trim_line(line + 6);
        if (path[0] != '\0') {
            proccess.start(path, 32768, 0, NULL);
        }
    } else {
        proccess.start(line, 32768, 0, NULL);
    }
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    char buf[2048];
    memset(buf, 0, sizeof(buf));

    int bytes_read = fs.read(INIT_SCRIPT_PATH, buf, sizeof(buf) - 1);

    if (bytes_read <= 0) {
        size_t def_len = strlen(DEFAULT_SCRIPT);
        if (def_len >= sizeof(buf)) def_len = sizeof(buf) - 1;

        memcpy(buf, DEFAULT_SCRIPT, def_len);
        buf[def_len] = '\0';

        fs.create(INIT_SCRIPT_PATH);
        fs.write(INIT_SCRIPT_PATH, buf, def_len);
        bytes_read = (int)def_len;
    } else {
        buf[bytes_read] = '\0';
    }

    int start = 0;
    for (int i = 0; i <= bytes_read; i++) {
        if (buf[i] == '\n' || buf[i] == '\0') {
            buf[i] = '\0';
            run_line(buf + start);
            start = i + 1;
        }
    }

    return 0;
}
