#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"

#define HTTP_DEFAULT_TIMEOUT_MS 5000U
#define HTTP_MAX_TIMEOUT_MS     30000U
#define HTTP_BODY_CAP           4096U
#define HTTP_URL_BUF_CAP        512U

static bool is_valid_ipv4_str(const char *text) {
    if (!text || !*text) {
        return false;
    }

    for (size_t octet = 0; octet < 4; octet++) {
        if (*text < '0' || *text > '9') {
            return false;
        }

        unsigned value = 0;
        do {
            unsigned digit = (unsigned)(*text - '0');
            if (value > (255U - digit) / 10U) {
                return false;
            }
            value = value * 10U + digit;
            text++;
        } while (*text >= '0' && *text <= '9');

        if (octet < 3) {
            if (*text != '.') {
                return false;
            }
            text++;
        } else if (*text != '\0') {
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
        if (value > (HTTP_MAX_TIMEOUT_MS - digit) / 10U) {
            return false;
        }
        value = value * 10U + digit;
        text++;
    }

    if (value == 0 || value > HTTP_MAX_TIMEOUT_MS) {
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

static bool build_target_url(const char *raw_arg, char *out_url, size_t out_cap,
                             bool *out_is_https) {
    char cleaned[HTTP_URL_BUF_CAP];
    copy_trimmed(raw_arg, cleaned, sizeof(cleaned));
    if (!cleaned[0] || !out_url || out_cap < 2 || !out_is_https) {
        return false;
    }

    const char *http_scheme  = "http://";
    const char *https_scheme = "https://";
    size_t http_len  = strlen(http_scheme);
    size_t https_len = strlen(https_scheme);

    if (strncmp(cleaned, https_scheme, https_len) == 0) {
        size_t len = strlen(cleaned);
        if (len >= out_cap) {
            return false;
        }
        memcpy(out_url, cleaned, len + 1);
        *out_is_https = true;
        return true;
    }

    if (strncmp(cleaned, http_scheme, http_len) == 0) {
        size_t len = strlen(cleaned);
        if (len >= out_cap) {
            return false;
        }
        memcpy(out_url, cleaned, len + 1);
        *out_is_https = false;
        return true;
    }

    char host_part[256];
    const char *slash = strchr(cleaned, '/');
    size_t host_len = slash ? (size_t)(slash - cleaned) : strlen(cleaned);
    if (host_len == 0 || host_len >= sizeof(host_part)) {
        return false;
    }
    memcpy(host_part, cleaned, host_len);
    host_part[host_len] = '\0';

    char ip_only[64];
    const char *colon = strchr(host_part, ':');
    size_t ip_len = colon ? (size_t)(colon - host_part) : host_len;
    if (ip_len > 0 && ip_len < sizeof(ip_only)) {
        memcpy(ip_only, host_part, ip_len);
        ip_only[ip_len] = '\0';
        (void)is_valid_ipv4_str(ip_only);
    }

    const char *scheme = http_scheme;
    size_t scheme_len = http_len;
    if (colon && strcmp(colon + 1, "443") == 0) {
        scheme = https_scheme;
        scheme_len = https_len;
        *out_is_https = true;
    } else {
        *out_is_https = false;
    }

    const char *suffix = slash ? slash : "/";
    size_t suffix_len = strlen(suffix);
    if (scheme_len + host_len + suffix_len >= out_cap) {
        return false;
    }

    size_t pos = 0;
    memcpy(out_url + pos, scheme, scheme_len);
    pos += scheme_len;
    memcpy(out_url + pos, host_part, host_len);
    pos += host_len;
    memcpy(out_url + pos, suffix, suffix_len);
    pos += suffix_len;
    out_url[pos] = '\0';
    return true;
}

static void print_usage(void) {
    puts("Usage: http <IPv4|URL> [timeout_ms 1-30000]");
}

void _start(int argc, char **argv) {
    uint32_t timeout_ms = HTTP_DEFAULT_TIMEOUT_MS;
    if (argc < 2 || argc > 3 || argv == NULL || !argv[1] || !*argv[1]) {
        print_usage();
        doge_exit();
        return;
    }

    char timeout_arg[32];
    if (argc == 3) {
        copy_trimmed(argv[2], timeout_arg, sizeof(timeout_arg));
        if (!parse_timeout_ms(timeout_arg, &timeout_ms)) {
            printf("http: timeout must be between 1 and %u ms: '%s'\n",
                   (unsigned int)HTTP_MAX_TIMEOUT_MS, timeout_arg);
            print_usage();
            doge_exit();
            return;
        }
    }

    char target_url[HTTP_URL_BUF_CAP];
    bool is_https = false;
    if (!build_target_url(argv[1], target_url, sizeof(target_url), &is_https)) {
        printf("http: invalid target '%s'\n", argv[1]);
        print_usage();
        doge_exit();
        return;
    }

    static char body[HTTP_BODY_CAP];
    int status = -1;
    int bytes = is_https
        ? https_get_link(target_url, body, sizeof(body), timeout_ms, &status)
        : http_get_link(target_url, body, sizeof(body), timeout_ms, &status);
    if (bytes < 0) {
        printf("%s: request failed for '%s'\n",
               is_https ? "https" : "http", target_url);
        doge_exit();
        return;
    }

    if (status > 0) {
        printf("%s %d (%d bytes)\n",
               is_https ? "HTTPS" : "HTTP", status, bytes);
    } else {
        printf("Received %d bytes\n", bytes);
    }

    if (bytes > 0) {
        print_str(body);
        if (body[bytes - 1] != '\n') {
            printf("\n");
        }
    }

    doge_exit();
}