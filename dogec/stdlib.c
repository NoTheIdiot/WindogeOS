#include "stdlib.h"
#include "limits.h"
#include "string.h"
#include "ctype.h"
#include "dogeio.h"
#include "root.h"

typedef struct __attribute__((aligned(16))) HeapBlock HeapBlock;
struct HeapBlock {
  size_t size;
  HeapBlock *next;
  bool is_free;
};

static HeapBlock *heap_blocks;
static HeapBlock *heap_tail;

static size_t align_heap_size(size_t size) {
  if (size > (size_t)-1 - 15)
    return 0;
  return (size + 15) & ~(size_t)15;
}

static HeapBlock *add_heap_chunk(size_t size) {
  size_t needed = sizeof(HeapBlock) + size;
  if (needed < size || needed > (size_t)-1 - 4095)
    return NULL;

  size_t chunk_size = needed > 65536 ? needed : 65536;
  chunk_size = (chunk_size + 4095) & ~(size_t)4095;
  if (chunk_size > (size_t)INT64_MAX)
    return NULL;

  HeapBlock *block = (HeapBlock *)sbrk((int64_t)chunk_size);
  if (!block)
    return NULL;

  block->size = chunk_size - sizeof(HeapBlock);
  block->next = NULL;
  block->is_free = true;
  if (heap_tail)
    heap_tail->next = block;
  else
    heap_blocks = block;
  heap_tail = block;
  return block;
}

void *malloc(size_t size) {
  if (!size)
    size = 1;
  size = align_heap_size(size);
  if (!size)
    return NULL;

  for (;;) {
    for (HeapBlock *block = heap_blocks; block; block = block->next) {
      if (!block->is_free || block->size < size)
        continue;

      size_t remainder = block->size - size;
      if (remainder >= sizeof(HeapBlock) + 16) {
        HeapBlock *split = (HeapBlock *)((char *)(block + 1) + size);
        split->size = remainder - sizeof(HeapBlock);
        split->next = block->next;
        split->is_free = true;
        block->next = split;
        if (heap_tail == block)
          heap_tail = split;
        block->size = size;
      }

      block->is_free = false;
      return block + 1;
    }

    if (!add_heap_chunk(size))
      return NULL;
  }
}

void free(void *ptr) {
  if (!ptr)
    return;

  HeapBlock *block = (HeapBlock *)ptr - 1;
  block->is_free = true;

  for (HeapBlock *cur = heap_blocks; cur && cur->next;) {
    HeapBlock *next = cur->next;
    if (cur->is_free && next->is_free &&
        (char *)(cur + 1) + cur->size == (char *)next) {
      cur->size += sizeof(HeapBlock) + next->size;
      cur->next = next->next;
      if (heap_tail == next)
        heap_tail = cur;
      continue;
    }
    cur = cur->next;
  }
}

void *calloc(size_t nmemb, size_t size) {
  if (nmemb && size > (size_t)-1 / nmemb)
    return NULL;

  size_t total = nmemb * size;
  void *ptr = malloc(total);
  if (ptr)
    memset(ptr, 0, total);
  return ptr;
}

void *realloc(void *ptr, size_t size) {
  if (!ptr)
    return malloc(size);
  if (!size) {
    free(ptr);
    return NULL;
  }

  HeapBlock *block = (HeapBlock *)ptr - 1;
  size_t aligned = align_heap_size(size);
  if (!aligned)
    return NULL;
  if (aligned <= block->size)
    return ptr;

  void *next = malloc(size);
  if (!next)
    return NULL;
  memcpy(next, ptr, block->size);
  free(ptr);
  return next;
}

_Noreturn void exit(int status) {
  syscall_2(DOGE, DOGE_EXIT, (uint64_t)status);
  __builtin_unreachable();
}

_Noreturn void abort(void) {
  exit(134);
}

unsigned long strtoul(const char *nptr, char **endptr, int base) {
  const char *p = nptr;
  while (isspace((unsigned char)*p))
    p++;

  bool negative = false;
  if (*p == '+' || *p == '-') {
    negative = *p == '-';
    p++;
  }

  if (base == 0) {
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
      base = 16;
      p += 2;
    } else {
      base = p[0] == '0' ? 8 : 10;
    }
  } else if (base == 16 && p[0] == '0' &&
             (p[1] == 'x' || p[1] == 'X')) {
    p += 2;
  }

  if (base < 2 || base > 36) {
    if (endptr)
      *endptr = (char *)nptr;
    return 0;
  }

  const char *digits = p;
  unsigned long value = 0;
  for (;;) {
    int digit;
    if (*p >= '0' && *p <= '9')
      digit = *p - '0';
    else if (*p >= 'a' && *p <= 'z')
      digit = *p - 'a' + 10;
    else if (*p >= 'A' && *p <= 'Z')
      digit = *p - 'A' + 10;
    else
      break;

    if (digit >= base)
      break;
    value = value * (unsigned long)base + (unsigned long)digit;
    p++;
  }

  if (endptr)
    *endptr = (char *)(p == digits ? nptr : p);
  if (p == digits)
    return 0;
  return negative ? (unsigned long)-value : value;
}

long strtol(const char *nptr, char **endptr, int base) {
  unsigned long value = strtoul(nptr, endptr, base);
  return (long)value;
}

int abs(int value) {
  return value < 0 ? -value : value;
}

long labs(long value) {
  return value < 0 ? -value : value;
}

static unsigned int rand_seed = 1;

int rand(void) {
  rand_seed = rand_seed * 1103515245U + 12345U;
  return (int)((rand_seed >> 1) & RAND_MAX);
}

void srand(unsigned int seed) {
  rand_seed = seed;
}

div_t div(int numer, int denom) {
  div_t result = { numer / denom, numer % denom };
  return result;
}

ldiv_t ldiv(long numer, long denom) {
  ldiv_t result = { numer / denom, numer % denom };
  return result;
}
