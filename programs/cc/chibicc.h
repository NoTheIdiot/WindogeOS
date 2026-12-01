#ifndef CHIBICC_H
#define CHIBICC_H

#define _POSIX_C_SOURCE 200809L
#include "../../dogec/stdint.h"
#include "../../dogec/stddef.h"
#include "../../dogec/bool.h"
#include "../../dogec/string.h"

#include <stdarg.h>
#if defined(__has_include)
#if __has_include("../dogec/stdio.h")
#include "../dogec/stdio.h"
#elif __has_include("../../dogec/stdio.h")
#include "../../dogec/stdio.h"
#endif
#endif
static inline int cc_isdigit(int c) {
  return (unsigned char)c >= '0' && (unsigned char)c <= '9';
}

static inline int cc_isxdigit(int c) {
  unsigned char uc = (unsigned char)c;
  return (uc >= '0' && uc <= '9') ||
         (uc >= 'a' && uc <= 'f') ||
         (uc >= 'A' && uc <= 'F');
}

static inline int cc_isalpha(int c) {
  unsigned char uc = (unsigned char)c;
  return (uc >= 'a' && uc <= 'z') || (uc >= 'A' && uc <= 'Z');
}

static inline int cc_isalnum(int c) {
  return cc_isalpha(c) || cc_isdigit(c);
}

static inline int cc_isspace(int c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static inline int cc_ispunct(int c) {
  unsigned char uc = (unsigned char)c;
  return uc > 0x20 && uc < 0x7f && !cc_isalnum(c);
}

#ifndef isdigit
#define isdigit(c) cc_isdigit(c)
#endif
#ifndef isxdigit
#define isxdigit(c) cc_isxdigit(c)
#endif
#ifndef isalnum
#define isalnum(c) cc_isalnum(c)
#endif
#ifndef isspace
#define isspace(c) cc_isspace(c)
#endif
#ifndef ispunct
#define ispunct(c) cc_ispunct(c)
#endif

static inline uint64_t cc_strtoul(const char *nptr, char **endptr, int base) {
  const char *p = nptr ? nptr : "";
  while (cc_isspace(*p))
    p++;

  if (base == 0) {
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') && cc_isxdigit(p[2])) {
      base = 16;
      p += 2;
    } else if (p[0] == '0') {
      base = 8;
      p += 1;
    } else {
      base = 10;
    }
  } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
    p += 2;
  }

  uint64_t acc = 0;
  bool any = false;
  while (*p) {
    int d = -1;
    unsigned char uc = (unsigned char)*p;
    if (uc >= '0' && uc <= '9')
      d = uc - '0';
    else if (uc >= 'a' && uc <= 'z')
      d = uc - 'a' + 10;
    else if (uc >= 'A' && uc <= 'Z')
      d = uc - 'A' + 10;

    if (d < 0 || d >= base)
      break;
    acc = acc * (uint64_t)base + (uint64_t)d;
    any = true;
    p++;
  }

  if (endptr)
    *endptr = (char *)(any ? p : (nptr ? nptr : p));
  return acc;
}

static inline long double cc_strtold(const char *nptr, char **endptr) {
  const char *p = nptr ? nptr : "";
  while (cc_isspace(*p))
    p++;

  const char *start = p;
  int sign = 1;
  if (*p == '+' || *p == '-') {
    if (*p == '-')
      sign = -1;
    p++;
  }

  long double val = 0.0L;
  bool seen = false;
  while (cc_isdigit(*p)) {
    val = val * 10.0L + (long double)(*p - '0');
    seen = true;
    p++;
  }

  if (*p == '.') {
    p++;
    long double scale = 0.1L;
    while (cc_isdigit(*p)) {
      val += (long double)(*p - '0') * scale;
      scale *= 0.1L;
      seen = true;
      p++;
    }
  }

  if (seen && (*p == 'e' || *p == 'E')) {
    const char *exp_start = p;
    p++;
    int exp_sign = 1;
    if (*p == '+' || *p == '-') {
      if (*p == '-')
        exp_sign = -1;
      p++;
    }
    if (cc_isdigit(*p)) {
      int exp_val = 0;
      while (cc_isdigit(*p)) {
        exp_val = exp_val * 10 + (*p - '0');
        p++;
      }
      long double factor = 1.0L;
      long double base10 = 10.0L;
      int e = exp_val;
      while (e > 0) {
        if (e & 1)
          factor *= base10;
        base10 *= base10;
        e >>= 1;
      }
      if (exp_sign < 0)
        val /= factor;
      else
        val *= factor;
    } else {
      p = exp_start;
    }
  }

  if (endptr)
    *endptr = (char *)(seen ? p : start);
  return sign < 0 ? -val : val;
}

