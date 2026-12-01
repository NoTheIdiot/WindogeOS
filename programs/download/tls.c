#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <dogeio.h>
#include <string.h>

#include "tls.h"
#include "usertrust_ecc.h"

#define TLS_PORT 443
#define TLS_TIMEOUT_MS 30000
#define TLS_IO_CHUNK 4096

static mbedtls_ctr_drbg_context drbg;
static mbedtls_ssl_context ssl;
static mbedtls_ssl_config config;
static mbedtls_x509_crt trust_anchor;
static int initialized;

static int entropy_source(void *context, unsigned char *output, size_t length) {
    (void)context;
    size_t offset = 0;
    while (offset < length) {
        uint64_t value;
        if (rand64(&value) != 0) {
            return -1;
        }
        size_t count = length - offset;
        if (count > sizeof(value)) {
            count = sizeof(value);
        }
        memcpy(output + offset, &value, count);
        offset += count;
    }
    return 0;
}

static int certificate_date_compare(const mbedtls_x509_time *left,
                                    const mbedtls_x509_time *right) {
    if (left->year != right->year) return left->year < right->year ? -1 : 1;
    if (left->mon != right->mon) return left->mon < right->mon ? -1 : 1;
    if (left->day != right->day) return left->day < right->day ? -1 : 1;
    if (left->hour != right->hour) return left->hour < right->hour ? -1 : 1;
    if (left->min != right->min) return left->min < right->min ? -1 : 1;
    if (left->sec != right->sec) return left->sec < right->sec ? -1 : 1;
    return 0;
}

static bool read_current_time(mbedtls_x509_time *current) {
    char date[16];
    char time[16];
    if (get_date_str(date, sizeof(date)) < 0 ||
        get_time_str(time, sizeof(time)) < 0 ||
        date[2] != '/' || date[5] != '/' ||
        time[2] != ':' || time[5] != ':') {
        return false;
    }
    for (size_t i = 0; i < 10; i++) {
        if (i != 2 && i != 5 && (date[i] < '0' || date[i] > '9')) {
            return false;
        }
    }
    for (size_t i = 0; i < 8; i++) {
        if (i != 2 && i != 5 && (time[i] < '0' || time[i] > '9')) {
            return false;
        }
    }

    current->day = (date[0] - '0') * 10 + date[1] - '0';
    current->mon = (date[3] - '0') * 10 + date[4] - '0';
    current->year = (date[6] - '0') * 1000 + (date[7] - '0') * 100 +
                    (date[8] - '0') * 10 + date[9] - '0';
    current->hour = (time[0] - '0') * 10 + time[1] - '0';
    current->min = (time[3] - '0') * 10 + time[4] - '0';
    current->sec = (time[6] - '0') * 10 + time[7] - '0';
    return current->mon >= 1 && current->mon <= 12 &&
           current->day >= 1 && current->day <= 31 &&
           current->hour <= 23 && current->min <= 59 &&
           current->sec <= 60;
}

static int verify_certificate(void *context, mbedtls_x509_crt *certificate,
                               int depth, uint32_t *flags) {
    (void)context;
    (void)depth;
    mbedtls_x509_time current;
    if (*flags != 0 || !read_current_time(&current) ||
        certificate_date_compare(&current, &certificate->valid_from) < 0 ||
        certificate_date_compare(&current, &certificate->valid_to) > 0) {
        *flags |= MBEDTLS_X509_BADCERT_OTHER;
    }
    return 0;
}

static int network_send(void *context, const unsigned char *buffer,
                        size_t length) {
    (void)context;
    size_t offset = 0;
    while (offset < length) {
        size_t count = length - offset;
        if (count > TLS_IO_CHUNK) {
            count = TLS_IO_CHUNK;
        }
        int sent = tcp_send(buffer + offset, (uint16_t)count);
        if (sent <= 0) {
            return -1;
        }
        offset += (size_t)sent;
    }
    return (int)offset;
}

static int network_receive(void *context, unsigned char *buffer,
                           size_t length) {
    (void)context;
    if (length > TLS_IO_CHUNK) {
        length = TLS_IO_CHUNK;
    }
    int received = tcp_recv(buffer, (uint16_t)length, TLS_TIMEOUT_MS);
    return received < 0 ? -1 : received;
}

static void release_tls(void) {
    if (!initialized) {
        return;
    }
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&config);
    mbedtls_x509_crt_free(&trust_anchor);
    mbedtls_ctr_drbg_free(&drbg);
    initialized = 0;
}

int tls_connect(const char *hostname) {
    uint8_t address[4];
    if (!hostname || dns_resolve_ipv4(hostname, address, TLS_TIMEOUT_MS) != 0) {
        return -1;
    }
    if (tcp_connect(address, TLS_PORT, TLS_TIMEOUT_MS) != 0) {
        return -1;
    }

    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&config);
    mbedtls_x509_crt_init(&trust_anchor);
    initialized = 1;

    int result = mbedtls_ctr_drbg_seed(&drbg, entropy_source, NULL, NULL, 0);
    if (result == 0) {
        result = mbedtls_x509_crt_parse_der(
            &trust_anchor, usertrust_ecc_der, usertrust_ecc_der_len);
    }
    if (result == 0) {
        result = mbedtls_ssl_config_defaults(
            &config, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
            MBEDTLS_SSL_PRESET_DEFAULT);
    }
    if (result == 0) {
        mbedtls_ssl_conf_authmode(&config, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&config, &trust_anchor, NULL);
        mbedtls_ssl_conf_rng(&config, mbedtls_ctr_drbg_random, &drbg);
        mbedtls_ssl_conf_verify(&config, verify_certificate, NULL);
        mbedtls_ssl_conf_min_version(&config, MBEDTLS_SSL_MAJOR_VERSION_3,
                                     MBEDTLS_SSL_MINOR_VERSION_3);
        mbedtls_ssl_conf_max_version(&config, MBEDTLS_SSL_MAJOR_VERSION_3,
                                     MBEDTLS_SSL_MINOR_VERSION_3);
        result = mbedtls_ssl_setup(&ssl, &config);
    }
    if (result == 0) {
        result = mbedtls_ssl_set_hostname(&ssl, hostname);
    }
    if (result == 0) {
        mbedtls_ssl_set_bio(&ssl, NULL, network_send, network_receive, NULL);
        result = mbedtls_ssl_handshake(&ssl);
    }
    if (result != 0) {
        release_tls();
        tcp_close();
        return result;
    }
    return 0;
}

int tls_write(const void *buffer, size_t length) {
    if (!initialized || (!buffer && length != 0)) {
        return -1;
    }
    size_t offset = 0;
    while (offset < length) {
        int written = mbedtls_ssl_write(&ssl,
            (const unsigned char *)buffer + offset, length - offset);
        if (written <= 0) {
            return written;
        }
        offset += (size_t)written;
    }
    return (int)offset;
}

int tls_read(void *buffer, size_t capacity) {
    if (!initialized || !buffer || capacity == 0) {
        return -1;
    }
    return mbedtls_ssl_read(&ssl, buffer, capacity);
}

void tls_close(void) {
    if (initialized) {
        mbedtls_ssl_close_notify(&ssl);
        release_tls();
    }
    tcp_close();
}
