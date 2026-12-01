#include "chibicc.h"
#include "../../dogec/stdio.h"
#include "../../dogec/dogeio.h"

#define CC_ALLOC_CHUNK 65536

static char *cc_heap;
static size_t cc_heap_used;
static size_t cc_heap_capacity;

char *cc_alloc_raw(size_t n) {
  if (n > (size_t)-1 - 31)
    return NULL;

  size_t payload = (n + 15) & ~(size_t)15;
  size_t total = payload + 16;
  if (total < 16)
    return NULL;

  if (total > cc_heap_capacity - cc_heap_used) {
    size_t grow = total - (cc_heap_capacity - cc_heap_used);
    if (grow < CC_ALLOC_CHUNK)
      grow = CC_ALLOC_CHUNK;
    if (grow > (size_t)-1 - (CC_ALLOC_CHUNK - 1))
      return NULL;
    grow = (grow + CC_ALLOC_CHUNK - 1) & ~(size_t)(CC_ALLOC_CHUNK - 1);
    if (grow > INT64_MAX)
      return NULL;

    char *block = sbrk((int64_t)grow);
    if (doge_is_err((uint64_t)block))
      return NULL;
    if (!cc_heap) {
      cc_heap = block;
    } else if (block != cc_heap + cc_heap_capacity) {
      return NULL;
    }
    cc_heap_capacity += grow;
  }

  size_t *header = (size_t *)(cc_heap + cc_heap_used);
  header[0] = n;
  header[1] = 0x4343414c4c4f4341ULL;
  cc_heap_used += total;
  return (char *)(header + 2);
}

size_t cc_alloc_size(void *ptr) {
  if (!ptr)
    return 0;
  size_t *header = (size_t *)ptr - 2;
  if (header[1] != 0x4343414c4c4f4341ULL)
    return 0;
  return header[0];
}

void strarray_push(StringArray *arr, char *s) {
  if (!arr->data) {
    arr->data = calloc(8, sizeof(char *));
    arr->capacity = 8;
  }

  if (arr->capacity == arr->len) {
    arr->data = realloc(arr->data, sizeof(char *) * arr->capacity * 2);
    arr->capacity *= 2;
    for (int i = arr->len; i < arr->capacity; i++)
      arr->data[i] = NULL;
  }

  arr->data[arr->len++] = s;
}

// Takes a printf-style format string and returns a formatted string.
char *format(char *fmt, ...) {
  char *buf;
  size_t buflen;
  FILE *out = open_memstream(&buf, &buflen);

  va_list ap;
  va_start(ap, fmt);
  vfprintf(out, fmt, ap);
  va_end(ap);
  fclose(out);
  return buf;
}