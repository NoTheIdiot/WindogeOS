#include <dogeio.h>
#include <stdio.h>
#include <string.h>

#include "tls.h"

#define MAX_REPOSITORY_PART 100
#define MAX_BRANCH_LENGTH 180
#define HTTP_LINE_SIZE 512
#define COPY_BUFFER_SIZE 2048

static unsigned char copy_buffer[COPY_BUFFER_SIZE];

static bool valid_component(const char *text, size_t length) {
    if (length == 0 || length > MAX_REPOSITORY_PART) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        char ch = text[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
              ch == '.')) {
            return false;
        }
    }
    return text[0] != '.' && text[length - 1] != '.';
}

static bool parse_repository(const char *text, char *owner, char *repo) {
    const char *separator = strchr(text, '/');
    if (!separator || strchr(separator + 1, '/')) {
        return false;
    }
    size_t owner_length = (size_t)(separator - text);
    size_t repo_length = strlen(separator + 1);
    if (repo_length > 4 &&
        strcmp(separator + repo_length - 3, ".git") == 0) {
        repo_length -= 4;
    }
    if (!valid_component(text, owner_length) ||
        !valid_component(separator + 1, repo_length)) {
        return false;
    }
    memcpy(owner, text, owner_length);
    owner[owner_length] = '\0';
    memcpy(repo, separator + 1, repo_length);
    repo[repo_length] = '\0';
    return true;
}

static bool valid_branch(const char *branch) {
    size_t length = strlen(branch);
    if (length == 0 || length > MAX_BRANCH_LENGTH ||
        branch[0] == '/' || branch[length - 1] == '/' ||
        strstr(branch, "..") || strstr(branch, "//")) {
        return false;
    }
    for (size_t i = 0; i < length; i++) {
        char ch = branch[i];
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' ||
              ch == '.' || ch == '/')) {
            return false;
        }
    }
    return true;
}

static bool read_line(char *line, size_t capacity) {
    size_t length = 0;
    while (length + 1 < capacity) {
        char ch;
        int received = tls_read(&ch, 1);
        if (received != 1) {
            return false;
        }
        if (ch == '\n') {
            if (length > 0 && line[length - 1] == '\r') {
                length--;
            }
            line[length] = '\0';
            return true;
        }
        line[length++] = ch;
    }
    return false;
}

static bool parse_content_length(const char *value, uint64_t *length) {
    if (*value == '\0') {
        return false;
    }
    uint64_t result = 0;
    while (*value >= '0' && *value <= '9') {
        unsigned digit = (unsigned)(*value++ - '0');
        if (result > (UINT64_MAX - digit) / 10) {
            return false;
        }
        result = result * 10 + digit;
    }
    if (*value != '\0') {
        return false;
    }
    *length = result;
    return true;
}

static bool read_response_headers(uint64_t *content_length) {
    char line[HTTP_LINE_SIZE];
    if (!read_line(line, sizeof(line)) ||
        strncmp(line, "HTTP/1.", 7) != 0 ||
        line[8] != '2' || line[9] != '0' || line[10] != '0') {
        return false;
    }

    bool found_length = false;
    while (read_line(line, sizeof(line))) {
        if (line[0] == '\0') {
            return found_length;
        }
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            const char *value = line + 15;
            while (*value == ' ' || *value == '\t') {
                value++;
            }
            if (!parse_content_length(value, content_length)) {
                return false;
            }
            found_length = true;
        } else if (strncasecmp(line, "Transfer-Encoding:", 18) == 0) {
            return false;
        }
    }
    return false;
}

static bool send_request(const char *owner, const char *repo,
                         const char *branch) {
    char request[768];
    int length = snprintf(request, sizeof(request),
        "GET /%s/%s/zip/refs/heads/%s HTTP/1.0\r\n"
        "Host: codeload.github.com\r\n"
        "User-Agent: WindogeOS-download/1.0\r\n"
        "Accept: application/zip\r\n"
        "Accept-Encoding: identity\r\n"
        "Connection: close\r\n\r\n",
        owner, repo, branch);
    if (length < 0 || (size_t)length >= sizeof(request)) {
        return false;
    }
    return tls_write(request, (size_t)length) == length;
}

static bool download_body(const char *output, uint64_t length) {
    uint64_t remaining = length;
    while (remaining > 0) {
        size_t chunk = remaining > sizeof(copy_buffer)
            ? sizeof(copy_buffer) : (size_t)remaining;
        size_t received = 0;
        while (received < chunk) {
            int count = tls_read(copy_buffer + received, chunk - received);
            if (count <= 0) {
                return false;
            }
            received += (size_t)count;
        }
        if (fs_append_raw(output, copy_buffer, chunk) != (int64_t)chunk) {
            return false;
        }
        remaining -= chunk;
    }
    return true;
}

static void usage(void) {
    puts("Usage: download <owner/repository> [branch] [output.zip]");
    puts("Saves the GitHub ZIP archive; it does not extract files.");
}

void _start(int argc, char **argv) {
    char owner[MAX_REPOSITORY_PART + 1];
    char repo[MAX_REPOSITORY_PART + 1];
    char output[FILENAME_MAX];
    const char *branch = argc >= 3 ? argv[2] : "main";

    if (argc < 2 || argc > 4 ||
        !parse_repository(argv[1], owner, repo) ||
        !valid_branch(branch)) {
        usage();
        doge_exit();
        return;
    }

    if (argc == 4) {
        if (strlen(argv[3]) >= sizeof(output)) {
            puts("download: output path is too long");
            doge_exit();
            return;
        }
        strcpy(output, argv[3]);
    } else {
        int length = snprintf(output, sizeof(output), "%s.zip", repo);
        if (length < 0 || (size_t)length >= sizeof(output)) {
            puts("download: invalid output path");
            doge_exit();
            return;
        }
    }

    if (fs_exists(output)) {
        printf("download: %s already exists\n", output);
        doge_exit();
        return;
    }
    if (tls_connect("codeload.github.com") != 0) {
        puts("download: TLS connection failed");
        doge_exit();
        return;
    }
    if (!send_request(owner, repo, branch)) {
        puts("download: failed to send request");
        tls_close();
        doge_exit();
        return;
    }

    uint64_t content_length = 0;
    if (!read_response_headers(&content_length)) {
        puts("download: invalid or unsuccessful HTTP response");
        tls_close();
        doge_exit();
        return;
    }
    if (fs_create(output) != 0) {
        printf("download: cannot create %s\n", output);
        tls_close();
        doge_exit();
        return;
    }

    bool success = download_body(output, content_length);
    tls_close();
    if (!success) {
        fs_delete(output);
        puts("download: transfer failed; incomplete archive removed");
    } else {
        printf("Downloaded %llu bytes to %s\n",
               (unsigned long long)content_length, output);
    }
    doge_exit();
}
