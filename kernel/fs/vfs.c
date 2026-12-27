#include <dogeio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

int fs_create(char* filename);
int fs_read(char* filename, void* buffer, size_t size);
int fs_delete(char* filename);
int fs_write(char* filename, void* buffer, size_t size);
int fs_mkdir(const char* path);
int fs_chdir(const char* path);
bool fs_exists(char* filename);

uint8_t perm_bit = 0;

exfat_vol boot_drive;

int fs_create(char* filename) {
    if (!filename || filename[0] == '\0') return -1;

    if (startswith(filename, "%")) {
        if ((perm_bit == 0) || (perm_bit == 1)) {
            sprintf("\033[91m[vfs] create: permission denied (no creating %% files)\033[0m\n");
            return -2;
        }
    }

    int result = exfat.create(&boot_drive, filename);
    if (result == 0) {
        return 0;
    } else if (result == -2) {
        sprintf("\033[91m[vfs] create: file already exists: %s\n\033[0m", filename);
        return -1;
    } else if (result == -1) {
        sprintf("\033[93m[vfs] create: invalid filename: %s\n\033[0m", filename);
        return -1;
    } else {
        sprintf("\033[91m[vfs] create: failed with code %d\n\033[0m", result);
        return -64;
    }
}

int fs_read(char* filename, void* buffer, size_t size) {
    if (!filename || !buffer) return -1;

    if (startswith(filename, "%")) {
        if (perm_bit == 0) {
            sprintf("\033[91m[vfs] read: permission denied (no reading %% files)\033[0m\n");
            return -2;
        }
    }

    int result = exfat.read(&boot_drive, filename, buffer, size);
    if (result < 0) {
        sprintf("\033[91m[vfs] read: failed to read: %s\n\033[0m", filename);
        return -1;
    }
    return result;
}

int fs_write(char* filename, void* buffer, size_t size) {
    if (!filename || !buffer) return -1;

    if (startswith(filename, "%")) {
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

    return exfat.append(&boot_drive, filename, trim_buf, n);
}

int fs_delete(char* filename) {
    if (!filename || filename[0] == '\0') return -1;

    if (startswith(filename, "%")) {
        sprintf("\033[91m[fs] delete: permission denied\033[0m\n");
        return -1;
    }

    int result = exfat.delete(&boot_drive, filename);
    if (result < 0) {
        return -1;
    }
    return 0;
}

int fs_mkdir(const char* path) {
    if (!path || path[0] == '\0') return -1;

    if (startswith(path, "%")) {
        if ((perm_bit == 0) || (perm_bit == 1)) {
            sprintf("\033[91m[vfs] mkdir: permission denied (no creating %% dirs)\033[0m\n");
            return -2;
        }
    }

    int result = exfat.mkdir(&boot_drive, path);
    if (result == 0) {
        return 0;
    } else if (result == -2) {
        sprintf("\033[91m[vfs] mkdir: directory already exists: %s\n\033[0m", path);
        return -1;
    } else if (result == -1) {
        sprintf("\033[93m[vfs] mkdir: invalid directory path: %s\n\033[0m", path);
        return -1;
    } else {
        sprintf("\033[91m[vfs] mkdir: failed with code %d\n\033[0m", result);
        return -64;
    }
}

int fs_chdir(const char* path) {
    if (!path || path[0] == '\0') return -1;

    if (startswith(path, "%")) {
        if (perm_bit == 0) {
            sprintf("\033[91m[vfs] chdir: permission denied (no entering %% dirs)\033[0m\n");
            return -2;
        }
    }

    int result = exfat.chdir(&boot_drive, path);
    if (result < 0) {
        sprintf("\033[91m[vfs] chdir: failed to change directory: %s\n\033[0m", path);
        return -1;
    }
    return 0;
}

bool fs_exists(char* filename) {
    if (!filename || filename[0] == '\0') return false;
    return exfat.exists(&boot_drive, filename) != 0;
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