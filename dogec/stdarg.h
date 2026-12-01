#ifndef DOGEC_STDARG_H
#define DOGEC_STDARG_H

#ifdef __WINDOGE_CC__

#include "stddef.h"
#include "stdint.h"

typedef struct {
  unsigned int gp_offset;
  unsigned int fp_offset;
  void *overflow_arg_area;
  void *reg_save_area;
} __va_elem;

typedef __va_elem va_list[1];
typedef va_list __gnuc_va_list;

static inline void *__va_arg_mem(__va_elem *ap, size_t size, size_t align) {
  uintptr_t p = (uintptr_t)ap->overflow_arg_area;
  if (align > 8)
    p = (p + align - 1) & ~(uintptr_t)(align - 1);
  ap->overflow_arg_area = (void *)(p + ((size + 7) & ~(size_t)7));
  return (void *)p;
}

static inline void *__va_arg_gp(__va_elem *ap, size_t size) {
  if (ap->gp_offset <= 40) {
    void *p = (char *)ap->reg_save_area + ap->gp_offset;
    ap->gp_offset += 8;
    return p;
  }
  return __va_arg_mem(ap, size, 8);
}

static inline void *__va_arg_fp(__va_elem *ap, size_t size) {
  if (ap->fp_offset <= 160) {
    void *p = (char *)ap->reg_save_area + ap->fp_offset;
    ap->fp_offset += 16;
    return p;
  }
  return __va_arg_mem(ap, size, 8);
}

#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type) \
  (*(type *)(__builtin_reg_class(type) == 0 ? __va_arg_gp(ap, sizeof(type)) : \
             __builtin_reg_class(type) == 1 ? __va_arg_fp(ap, sizeof(type)) : \
             __va_arg_mem(ap, sizeof(type), _Alignof(type))))
#define va_end(ap) ((void)0)
#define va_copy(dest, src) ((dest)[0] = (src)[0])

#else

typedef __builtin_va_list va_list;
typedef __builtin_va_list __gnuc_va_list;

#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, type) __builtin_va_arg(ap, type)
#define va_end(ap) __builtin_va_end(ap)
#define va_copy(dest, src) __builtin_va_copy(dest, src)

#endif

#endif
