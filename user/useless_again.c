#include "../library/dogeio.h"
#include "../library/root.h"

void _start(int argc, char** argv) {
    printf("wow such doge very WindogeOS\n");
    if (argc > 0 && argv != NULL) {
        printf("%s\n", argv[1]);
    }
    proccess.exit();
    while (1);
}