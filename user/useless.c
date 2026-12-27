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
        } else if (strcmp(new, "read") == 0) {
            char buf[4096];
            int ret = fs.read("shiba", buf, 4096);
            printf("%s, read: %d\n", buf, ret);
        } else if (strcmp(new, "write") == 0) {
            int ret = fs.write("shiba", "This is another one\n", 22);
            printf("ret: %d", ret);
        }
        
        else if (strcmp(new, "run-useless") == 0) {
            root_proc(PROC_RUN, "programs/useless_again.elf", 32768, 0, NULL);
        }
        
        else {
            printf("unknown command\n");
        }
    }

    root_proc(PROC_EXIT);
    while (1);
}
