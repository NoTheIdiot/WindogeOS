#include "../library/dogeio.h"
#include "../library/root.h"
#include "../library/string.h"

void clear(void) {
    printf("\033[2J\033[H");
}

void _start(void) {
    char new[64];
    printf("Useless shell\n");

    fs.create("shiba");
    while (1) {
        input("# ", new, 64);

        if (new[0] == '\0') {
            continue;
        } else if (strncmp(new, "print ", 6) == 0) {
            printf("%s\n", new + 6);
        } else if (strcmp(new, "print") == 0) {
            putchar('\n');
        } else if (strcmp(new, "exit") == 0) {
            break;
        } else if (strcmp(new, "clear") == 0) {
            clear();
        } else if (startswith(new, "read")) {
            char buf[4096];
            int ret = fs.read(new + 5, buf, 4096);
            printf("%s, read: %d\n", buf, ret);

        } else if (startswith(new, "write")) {
            int ret = fs.write(new + 6, "This is another one\n", 22);
            printf("ret: %d", ret);
        }

        else if (startswith(new, "create")) {
            fs.create(new + 8);
        }
        
        else if (strcmp(new, "run-useless") == 0) {
            proccess.start("/programs/useless_again.elf", 32768, 0, NULL);
        }
        
        else {
            printf("unknown command\n");
        }
    }

    proccess.exit();
    while (1);
}
