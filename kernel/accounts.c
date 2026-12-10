#include <dogeio.h>
#include <string.h>

#define SYSTEM_DIR_PATH "/system"
#define USERS_DB_PATH   "/system/accounts"
#define USERS_DIR_PATH  "/users"

static user_t user_table[MAX_USERS];
static uint8_t current_uid = USER_INVALID;

static int valid_username(const char *username) {
    if (!username || !username[0] ||
        (username[0] == '.' &&
         (username[1] == '\0' ||
          (username[1] == '.' && username[2] == '\0')))) {
        return 0;
    }

    size_t length = 0;
    while (username[length]) {
        unsigned char ch = (unsigned char)username[length];
        if (length >= MAX_USERNAME - 1 || ch < 32 || ch == '/' || ch == '\\') {
            return 0;
        }
        length++;
    }
    return 1;
}

static int ensure_user_home(const char *username) {
    if (!valid_username(username)) {
        printf("\n[dbg] ensure_user_home: invalid username len=%u\n", (unsigned)strlen(username));
        return -1;
    }

    if (!fs_exists(USERS_DIR_PATH) && fs_mkdir(USERS_DIR_PATH) != 0) {
        return -1;
    }

    char path[sizeof(USERS_DIR_PATH) + MAX_USERNAME];
    strcpy(path, USERS_DIR_PATH);
    strcat(path, "/");
    strcat(path, username);
    if (fs_exists(path)) return 0;
    return fs_mkdir(path);
}

static uint64_t hash_password(const char *pw) {
    uint64_t h = 14695981039346656037ULL;
    if (!pw) return h;
    while (*pw) {
        h ^= (uint8_t)(*pw++);
        h *= 1099511628211ULL;
    }
    return h;
}

static bool has_any_admin(void) {
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && user_table[i].is_admin) {
            return true;
        }
    }
    return false;
}

static int save_users_db(void) {
    fs_mkdir(SYSTEM_DIR_PATH);
    fs_create(USERS_DB_PATH);
    int written = fs_write_raw(USERS_DB_PATH, (uint8_t *)user_table, sizeof(user_table));
    if (written < 0) {
        printf("\n[dbg] fs_write_raw failed: %d\n", written);
        return -1;
    }
    return 0;
}

void users_init(void) {
    memset(user_table, 0, sizeof(user_table));
    current_uid = USER_INVALID;

    fs_mkdir(SYSTEM_DIR_PATH);

    int read_bytes = fs_read_raw(USERS_DB_PATH, (uint8_t *)user_table, sizeof(user_table));
    if (read_bytes != (int)sizeof(user_table)) {
        memset(user_table, 0, sizeof(user_table));
        user_table[0].active    = 1;
        user_table[0].uid       = 0;
        user_table[0].is_admin  = 1;
        strcpy(user_table[0].username, "admin");
        user_table[0].pass_hash = hash_password("admin");
        save_users_db();
    }

    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && ensure_user_home(user_table[i].username) != 0) {
            printf("\n[account] failed to create home for '%s'\n",
                   user_table[i].username);
        }
    }
}

int user_login(const char *username, const char *password) {
    if (!username || !password) return -1;

    uint64_t h = hash_password(password);
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && strcmp(user_table[i].username, username) == 0) {
            if (user_table[i].pass_hash == h) {
                current_uid = user_table[i].uid;
                return (int)current_uid;
            }
            return -1;
        }
    }
    return -1;
}

void user_logout(void) {
    current_uid = USER_INVALID;
}

uint8_t user_current_uid(void) {
    return current_uid;
}

uint8_t user_is_admin(void) {
    if (current_uid == USER_INVALID) return 0;
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && user_table[i].uid == current_uid) {
            return user_table[i].is_admin;
        }
    }
    return 0;
}

const char *user_current_name(void) {
    if (current_uid == USER_INVALID) return "guest";
    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && user_table[i].uid == current_uid) {
            return user_table[i].username;
        }
    }
    return "unknown";
}

int user_add(const char *username, const char *password, uint8_t is_admin) {
    if (!valid_username(username) || !password) {
        printf("\n[dbg] user_add: bad args\n");
        return -1;
    }

    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && strcmp(user_table[i].username, username) == 0) {
            printf("\n[dbg] user_add: duplicate user '%s'\n", username);
            return -2;
        }
    }

    for (int i = 0; i < MAX_USERS; i++) {
        if (!user_table[i].active) {
            user_table[i].active    = 1;
            user_table[i].uid       = (uint8_t)i;
            user_table[i].is_admin  = is_admin ? 1 : 0;
            strcpy(user_table[i].username, username);
            user_table[i].pass_hash = hash_password(password);

            int w = save_users_db();
            printf("\n[dbg] user_add: slot=%d save_users_db=%d\n", i, w);
            if (w != 0) {
                memset(&user_table[i], 0, sizeof(user_t));
                return -4;
            }
            if (ensure_user_home(user_table[i].username) != 0) {
                memset(&user_table[i], 0, sizeof(user_t));
                if (save_users_db() != 0) {
                    printf("\n[account] failed to roll back user database\n");
                }
                return -4;
            }
            return i;
        }
    }

    printf("\n[dbg] user_add: table full\n");
    return -3;
}

int user_remove(const char *username) {
    if (!user_is_admin() || !username) return -1;

    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && strcmp(user_table[i].username, username) == 0) {
            if (user_table[i].uid == 0) return -2;
            user_t backup = user_table[i];
            memset(&user_table[i], 0, sizeof(user_t));
            if (save_users_db() != 0) {
                user_table[i] = backup;
                return -4;
            }
            return 0;
        }
    }
    return -3;
}

int user_passwd(const char *username, const char *new_password) {
    if (!username || !new_password) return -1;

    for (int i = 0; i < MAX_USERS; i++) {
        if (user_table[i].active && strcmp(user_table[i].username, username) == 0) {
            if (!user_is_admin() && user_table[i].uid != current_uid) return -1;
            uint64_t old_hash = user_table[i].pass_hash;
            user_table[i].pass_hash = hash_password(new_password);
            if (save_users_db() != 0) {
                user_table[i].pass_hash = old_hash;
                return -4;
            }
            return 0;
        }
    }
    return -2;
}