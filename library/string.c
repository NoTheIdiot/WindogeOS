#include "string.h"
#include <stddef.h>
#include <bool.h>
#include <stdint.h>

#ifdef memcpy
#   undef memcpy
#endif
void *memcpy(void *restrict dest, const void *restrict src, size_t n) {
    uint8_t *pdest = dest;
    const uint8_t *psrc = src;

    for (size_t i = 0; i < n; i++) {
        pdest[i] = psrc[i];
    }

    return dest;
}

#ifdef memset
#   undef memset
#endif
void *memset(void *s, int c, size_t n) {
    uint8_t *p = s;

    for (size_t i = 0; i < n; i++) {
        p[i] = (uint8_t)c;
    }

    return s;
}

#ifdef memmove
#   undef memmove
#endif
void *memmove(void *dest, const void *src, size_t n) {
    uint8_t *pdest = dest;
    const uint8_t *psrc = src;

    if ((uintptr_t)src > (uintptr_t)dest) {
        for (size_t i = 0; i < n; i++) {
            pdest[i] = psrc[i];
        }
    } else if ((uintptr_t)src < (uintptr_t)dest) {
        for (size_t i = n; i-- > 0; ) {
            pdest[i] = psrc[i];
        }
    }

    return dest;
}

void memzero(void *ptr, size_t size) {
    volatile uint8_t *p = (volatile uint8_t *)ptr;
    while (size--) {
        *p++ = 0;
    }
}

#ifdef memcmp
#   undef memcmp
#endif
int memcmp(const void *s1, const void *s2, size_t n) {
    const uint8_t *p1 = s1;
    const uint8_t *p2 = s2;

    for (size_t i = 0; i < n; i++) {
        if (p1[i] != p2[i]) {
            return p1[i] < p2[i] ? -1 : 1;
        }
    }

    return 0;
}

size_t strlen(const char *str) {
    size_t n = 0;
    while (str[n] != '\0') {
        n++;
    }
    return n;
}

char *strcat(char *dest, const char *src) {
    char *dp = dest;
    while (*dp != '\0') {
        dp++;
    }
    while (*src != '\0') {
        *dp++ = *src++;
    }
    *dp = '\0';
    return dest;
}

char *strchr(const char *s, int c) {
    while (*s != (char)c) {
        if (!*s++) {
            return NULL;
        }
    }
    return (char *)s;
}

char *strrchr(const char *str, int c) {
    if (!str) return NULL;
    const char *last = NULL;
    unsigned char target = (unsigned char)c;

    while (*str != '\0') {
        if ((unsigned char)*str == target) {
            last = str;
        }
        str++;
    }

    if (target == '\0') {
        return (char *)str;
    }

    return (char *)last;
}

int strcmp(const char *a, const char *b) {
    size_t pos = 0;
    while (a[pos] != '\0' && b[pos] != '\0') {
        if ((uint8_t)a[pos] != (uint8_t)b[pos]) {
            return (uint8_t)a[pos] < (uint8_t)b[pos] ? -1 : 1;
        }
        pos++;
    }

    if (a[pos] == b[pos]) {
        return 0;
    }
    return (uint8_t)a[pos] < (uint8_t)b[pos] ? -1 : 1;
}

int strncmp(const char *s1, const char *s2, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t c1 = (uint8_t)s1[i];
        uint8_t c2 = (uint8_t)s2[i];
        if (c1 != c2) {
            return c1 < c2 ? -1 : 1;
        }
        if (c1 == '\0') {
            return 0;
        }
    }
    return 0;
}

char *strcpy(char *dest, const char *src) {
    size_t pos = 0;
    while (1) {
        dest[pos] = src[pos];
        if (dest[pos] == '\0') {
            break;
        }
        pos++;
    }
    return dest;
}

char *strncpy(char *dest, const char *src, size_t n) {
    size_t pos = 0;
    bool pad = false;

    while (pos < n) {
        if (!pad) {
            dest[pos] = src[pos];
            if (dest[pos] == '\0') {
                pad = true;
            }
        } else {
            dest[pos] = '\0';
        }
        pos++;
    }

    return dest;
}

char *strstr(const char *haystack, const char *needle) {
    if (!*needle) {
        return (char *)haystack;
    }

    size_t needle_len = strlen(needle);
    char *hpos = (char *)haystack;

    while (*hpos && strlen(hpos) >= needle_len) {
        char *a = hpos;
        const char *b = needle;
        while (*a && *b && *a == *b) {
            a++;
            b++;
        }

        if (*b == '\0') {
            return hpos;
        }

        hpos++;
    }

    return NULL;
}

char *strpbrk(const char *haystack, const char *needle) {
    for (const char *c1 = haystack; *c1 != '\0'; ++c1) {
        for (const char *c2 = needle; *c2 != '\0'; ++c2) {
            if (*c1 == *c2) {
                return (char *)c1;
            }
        }
    }
    return NULL;
}

static char *tok = NULL;

char *strtok(char *str, const char *delim) {
    char *start = (str != NULL) ? str : tok;
    if (start == NULL) {
        return NULL;
    }

    // Skip leading delimiters
    while (*start != '\0' && strchr(delim, *start) != NULL) {
        start++;
    }
    if (*start == '\0') {
        tok = NULL;
        return NULL;
    }

    char *end = strpbrk(start, delim);
    if (end) {
        *end = '\0';
        tok = end + 1;
    } else {
        tok = NULL;
    }
    return start;
}

int ipow(int base, int exp) {
    if (exp < 0) {
        return 0;
    }
    int result = 1;
    for (int i = 0; i < exp; i++) {
        result *= base;
    }
    return result;
}

bool startswith(const char *str, const char *prefix) {
    if (!str || !prefix) {
        return false;
    }
    while (*prefix != '\0') {
        if (*str++ != *prefix++) {
            return false;
        }
    }
    return true;
}
