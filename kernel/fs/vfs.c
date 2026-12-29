#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

extern int dogefs_readdir(mount_t *mnt, const char *path, uint32_t *cursor, file_entry *out_entry);
extern int64_t dogefs_read_path(mount_t *mnt, const char *path, uint64_t offset, void *buf, uint64_t len);
extern int64_t dogefs_write_path(mount_t *mnt, const char *path, uint64_t offset, const void *buf, uint64_t len);

int fs_create(char* filename);
int fs_read(char* filename, void* buffer, size_t size);
int fs_delete(char* filename);
int fs_write(char* filename, void* buffer, size_t size);
int fs_mkdir(const char* path);
int fs_chdir(const char* path);
bool fs_exists(char* filename);

uint8_t perm_bit = 0;

mount_t boot_drive;

static char cwd[256] = "/";

static bool safe_copy(char* dst, size_t dst_sz, const char* src) {
    if (!dst || dst_sz == 0 || !src) return false;
    size_t len = strlen(src);
    if (len >= dst_sz) return false;
    memcpy(dst, src, len + 1);
    return true;
}

static bool safe_append(char* dst, size_t dst_sz, const char* src) {
    if (!dst || dst_sz == 0 || !src) return false;
    size_t cur_len = strlen(dst);
    size_t add_len = strlen(src);
    if (cur_len + add_len >= dst_sz) return false;
    memcpy(dst + cur_len, src, add_len + 1);
    return true;
}

static bool normalize_path(const char* input, char* out, size_t out_sz) {
    char combined[512];
    if (!input || input[0] == '\0' || !out || out_sz < 2) {
        if (out && out_sz > 0) out[0] = '\0';
        return false;
    }

    if (input[0] == '/') {
        if (!safe_copy(combined, sizeof(combined), input)) return false;
    } else if (strcmp(cwd, "/") == 0) {
        if (!safe_copy(combined, sizeof(combined), "/")) return false;
        if (!safe_append(combined, sizeof(combined), input)) return false;
    } else {
        if (!safe_copy(combined, sizeof(combined), cwd)) return false;
        if (!safe_append(combined, sizeof(combined), "/")) return false;
        if (!safe_append(combined, sizeof(combined), input)) return false;
    }

    char* parts[64];
    int depth = 0;

    char tmp[512];
    if (!safe_copy(tmp, sizeof(tmp), combined)) return false;

    char* tok = strtok(tmp, "/");
    while (tok != NULL) {
        if (strcmp(tok, ".") == 0 || tok[0] == '\0') {
            // Skip current directory or empty segments
        } else if (strcmp(tok, "..") == 0) {
            if (depth > 0) depth--;
        } else if (depth < 64) {
            parts[depth++] = tok;
        }
        tok = strtok(NULL, "/");
    }

    out[0] = '\0';
    for (int i = 0; i < depth; i++) {
        if (!safe_append(out, out_sz, "/")) return false;
        if (!safe_append(out, out_sz, parts[i])) return false;
    }
    if (out[0] == '\0') {
        out[0] = '/';
        out[1] = '\0';
    }
    return true;
}

static bool has_protected_segment(const char* norm_path) {
    const char* p = norm_path;
    while (*p) {
        if (*p == '/') {
            p++;
            continue;
        }
        if (*p == '%') return true;
        const char* next_slash = strchr(p, '/');
        if (!next_slash) break;
        p = next_slash + 1;
    }
    return false;
}

int fs_create(char* filename) {
    if (!filename || filename[0] == '\0') return -1;

    char norm[256];
    if (!normalize_path(filename, norm, sizeof(norm))) {
        sprintf("\033[93m[vfs] create: invalid filename: %s\n\033[0m", filename);
        return -1;
    }

    if (startswith(filename, "%") || has_protected_segment(norm)) {
        if ((perm_bit == 0) || (perm_bit == 1)) {
            sprintf("\033[91m[vfs] create: permission denied (no creating %% files)\033[0m\n");
            return -2;
        }
    }

    uint8_t probe;
    if (dogefs_read_path(&boot_drive, norm, 0, &probe, 0) == 0) {
        sprintf("\033[91m[vfs] create: file already exists: %s\n\033[0m", filename);
        return -1;
    }

    int64_t result = dogefs_write_path(&boot_drive, norm, 0, "", 0);
    if (result == 0) {
        return 0;
    }

    sprintf("\033[93m[vfs] create: invalid filename: %s\n\033[0m", filename);
    return -1;
}

int fs_read(char* filename, void* buffer, size_t size) {
    if (!filename || !buffer) return -1;

    char norm[256];
    if (!normalize_path(filename, norm, sizeof(norm))) {
        sprintf("\033[91m[vfs] read: failed to read: %s\n\033[0m", filename);
        return -1;
    }

    if (startswith(filename, "%") || has_protected_segment(norm)) {
        if (perm_bit == 0) {
            sprintf("\033[91m[vfs] read: permission denied (no reading %% files)\033[0m\n");
            return -2;
        }
    }

    int64_t bytes_read = dogefs_read_path(&boot_drive, norm, 0, buffer, (uint64_t)size);
    if (bytes_read < 0) {
        sprintf("\033[91m[vfs] read: failed to read: %s\n\033[0m", filename);
        return -1;
    }
    return (int)bytes_read;
}

