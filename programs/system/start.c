#include "../../dogec/dogeio.h"

void _start(void) {
    clear();
    char buf[4096];
    fs_read("/data/start_message.txt", buf, 4096);
    printf("%s\n\n", buf);
    run("/system/dogeshell", 65536, 0, NULL);

    doge_exit();
}