#ifndef strtoul
#define strtoul(s, e, b) cc_strtoul((s), (e), (b))
#endif
#ifndef strtold
#define strtold(s, e) cc_strtold((s), (e))
#endif

#define MAX(x, y) ((x) < (y) ? (y) : (x))
#define MIN(x, y) ((x) < (y) ? (x) : (y))

#ifndef CC_FORMAT_BUF_SIZE
#define CC_FORMAT_BUF_SIZE 64
#endif

char *cc_alloc_raw(size_t n);
size_t cc_alloc_size(void *ptr);

#ifndef calloc
static inline void *cc_calloc(size_t nmemb, size_t size) {
  if (size && nmemb > (size_t)-1 / size)
    return NULL;
  size_t total = nmemb * size;
  void *p = cc_alloc_raw(total);
  if (p)
    memset(p, 0, total);
  return p;
}
#define calloc(nmemb, size) cc_calloc((nmemb), (size))
#endif

#ifndef realloc
static inline void *cc_realloc(void *ptr, size_t size) {
  void *p = cc_alloc_raw(size);
  if (!p)
    return NULL;
  if (ptr)
    memcpy(p, ptr, MIN(cc_alloc_size(ptr), size));
  return p;
}
#define realloc(ptr, size) cc_realloc((ptr), (size))
#endif

#ifndef strndup
static inline char *cc_strndup(const char *s, size_t n) {
  if (!s)
    return NULL;
  size_t len = strnlen(s, n);
  char *buf = cc_alloc_raw(len + 1);
  if (!buf)
    return NULL;
  memcpy(buf, s, len);
  buf[len] = '\0';
  return buf;
}
#define strndup(s, n) cc_strndup((s), (n))
#endif

#ifndef strdup
static inline char *cc_strdup(const char *s) {
  if (!s)
    return NULL;
  return cc_strndup(s, strlen(s));
}
#define strdup(s) cc_strdup((s))
#endif

typedef struct {
  FILE fp;
  char **buf;
  size_t *size;
  char *mem;
  size_t cap;
  size_t pos;
} _cc_memstream_t;

static _cc_memstream_t _cc_ms;

static inline char *cc_memstream_grow(char *old, size_t old_size,
                                      size_t new_capacity) {
  char *grown = cc_alloc_raw(new_capacity);
  if (!grown)
    return NULL;
  if (old_size)
    memcpy(grown, old, old_size);
  return grown;
}

static inline FILE *open_memstream(char **ptr, size_t *sizeloc) {
  if (!ptr || !sizeloc)
    return NULL;
  _cc_ms.cap = CC_FORMAT_BUF_SIZE;
  _cc_ms.mem = cc_alloc_raw(_cc_ms.cap);
  if (!_cc_ms.mem)
    return NULL;
  _cc_ms.mem[0] = '\0';
  _cc_ms.pos = 0;
  _cc_ms.buf = ptr;
  _cc_ms.size = sizeloc;
  *ptr = _cc_ms.mem;
  *sizeloc = 0;

  memset(&_cc_ms.fp, 0, sizeof(FILE));
  _cc_ms.fp.in_use = true;
  _cc_ms.fp.can_write = true;
  _cc_ms.fp.kind = _STDIO_STREAM_MEM;
  _cc_ms.fp.mem = _cc_ms.mem;
  _cc_ms.fp.mem_buf = ptr;
  _cc_ms.fp.mem_size = sizeloc;
  _cc_ms.fp.mem_capacity = _cc_ms.cap;
  _cc_ms.fp.mem_position = 0;
  _cc_ms.fp.mem_grow = cc_memstream_grow;
  return &_cc_ms.fp;
}

