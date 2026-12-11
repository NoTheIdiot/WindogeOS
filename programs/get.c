#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"

#define HTTPS_DEFAULT_TIMEOUT_MS 5000U
#define HTTPS_MAX_TIMEOUT_MS     30000U
#define HTTPS_BODY_CAP           4096U
#define HTTPS_URL_BUF_CAP        1024U

static bool starts_with_ci(const char *str, const char *prefix) {
    if (!str || !prefix) {
        return false;
    }
    while (*prefix) {
        char a = *str++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) {
            return false;
        }
    }
    return true;
}

static bool parse_timeout_ms(const char *text, uint32_t *out_ms) {
    if (!text || !out_ms || *text == '\0') {
        return false;
    }

    uint32_t value = 0;
    while (*text) {
        if (*text < '0' || *text > '9') {
            return false;
        }
        uint32_t digit = (uint32_t)(*text - '0');
        if (value > (HTTPS_MAX_TIMEOUT_MS - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        text++;
    }

    if (value == 0 || value > HTTPS_MAX_TIMEOUT_MS) {
        return false;
    }
    *out_ms = value;
    return true;
}

static void copy_trimmed(const char *src, char *dst, size_t dst_cap) {
    if (!src || !dst || dst_cap == 0) {
        if (dst && dst_cap > 0) dst[0] = '\0';
        return;
    }

    while (*src == ' ' || *src == '\t' || *src == '\r' || *src == '\n') {
        src++;
    }

    size_t len = strlen(src);
    while (len > 0 && (src[len - 1] == ' ' || src[len - 1] == '\t' ||
                       src[len - 1] == '\r' || src[len - 1] == '\n')) {
        len--;
    }

    if (len >= dst_cap) {
        len = dst_cap - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static bool build_https_url(const char *raw_arg, char *out_url, size_t out_cap) {
    char cleaned[HTTPS_URL_BUF_CAP];
    copy_trimmed(raw_arg, cleaned, sizeof(cleaned));
    if (!cleaned[0] || !out_url || out_cap < 2) {
        return false;
    }

    const char *https_scheme = "https://";
    const char *http_scheme  = "http://";
    size_t https_len = strlen(https_scheme);

    if (starts_with_ci(cleaned, http_scheme)) {
        return false;
    }

    if (starts_with_ci(cleaned, https_scheme)) {
        const char *rest = cleaned + https_len;
        if (!*rest || *rest == '/') {
            return false;
        }
        size_t rest_len = strlen(rest);
        if (https_len + rest_len >= out_cap) {
            return false;
        }
        memcpy(out_url, https_scheme, https_len);
        memcpy(out_url + https_len, rest, rest_len + 1);
        return true;
    }

    const char *slash = strchr(cleaned, '/');
    size_t host_len = slash ? (size_t)(slash - cleaned) : strlen(cleaned);
    if (host_len == 0) {
        return false;
    }

    const char *suffix = slash ? slash : "/";
    size_t suffix_len = strlen(suffix);
    if (https_len + host_len + suffix_len >= out_cap) {
        return false;
    }

    size_t pos = 0;
    memcpy(out_url + pos, https_scheme, https_len);
    pos += https_len;
    memcpy(out_url + pos, cleaned, host_len);
    pos += host_len;
    memcpy(out_url + pos, suffix, suffix_len);
    pos += suffix_len;
    out_url[pos] = '\0';
    return true;
}

static void print_usage(void) {
    puts("Usage: https <IPv4|URL> [timeout_ms 1-30000]");
}

void _start(int argc, char **argv) {
    if (argc < 2 || argc > 3 || argv == NULL || !argv[1] || !*argv[1]) {
        print_usage();
        doge_exit();
        return;
    }

    uint32_t timeout_ms = HTTPS_DEFAULT_TIMEOUT_MS;
    if (argc == 3) {
        char timeout_arg[32];
        copy_trimmed(argv[2], timeout_arg, sizeof(timeout_arg));
        if (!parse_timeout_ms(timeout_arg, &timeout_ms)) {
            printf("https: timeout must be between 1 and %u ms: '%s'\n",
                   (unsigned int)HTTPS_MAX_TIMEOUT_MS, timeout_arg);
            print_usage();
            doge_exit();
            return;
        }
    }

    static char target_url[HTTPS_URL_BUF_CAP];
    if (!build_https_url(argv[1], target_url, sizeof(target_url))) {
        printf("https: invalid or non-HTTPS target '%s'\n", argv[1]);
        print_usage();
        doge_exit();
        return;
    }

    static char body[HTTPS_BODY_CAP];
    int status = -1;
    int bytes = https_get_link(target_url, body, sizeof(body), timeout_ms, &status);
    if (bytes < 0) {
        printf("https: request failed for '%s'\n", target_url);
        doge_exit();
        return;
    }

    size_t safe_len = (size_t)bytes;
    if (safe_len >= sizeof(body)) {
        safe_len = sizeof(body) - 1;
    }
    body[safe_len] = '\0';

    if (status > 0) {
        printf("HTTPS %d (%zu bytes)\n", status, safe_len);
    } else {
        printf("Received %zu bytes\n", safe_len);
    }

    if (safe_len > 0) {
        print_str(body);
        if (body[safe_len - 1] != '\n') {
            printf("\n");
        }
    }

    doge_exit();
}