int fs_write(char* filename, void* buffer, size_t size) {
    if (!filename || !buffer) return -1;

    char norm[256];
    if (!normalize_path(filename, norm, sizeof(norm))) return -1;

    if (startswith(filename, "%") || has_protected_segment(norm)) {
        if (perm_bit == 0) {
            sprintf("\033[91m[vfs] write: permission denied (no writing %% files)\033[0m\n");
            return -2;
        }
    }

    if (size == 0) return 0;

    static uint8_t trim_buf[4096];
    size_t n = (size < sizeof(trim_buf)) ? size : sizeof(trim_buf);
    memcpy(trim_buf, buffer, n);
    while (n > 0 && trim_buf[n - 1] == '\0') {
        n--;
    }
    if (n == 0) return 0;

    uint64_t offset = 0;
    uint8_t scan_buf[256];
    while (1) {
        int64_t chunk = dogefs_read_path(&boot_drive, norm, offset, scan_buf, sizeof(scan_buf));
        if (chunk < 0) {
            offset = 0;
            break;
        }
        offset += (uint64_t)chunk;
        if ((uint64_t)chunk < sizeof(scan_buf)) break;
    }

    int64_t written = dogefs_write_path(&boot_drive, norm, offset, trim_buf, (uint64_t)n);
    return (written < 0) ? -1 : (int)written;
}

int fs_delete(char* filename) {
    if (!filename || filename[0] == '\0') return -1;

    char norm[256];
    if (!normalize_path(filename, norm, sizeof(norm))) return -1;

    if (startswith(filename, "%") || has_protected_segment(norm)) {
        sprintf("\033[91m[fs] delete: permission denied\033[0m\n");
        return -1;
    }

    int result = dogefs.unlink(&boot_drive, norm);
    if (result < 0) {
        return -1;
    }
    return 0;
}

int fs_mkdir(const char* path) {
    if (!path || path[0] == '\0') return -1;

    char norm[256];
    if (!normalize_path(path, norm, sizeof(norm))) {
        sprintf("\033[93m[vfs] mkdir: invalid directory path: %s\n\033[0m", path);
        return -1;
    }

    if (startswith(path, "%") || has_protected_segment(norm)) {
        if ((perm_bit == 0) || (perm_bit == 1)) {
            sprintf("\033[91m[vfs] mkdir: permission denied (no creating %% dirs)\033[0m\n");
            return -2;
        }
    }

    uint32_t cursor = 0;
    file_entry dummy;
    if (dogefs_readdir(&boot_drive, norm, &cursor, &dummy) >= 0) {
        sprintf("\033[91m[vfs] mkdir: directory already exists: %s\n\033[0m", path);
        return -1;
    }

    int result = dogefs.mkdir(&boot_drive, norm);
    if (result == 0) {
        return 0;
    }

    sprintf("\033[93m[vfs] mkdir: invalid directory path: %s\n\033[0m", path);
    return -1;
}

int fs_chdir(const char* path) {
    if (!path || path[0] == '\0') return -1;

    char norm[256];
    if (!normalize_path(path, norm, sizeof(norm))) {
        sprintf("\033[91m[vfs] chdir: failed to change directory: %s\n\033[0m", path);
        return -1;
    }

    if (startswith(path, "%") || has_protected_segment(norm)) {
        if (perm_bit == 0) {
            sprintf("\033[91m[vfs] chdir: permission denied (no entering %% dirs)\033[0m\n");
            return -2;
        }
    }

    uint32_t cursor = 0;
    file_entry dummy;
    if (dogefs_readdir(&boot_drive, norm, &cursor, &dummy) < 0) {
        sprintf("\033[91m[vfs] chdir: failed to change directory: %s\n\033[0m", path);
        return -1;
    }

    if (!safe_copy(cwd, sizeof(cwd), norm)) return -1;
    return 0;
}

bool fs_exists(char* filename) {
    if (!filename || filename[0] == '\0') return false;

    char norm[256];
    if (!normalize_path(filename, norm, sizeof(norm))) return false;

    uint8_t probe;
    if (dogefs_read_path(&boot_drive, norm, 0, &probe, 0) == 0) {
        return true;
    }

    uint32_t cursor = 0;
    file_entry dummy;
    return dogefs_readdir(&boot_drive, norm, &cursor, &dummy) >= 0;
}

const vfs_vtable fs = {
    .create = fs_create,
    .read   = fs_read,
    .write  = fs_write,
    .delete = fs_delete,
    .mkdir  = fs_mkdir,
    .chdir  = fs_chdir,
    .exists = fs_exists,
};