#ifndef __GNUC__
# define __attribute__(x)
#endif

typedef struct Type Type;
typedef struct Node Node;
typedef struct Member Member;
typedef struct Relocation Relocation;
typedef struct Hideset Hideset;

//
// strings.c
//

typedef struct {
  char **data;
  int capacity;
  int len;
} StringArray;

void strarray_push(StringArray *arr, char *s);
char *format(char *fmt, ...) __attribute__((format(printf, 1, 2)));

//
// tokenize.c
//

#ifndef assert
#define assert(expr) ((void)((expr) ? 0 : (error("assert failed: %s:%d", __FILE__, __LINE__), 0)))
#endif

// Token
typedef enum {
  TK_IDENT,   // Identifiers
  TK_PUNCT,   // Punctuators
  TK_KEYWORD, // Keywords
  TK_STR,     // String literals
  TK_NUM,     // Numeric literals
  TK_PP_NUM,  // Preprocessing numbers
  TK_EOF,     // End-of-file markers
} TokenKind;

typedef struct {
  char *name;
  int file_no;
  char *contents;

  // For #line directive
  char *display_name;
  int line_delta;
} File;

// Token type
typedef struct Token Token;
struct Token {
  TokenKind kind;   // Token kind
  Token *next;      // Next token
  int64_t val;      // If kind is TK_NUM, its value
  long double fval; // If kind is TK_NUM, its value
  char *loc;        // Token location
  int len;          // Token length
  Type *ty;         // Used if TK_NUM or TK_STR
  char *str;        // String literal contents including terminating '\0'

  File *file;       // Source location
  char *filename;   // Filename
  int line_no;      // Line number
  int line_delta;   // Line number
  bool at_bol;      // True if this token is at beginning of line
  bool has_space;   // True if this token follows a space character
  Hideset *hideset; // For macro expansion
  Token *origin;    // If this is expanded from a macro, the original token
};

_Noreturn void error(char *fmt, ...) __attribute__((format(printf, 1, 2)));
_Noreturn void error_at(char *loc, char *fmt, ...) __attribute__((format(printf, 2, 3)));
_Noreturn void error_tok(Token *tok, char *fmt, ...) __attribute__((format(printf, 2, 3)));
void warn_tok(Token *tok, char *fmt, ...) __attribute__((format(printf, 2, 3)));
bool equal(Token *tok, char *op);
Token *skip(Token *tok, char *op);
bool consume(Token **rest, Token *tok, char *str);
void convert_pp_tokens(Token *tok);
File **get_input_files(void);
File *new_file(char *name, int file_no, char *contents);
Token *tokenize_string_literal(Token *tok, Type *basety);
Token *tokenize(File *file);
Token *tokenize_file(char *filename);

#define unreachable() \
  error("internal error at %s:%d", __FILE__, __LINE__)

//
// preprocess.c
//

char *search_include_paths(char *filename);
void init_macros(void);
void define_macro(char *name, char *buf);
void undef_macro(char *name);
Token *preprocess(Token *tok);

//
// parse.c
//

// Variable or function
typedef struct Obj Obj;
struct Obj {
  Obj *next;
  char *name;    // Variable name
  char *asm_reg;
  Type *ty;      // Type
  Token *tok;    // representative token
  bool is_local; // local or global/function
  int align;     // alignment

  // Local variable
  int offset;

  // Global variable or function
  bool is_function;
  bool is_definition;
  bool is_static;

  // Global variable
  bool is_tentative;
  bool is_tls;
  char *init_data;
  Relocation *rel;

