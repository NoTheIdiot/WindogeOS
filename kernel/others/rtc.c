#include <stdint.h>
#include <dogeio.h>
#include <bool.h>
#include <io.h>

#define CMOS_ADDR 0x70
#define CMOS_DATA 0x71

static rtc_driver_t rtc;

static int is_updating(void) {
    outb(rtc.addr_port, 0x0A);
    return (inb(rtc.data_port) & 0x80);
}

static uint8_t read_cmos(uint8_t reg) {
    outb(rtc.addr_port, reg);
    return inb(rtc.data_port);
}

static inline uint8_t bcd_to_bin(uint8_t bcd) {
    return ((bcd / 16) * 10) + (bcd & 0x0F);
}

static uint8_t calculate_weekday(int year, int month, int day) {
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) {
        year -= 1;
    }
    return (uint8_t)((year + year / 4 - year / 100 + year / 400 + t[month - 1] + day) % 7);
}

static void cmos_get_time(rtc_t *time) {
    rtc_t last;

    while (is_updating());
    time->second  = read_cmos(0x00);
    time->minutes = read_cmos(0x02);
    time->hour    = read_cmos(0x04);
    time->day     = read_cmos(0x07);
    time->month   = read_cmos(0x08);
    time->year    = read_cmos(0x09);

    do {
        last = *time;
        while (is_updating());
        time->second  = read_cmos(0x00);
        time->minutes = read_cmos(0x02);
        time->hour    = read_cmos(0x04);
        time->day     = read_cmos(0x07);
        time->month   = read_cmos(0x08);
        time->year    = read_cmos(0x09);
    } while ((last.second  != time->second)  || (last.minutes != time->minutes) ||
             (last.hour    != time->hour)    || (last.day     != time->day)     ||
             (last.month   != time->month)   || (last.year    != time->year));

    uint8_t reg_b = read_cmos(0x0B);

    if (!(reg_b & 0x04)) {
        time->second  = bcd_to_bin(time->second);
        time->minutes = bcd_to_bin(time->minutes);
        time->hour    = bcd_to_bin(time->hour & 0x7F) | (time->hour & 0x80);
        time->day     = bcd_to_bin(time->day);
        time->month   = bcd_to_bin(time->month);
        time->year    = bcd_to_bin(time->year);
    }

    if (!(reg_b & 0x02) && (time->hour & 0x80)) {
        time->hour = ((time->hour & 0x7F) + 12) % 24;
    }

    time->year += 2000;
    time->weekday = calculate_weekday(time->year, time->month, time->day);
}

static const char *cmos_get_weekday_name(uint8_t weekday) {
    static const char *days[] = {
        "Sunday", "Monday", "Tuesday", "Wednesday",
        "Thursday", "Friday", "Saturday"
    };
    return (weekday < 7) ? days[weekday] : "Unknown";
}

static const char *cmos_get_month_name(uint8_t month) {
    static const char *months[] = {
        "Invalid", "January", "February", "March", "April",
        "May", "June", "July", "August", "September",
        "October", "November", "December"
    };
    return (month >= 1 && month <= 12) ? months[month] : "Unknown";
}

static char *append_str(char *dst, const char *src) {
    while (*src) {
        *dst++ = *src++;
    }
    return dst;
}

static char *append_2d(char *dst, uint8_t val) {
    *dst++ = '0' + (val / 10);
    *dst++ = '0' + (val % 10);
    return dst;
}

static void cmos_date_to_str(const rtc_t *time, char *buf) {
    char *p = buf;

    p = append_str(p, cmos_get_weekday_name(time->weekday));
    p = append_str(p, ", ");
    p = append_str(p, cmos_get_month_name(time->month));
    *p++ = ' ';
    p = append_2d(p, time->day);
    p = append_str(p, ", ");
    p = append_2d(p, (uint8_t)(time->year / 100));
    p = append_2d(p, (uint8_t)(time->year % 100));

    *p = '\0';
}

static void cmos_time_to_str(const rtc_t *time, char *buf) {
    char *p = buf;

    p = append_2d(p, time->hour);
    *p++ = ':';
    p = append_2d(p, time->minutes);
    *p++ = ':';
    p = append_2d(p, time->second);

    *p = '\0';
}

static void cmos_to_str(const rtc_t *time, char *buf) {
    cmos_date_to_str(time, buf);

    char *p = buf;
    while (*p) {
        p++;
    }
    *p++ = ' ';

    cmos_time_to_str(time, p);
}

rtc_driver_t *rtc_cmos_init(void) {
    rtc.addr_port        = CMOS_ADDR;
    rtc.data_port        = CMOS_DATA;
    rtc.get_time         = cmos_get_time;
    rtc.get_weekday_name = cmos_get_weekday_name;
    rtc.get_month_name   = cmos_get_month_name;
    rtc.date_to_str      = cmos_date_to_str;
    rtc.time_to_str      = cmos_time_to_str;
    rtc.to_str           = cmos_to_str;
    return &rtc;
}
