#include "../../dogec/dogeio.h"

void _start(void) {
    clear();
    run("/system/dogeshell", 65536, 0, NULL);

    doge_exit();
}