  // Function
  bool is_inline;
  Obj *params;
  Node *body;
  Obj *locals;
  Obj *va_area;
  Obj *alloca_bottom;
  int stack_size;

  // Static inline function
  bool is_live;
  bool is_root;
  StringArray refs;
};

// Global variable can be initialized either by a constant expression
// or a pointer to another global variable. This struct represents the
// latter.
typedef struct Relocation Relocation;
struct Relocation {
  Relocation *next;
  int offset;
  char **label;
  long addend;
};

// AST node
typedef enum {
  ND_NULL_EXPR, // Do nothing
  ND_ADD,       // +
  ND_SUB,       // -
  ND_MUL,       // *
  ND_DIV,       // /
  ND_NEG,       // unary -
  ND_MOD,       // %
  ND_BITAND,    // &
  ND_BITOR,     // |
  ND_BITXOR,    // ^
  ND_SHL,       // <<
  ND_SHR,       // >>
  ND_EQ,        // ==
  ND_NE,        // !=
  ND_LT,        // <
  ND_LE,        // <=
  ND_ASSIGN,    // =
  ND_COND,      // ?:
  ND_COMMA,     // ,
  ND_MEMBER,    // . (struct member access)
  ND_ADDR,      // unary &
  ND_DEREF,     // unary *
  ND_VA_START,  // __builtin_va_start
  ND_NOT,       // !
  ND_BITNOT,    // ~
  ND_LOGAND,    // &&
  ND_LOGOR,     // ||
  ND_RETURN,    // "return"
  ND_IF,        // "if"
  ND_FOR,       // "for" or "while"
  ND_DO,        // "do"
  ND_SWITCH,    // "switch"
  ND_CASE,      // "case"
  ND_BLOCK,     // { ... }
  ND_GOTO,      // "goto"
  ND_GOTO_EXPR, // "goto" labels-as-values
  ND_LABEL,     // Labeled statement
  ND_LABEL_VAL, // [GNU] Labels-as-values
  ND_FUNCALL,   // Function call
  ND_EXPR_STMT, // Expression statement
  ND_STMT_EXPR, // Statement expression
  ND_VAR,       // Variable
  ND_VLA_PTR,   // VLA designator
  ND_NUM,       // Integer
  ND_CAST,      // Type cast
  ND_MEMZERO,   // Zero-clear a stack variable
  ND_ASM,       // "asm"
  ND_CAS,       // Atomic compare-and-swap
  ND_EXCH,      // Atomic exchange
} NodeKind;

// AST node type
typedef struct InlineAsmOperand InlineAsmOperand;
struct Node {
  NodeKind kind; // Node kind
  Node *next;    // Next node
  Type *ty;      // Type, e.g. int or pointer to int
  Token *tok;    // Representative token

  Node *lhs;     // Left-hand side
  Node *rhs;     // Right-hand side

  // "if" or "for" statement
  Node *cond;
  Node *then;
  Node *els;
  Node *init;
  Node *inc;

  // "break" and "continue" labels
  char *brk_label;
  char *cont_label;

  // Block or statement expression
  Node *body;

  // Struct member access
  Member *member;

  // Function call
  Type *func_ty;
  Node *args;
  bool pass_by_stack;
  Obj *ret_buffer;

  // Goto or labeled statement, or labels-as-values
  char *label;
  char *unique_label;
  Node *goto_next;

  // Switch
  Node *case_next;
  Node *default_case;

  // Case
  long begin;
  long end;

  // "asm" string literal
  char *asm_str;
  InlineAsmOperand *asm_outputs;
  InlineAsmOperand *asm_inputs;

  // Atomic compare-and-swap
  Node *cas_addr;
  Node *cas_old;
  Node *cas_new;

  // Atomic op= operators
  Obj *atomic_addr;
  Node *atomic_expr;

  // Variable
  Obj *var;

  // Numeric literal
  int64_t val;
  long double fval;
};

