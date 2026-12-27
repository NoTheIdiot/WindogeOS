#include <stdint.h>
#include <dogeio.h>
#include <io.h>

#define PIT_CH2_DATA 0x42
#define PIT_COMMAND  0x43
#define PCSPK_PORT   0x61
#define PIT_BASE_HZ  1193182

// starts a square wave tone at the given frequency in hz
static void pit_pcspk_play(uint32_t freq) {
    if (freq == 0) return;

    uint32_t div = PIT_BASE_HZ / freq;
    if (div > 0xFFFF) div = 0xFFFF;
    if (div < 1) div = 1;

    // configure pit channel 2 for lobyte/hibyte square wave mode
    outb(PIT_COMMAND, 0xB6);
    outb(PIT_CH2_DATA, (uint8_t)(div & 0xFF));
    outb(PIT_CH2_DATA, (uint8_t)((div >> 8) & 0xFF));

    // connect pit channel 2 output to the speaker
    uint8_t tmp = inb(PCSPK_PORT);
    if ((tmp & 0x03) != 0x03) {
        outb(PCSPK_PORT, tmp | 0x03);
    }
}

// disconnects the speaker without changing other bits on port 0x61
static void pit_pcspk_stop(void) {
    uint8_t tmp = inb(PCSPK_PORT) & 0xFC;
    outb(PCSPK_PORT, tmp);
}

// plays a tone for a set duration using apic sleep_ms
static void pit_pcspk_beep(uint32_t freq, uint32_t ms) {
    pit_pcspk_play(freq);
    sleep_ms(ms);
    pit_pcspk_stop();
}

// initializes and returns the pc speaker driver instance
const pcspk_driver_t pcspk = {
    .play = pit_pcspk_play,
    .stop = pit_pcspk_stop,
    .beep = pit_pcspk_beep,
};
