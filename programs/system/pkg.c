#include "../../dogec/dogeio.h"
#include "../../dogec/stdio.h"
#include "../../dogec/string.h"

#define MAX_PACKAGE_ENTRIES 256
#define PACKAGE_BUFFER_SIZE 4096

static fs_t package_entries[MAX_PACKAGE_ENTRIES];

static int load_packages(void) {
    return fs_list("/programs", package_entries, MAX_PACKAGE_ENTRIES);
}

static int package_name_length(const fs_t *entry) {
    static const char suffix[] = ".pkg";
    size_t name_length = strlen(entry->name);
    size_t suffix_length = sizeof(suffix) - 1;
    if (entry->is_dir || name_length <= suffix_length ||
        strcmp(entry->name + name_length - suffix_length, suffix) != 0) {
        return 0;
    }
    return (int)(name_length - suffix_length);
}

static int package_is_available(const char *name) {
    int count = load_packages();
    if (count < 0) return -1;

    size_t requested_length = strlen(name);
    for (int i = 0; i < count; i++) {
        int available_length = package_name_length(&package_entries[i]);
        if (available_length == (int)requested_length &&
            strncmp(package_entries[i].name, name, requested_length) == 0) {
            return 1;
        }
    }
    return 0;
}

static void package_path(char *path, size_t capacity, const char *directory,
                         const char *name, const char *suffix) {
    snprintf(path, capacity, "%s/%s%s", directory, name, suffix);
}

static int list_packages(void) {
    int count = load_packages();
    if (count < 0) {
        puts("pkg: could not read /programs");
        return 1;
    }

    puts("Available packages:");
    int listed = 0;
    for (int i = 0; i < count; i++) {
        int name_length = package_name_length(&package_entries[i]);
        if (name_length == 0) continue;

        char name[256];
        memcpy(name, package_entries[i].name, (size_t)name_length);
        name[name_length] = '\0';
        printf("  %s\n", name);
        listed++;
    }
    if (listed == 0) puts("  (none)");
    return 0;
}

static int install_package(const char *name) {
    int available = package_is_available(name);
    if (available < 0) {
        puts("pkg: could not read /programs");
        return 1;
    }
    if (!available) {
        printf("pkg: package '%s' is not available\n", name);
        return 1;
    }

    char source[256];
    char destination[256];
    package_path(source, sizeof(source), "/programs", name, ".pkg");
    package_path(destination, sizeof(destination), "/programs", name, "");

    int64_t size = fs_size(source);
    if (size <= 0) {
        printf("pkg: package payload is missing or empty: %s\n", source);
        return 1;
    }
    if (fs_exists(destination)) {
        printf("pkg: %s is already installed\n", name);
        return 1;
    }
    if (fs_create(destination) != 0) {
        printf("pkg: cannot create %s\n", destination);
        return 1;
    }

    static uint8_t buffer[PACKAGE_BUFFER_SIZE];
    int64_t offset = 0;
    while (offset < size) {
        uint64_t remaining = (uint64_t)(size - offset);
        uint16_t chunk_size = (uint16_t)(
            remaining < sizeof(buffer) ? remaining : sizeof(buffer));
        int64_t bytes_read = fs_read_raw_at(
            source, buffer, (uint64_t)offset, chunk_size);
        if (bytes_read <= 0 || bytes_read > chunk_size) {
            if (fs_delete(destination) != 0) {
                printf("pkg: failed to remove incomplete %s\n", destination);
            }
            printf("pkg: failed reading %s at offset %llu\n", source,
                   (unsigned long long)offset);
            return 1;
        }

        int64_t bytes_written = fs_append_raw(
            destination, buffer, (uint64_t)bytes_read);
        if (bytes_written != bytes_read) {
            if (fs_delete(destination) != 0) {
                printf("pkg: failed to remove incomplete %s\n", destination);
            }
            printf("pkg: failed writing %s\n", destination);
            return 1;
        }
        offset += bytes_read;
    }

    printf("Installed %s\n", name);
    return 0;
}

static int remove_package(const char *name) {
    int available = package_is_available(name);
    if (available < 0) {
        puts("pkg: could not read /programs");
        return 1;
    }
    if (!available) {
        printf("pkg: package '%s' is not available\n", name);
        return 1;
    }

    char path[256];
    package_path(path, sizeof(path), "/programs", name, "");
    if (!fs_exists(path)) {
        printf("pkg: %s is not installed\n", name);
        return 1;
    }
    if (fs_delete(path) != 0) {
        printf("pkg: could not remove %s\n", name);
        return 1;
    }
    printf("Removed %s\n", name);
    return 0;
}

void _start(int argc, char **argv) {
    if (argc < 2 || !argv || !argv[1] ||
        strcmp(argv[1], "list") == 0) {
        list_packages();
        doge_exit();
    }
    if (argc == 3 && strcmp(argv[1], "install") == 0) {
        install_package(argv[2]);
        doge_exit();
    }
    if (argc == 3 && strcmp(argv[1], "remove") == 0) {
        remove_package(argv[2]);
        doge_exit();
    }

    puts("Usage: pkg [list | install <name> | remove <name>]");
    doge_exit();
}