struct InlineAsmOperand {
  InlineAsmOperand *next;
  char *constraint;
  Node *expr;
};

Node *new_cast(Node *expr, Type *ty);
int64_t const_expr(Token **rest, Token *tok);
Obj *parse(Token *tok);

//
// type.c
//

typedef enum {
  TY_VOID,
  TY_BOOL,
  TY_CHAR,
  TY_SHORT,
  TY_INT,
  TY_LONG,
  TY_FLOAT,
  TY_DOUBLE,
  TY_LDOUBLE,
  TY_ENUM,
  TY_PTR,
  TY_FUNC,
  TY_ARRAY,
  TY_VLA, // variable-length array
  TY_STRUCT,
  TY_UNION,
} TypeKind;

struct Type {
  TypeKind kind;
  int size;           // sizeof() value
  int align;          // alignment
  bool is_unsigned;   // unsigned or signed
  bool is_atomic;     // true if _Atomic
  Type *origin;       // for type compatibility check

  // Pointer-to or array-of type. We intentionally use the same member
  // to represent pointer/array duality in C.
  //
  // In many contexts in which a pointer is expected, we examine this
  // member instead of "kind" member to determine whether a type is a
  // pointer or not. That means in many contexts "array of T" is
  // naturally handled as if it were "pointer to T", as required by
  // the C spec.
  Type *base;

  // Declaration
  Token *name;
  Token *name_pos;

  // Array
  int array_len;

  // Variable-length array
  Node *vla_len; // # of elements
  Obj *vla_size; // sizeof() value

  // Struct
  Member *members;
  bool is_flexible;
  bool is_packed;

  // Function type
  Type *return_ty;
  Type *params;
  bool is_variadic;
  Type *next;
};

// Struct member
struct Member {
  Member *next;
  Type *ty;
  Token *tok; // for error message
  Token *name;
  int idx;
  int align;
  int offset;

  // Bitfield
  bool is_bitfield;
  int bit_offset;
  int bit_width;
};

extern Type *ty_void;
extern Type *ty_bool;

extern Type *ty_char;
extern Type *ty_short;
extern Type *ty_int;
extern Type *ty_long;

extern Type *ty_uchar;
extern Type *ty_ushort;
extern Type *ty_uint;
extern Type *ty_ulong;

extern Type *ty_float;
extern Type *ty_double;
extern Type *ty_ldouble;

bool is_integer(Type *ty);
bool is_flonum(Type *ty);
bool is_numeric(Type *ty);
bool is_compatible(Type *t1, Type *t2);
Type *copy_type(Type *ty);
Type *pointer_to(Type *base);
Type *func_type(Type *return_ty);
Type *array_of(Type *base, int size);
Type *vla_of(Type *base, Node *expr);
Type *enum_type(void);
Type *struct_type(void);
void add_type(Node *node);

//
// codegen.c
//

int align_to(int n, int align);

//
// unicode.c
//

int encode_utf8(char *buf, uint32_t c);
uint32_t decode_utf8(char **new_pos, char *p);
bool is_ident1(uint32_t c);
bool is_ident2(uint32_t c);
int display_width(char *p, int len);

//
// hashmap.c
//

typedef struct {
  char *key;
  int keylen;
  void *val;
} HashEntry;

typedef struct {
  HashEntry *buckets;
  int capacity;
  int used;
} HashMap;

void *hashmap_get(HashMap *map, char *key);
void *hashmap_get2(HashMap *map, char *key, int keylen);
void hashmap_put(HashMap *map, char *key, void *val);
void hashmap_put2(HashMap *map, char *key, int keylen, void *val);
void hashmap_delete(HashMap *map, char *key);
void hashmap_delete2(HashMap *map, char *key, int keylen);
void hashmap_test(void);
void assemble_and_link(char *assembly, char *output);

//
// main.c
//

bool file_exists(char *path);

extern StringArray include_paths;
extern bool opt_fpic;
extern bool opt_fcommon;
extern char *base_file;

#endif