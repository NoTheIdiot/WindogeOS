#include "../../library/dogeio.h"

void _start(void) {
    printf("Welcome to WindogeOS\n");
    proccess.start("/programs/useless.elf", 32768, 0, NULL);
    proccess.exit();
}