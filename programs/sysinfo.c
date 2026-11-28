#include "../dogec/dogeio.h"
#include "../dogec/string.h"

static uint64_t bytes_to_mib(uint64_t bytes) {
    return bytes / (1024ULL * 1024ULL);
}

void _start(void) {
    char cpu[64];
    char now[32];

    memset((void*)cpu, 0, 64);
    memset((void*)now, 0, 32);

    uint64_t usable_ram = 0;
    uint64_t total_ram = get_ram_bytes(&usable_ram);
    uint64_t secs = uptime();

    if (get_cpu_name(cpu, sizeof(cpu)) < 0) {
        cpu[0] = '?';
        cpu[1] = '\0';
    }
    if (get_time_str(now, sizeof(now)) < 0) {
        now[0] = '?';
        now[1] = '\0';
    }

    printlnf("=== Doge Fetch ===");
    printlnf("CPU    : %s", cpu);
    printlnf("RAM    : %llu MiB usable / %llu MiB total",
             (unsigned long long)bytes_to_mib(usable_ram),
             (unsigned long long)bytes_to_mib(total_ram));
    printlnf("Uptime : %llu s", (unsigned long long)secs);
    printlnf("Time   : %s", now);

    exit();
    while (1);
}