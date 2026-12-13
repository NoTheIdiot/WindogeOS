#include "chibicc.h"

#define ASM_TEXT 0
#define ASM_DATA 1
#define ASM_BSS 2
#define ASM_PAGE_SIZE 4096
#define ASM_BASE 0x400000

typedef struct {
  uint8_t *data;
  size_t len;
  size_t cap;
} AsmBuffer;

typedef struct {
  char *name;
  int section;
  size_t offset;
} AsmSymbol;

typedef struct {
  int section;
  size_t offset;
  int width;
  bool pc_relative;
  char *symbol;
  int64_t addend;
} AsmFixup;

typedef struct {
  AsmBuffer sections[3];
  AsmSymbol *symbols;
  int symbol_count;
  int symbol_capacity;
  AsmFixup *fixups;
  int fixup_count;
  int fixup_capacity;
  int numeric_labels[10];
  int section;
} Assembler;

typedef enum {
  OPERAND_NONE,
  OPERAND_REG,
  OPERAND_IMM,
  OPERAND_MEM,
} OperandKind;

typedef struct {
  OperandKind kind;
  int reg;
  int size;
  bool xmm;
  bool force_rex;
  bool indirect;
  bool rip_relative;
  int base;
  int64_t disp;
  char *symbol;
  int64_t addend;
  int64_t imm;
} AsmOperand;

static void reserve(AsmBuffer *buf, size_t needed) {
  if (needed <= buf->cap)
    return;
  size_t cap = buf->cap ? buf->cap : 256;
  while (cap < needed) {
    if (cap > (size_t)-1 / 2)
      error("assembler: output is too large");
    cap *= 2;
  }
  uint8_t *data = cc_realloc(buf->data, cap);
  if (!data)
    error("assembler: out of memory");
  buf->data = data;
  buf->cap = cap;
}

static void emit8(Assembler *as, uint8_t value) {
  AsmBuffer *buf = &as->sections[as->section];
  if (as->section == ASM_BSS) {
    buf->len++;
    return;
  }
  reserve(buf, buf->len + 1);
  buf->data[buf->len++] = value;
}

static void emit_value(Assembler *as, uint64_t value, int width) {
  for (int i = 0; i < width; i++)
    emit8(as, (uint8_t)(value >> (i * 8)));
}

static void emit_padding(Assembler *as, size_t count) {
  for (size_t i = 0; i < count; i++)
    emit8(as, 0);
}

static void add_symbol(Assembler *as, char *name) {
  for (int i = 0; i < as->symbol_count; i++) {
    if (!strcmp(as->symbols[i].name, name))
      error("assembler: duplicate label: %s", name);
  }

  if (as->symbol_count == as->symbol_capacity) {
    int capacity = as->symbol_capacity ? as->symbol_capacity * 2 : 128;
    AsmSymbol *symbols = cc_realloc(as->symbols, sizeof(AsmSymbol) * capacity);
    if (!symbols)
      error("assembler: out of memory");
    as->symbols = symbols;
    as->symbol_capacity = capacity;
  }

  as->symbols[as->symbol_count++] = (AsmSymbol){
    .name = cc_strdup(name),
    .section = as->section,
    .offset = as->sections[as->section].len,
  };
}

static void add_fixup(Assembler *as, char *symbol, int width, bool pc_relative,
                      int64_t addend) {
  if (as->fixup_count == as->fixup_capacity) {
    int capacity = as->fixup_capacity ? as->fixup_capacity * 2 : 128;
    AsmFixup *fixups = cc_realloc(as->fixups, sizeof(AsmFixup) * capacity);
    if (!fixups)
      error("assembler: out of memory");
    as->fixups = fixups;
    as->fixup_capacity = capacity;
  }

  as->fixups[as->fixup_count++] = (AsmFixup){
    .section = as->section,
    .offset = as->sections[as->section].len,
    .width = width,
    .pc_relative = pc_relative,
    .symbol = cc_strdup(symbol),
    .addend = addend,
  };
  emit_value(as, 0, width);
}

static char *trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  char *end = s + strlen(s);
  while (end > s && isspace((unsigned char)end[-1]))
    *--end = '\0';
  return s;
}

static bool parse_integer(char *text, int64_t *value) {
  char *s = trim(text);
  bool negative = false;
  if (*s == '-' || *s == '+') {
    negative = *s == '-';
    s++;
  }
  char *end;
  uint64_t n = cc_strtoul(s, &end, 0);
  if (end == s || *end)
    return false;
  *value = negative ? -(int64_t)n : (int64_t)n;
  return true;
}

static char *numeric_label_name(int digit, int serial) {
  return format(".L.__numeric.%d.%d", digit, serial);
}

static char *normalize_symbol(Assembler *as, char *symbol) {
  size_t len = strlen(symbol);
  if (len == 2 && symbol[0] >= '0' && symbol[0] <= '9' &&
      (symbol[1] == 'f' || symbol[1] == 'b')) {
    int digit = symbol[0] - '0';
    int serial = as->numeric_labels[digit] + (symbol[1] == 'f');
    if (serial <= 0)
      error("assembler: backward reference before numeric label %c:", symbol[0]);
    return numeric_label_name(digit, serial);
  }
  return symbol;
}

static char *parse_symbol_addend(Assembler *as, char *expr, int64_t *addend) {
  expr = trim(expr);
  char *op = NULL;
  for (char *p = expr + 1; *p; p++)
    if (*p == '+' || *p == '-') {
      op = p;
      break;
    }

  if (op) {
    char sign = *op;
    *op++ = '\0';
    int64_t n;
    if (!parse_integer(op, &n))
      error("assembler: invalid symbol addend: %s", expr);
    *addend = sign == '-' ? -n : n;
  }

  return normalize_symbol(as, expr);
}

static AsmSymbol *find_symbol(Assembler *as, char *name) {
  for (int i = 0; i < as->symbol_count; i++)
    if (!strcmp(as->symbols[i].name, name))
      return &as->symbols[i];
  return NULL;
}

static int reg_size(char *name, int *code, bool *xmm, bool *force_rex) {
  *xmm = false;
  *force_rex = false;
  if (!strncmp(name, "%xmm", 4)) {
    int n = (int)cc_strtoul(name + 4, NULL, 10);
    if (n < 0 || n > 15)
      return 0;
    *code = n;
    *xmm = true;
    return 16;
  }

  static const char *names64[] = {
    "%rax", "%rcx", "%rdx", "%rbx", "%rsp", "%rbp", "%rsi", "%rdi",
    "%r8", "%r9", "%r10", "%r11", "%r12", "%r13", "%r14", "%r15",
  };
  static const char *names32[] = {
    "%eax", "%ecx", "%edx", "%ebx", "%esp", "%ebp", "%esi", "%edi",
    "%r8d", "%r9d", "%r10d", "%r11d", "%r12d", "%r13d", "%r14d", "%r15d",
  };
  static const char *names16[] = {
    "%ax", "%cx", "%dx", "%bx", "%sp", "%bp", "%si", "%di",
    "%r8w", "%r9w", "%r10w", "%r11w", "%r12w", "%r13w", "%r14w", "%r15w",
  };
  static const char *names8[] = {
    "%al", "%cl", "%dl", "%bl", "%spl", "%bpl", "%sil", "%dil",
    "%r8b", "%r9b", "%r10b", "%r11b", "%r12b", "%r13b", "%r14b", "%r15b",
  };

  for (int i = 0; i < 16; i++) {
    if (!strcmp(name, names64[i])) {
      *code = i;
      return 8;
    }
    if (!strcmp(name, names32[i])) {
      *code = i;
      return 4;
    }
    if (!strcmp(name, names16[i])) {
      *code = i;
      return 2;
    }
    if (!strcmp(name, names8[i])) {
      *code = i;
      *force_rex = i >= 4;
      return 1;
    }
  }

  if (!strcmp(name, "%ah")) {
    *code = 4;
    return 1;
  }
  if (!strcmp(name, "%ch")) {
    *code = 5;
    return 1;
  }
  if (!strcmp(name, "%dh")) {
    *code = 6;
    return 1;
  }
  if (!strcmp(name, "%bh")) {
    *code = 7;
    return 1;
  }
  return 0;
}

static AsmOperand parse_operand(Assembler *as, char *text) {
  AsmOperand op = {.kind = OPERAND_NONE, .base = -1};
  text = trim(text);
  if (*text == '*') {
    op.indirect = true;
    text = trim(text + 1);
  }

  if (*text == '$') {
    op.kind = OPERAND_IMM;
    if (!parse_integer(text + 1, &op.imm))
      error("assembler: unsupported immediate: %s", text);
    return op;
  }

  if (*text == '%') {
    op.kind = OPERAND_REG;
    op.size = reg_size(text, &op.reg, &op.xmm, &op.force_rex);
    if (!op.size)
      error("assembler: unsupported register: %s", text);
    return op;
  }

  op.kind = OPERAND_MEM;
  char *open = strchr(text, '(');
  char *symbol_expr = NULL;
  if (open) {
    char *close = strchr(open, ')');
    if (!close || close[1])
      error("assembler: invalid memory operand: %s", text);
    *open++ = '\0';
    *close = '\0';
    char *base = trim(open);
    if (*base != '%')
      error("assembler: unsupported memory operand: %s", text);
    if (!strcmp(base, "%rip")) {
      op.rip_relative = true;
    } else {
      bool xmm;
      op.base = -1;
      op.size = reg_size(base, &op.base, &xmm, &op.force_rex);
      if (!op.size || xmm || op.size != 8)
        error("assembler: invalid address register: %s", base);
    }
    symbol_expr = trim(text);
  } else {
    symbol_expr = trim(text);
  }

  if (*symbol_expr) {
    if (parse_integer(symbol_expr, &op.disp))
      return op;
    op.symbol = parse_symbol_addend(as, symbol_expr, &op.addend);
  }
  return op;
}

static void emit_prefix(Assembler *as, int operand_size, bool rex_w,
                        int reg, AsmOperand rm, uint8_t legacy) {
  if (legacy)
    emit8(as, legacy);
  if (operand_size == 2)
    emit8(as, 0x66);

  uint8_t rex = 0x40;
  if (rex_w || operand_size == 8)
    rex |= 0x08;
  if (reg >= 8)
    rex |= 0x04;
  if (rm.kind == OPERAND_REG && rm.reg >= 8)
    rex |= 0x01;
  if (rm.kind == OPERAND_MEM && rm.base >= 8)
    rex |= 0x01;
  if (rm.force_rex)
    rex |= 0x40;
  if (rex != 0x40 || rm.force_rex)
    emit8(as, rex);
}

static void emit_modrm(Assembler *as, int reg, AsmOperand rm) {
  if (rm.kind == OPERAND_REG) {
    emit8(as, 0xc0 | ((reg & 7) << 3) | (rm.reg & 7));
    return;
  }
  if (rm.kind != OPERAND_MEM)
    error("assembler: expected register or memory operand");

  if (rm.rip_relative) {
    emit8(as, ((reg & 7) << 3) | 5);
    if (rm.symbol)
      add_fixup(as, rm.symbol, 4, true, rm.addend);
    else
      emit_value(as, (uint32_t)rm.disp, 4);
    return;
  }

  if (rm.base < 0)
    error("assembler: absolute memory operands are not supported");

  int mod;
  if (rm.disp == 0 && (rm.base & 7) != 5)
    mod = 0;
  else if (rm.disp >= -128 && rm.disp <= 127 && (rm.base & 7) != 5)
    mod = 1;
  else
    mod = 2;

  int rm_code = rm.base & 7;
  if (rm_code == 4)
    rm_code = 4;
  emit8(as, (mod << 6) | ((reg & 7) << 3) | rm_code);
  if ((rm.base & 7) == 4)
    emit8(as, 0x24);
  if (mod == 1)
    emit8(as, (uint8_t)rm.disp);
  else if (mod == 2 || (mod == 0 && (rm.base & 7) == 5))
    emit_value(as, (uint32_t)rm.disp, 4);
}

static void emit_rm_instruction(Assembler *as, uint8_t opcode, int size,
                                int reg, AsmOperand rm, uint8_t legacy) {
  emit_prefix(as, size, size == 8, reg, rm, legacy);
  emit8(as, opcode);
  emit_modrm(as, reg, rm);
}

static void emit_x87_mem(Assembler *as, uint8_t opcode, int ext,
                         AsmOperand operand) {
  if (operand.kind != OPERAND_MEM)
    error("assembler: x87 instruction requires a memory operand");
  if (!operand.rip_relative && operand.base >= 8)
    emit8(as, 0x41);
  emit8(as, opcode);
  emit_modrm(as, ext, operand);
}

static int suffix_size(char *mnemonic, char **base) {
  *base = mnemonic;
  if (!strcmp(mnemonic, "sub") || !strcmp(mnemonic, "imul") ||
      !strcmp(mnemonic, "mul") || !strcmp(mnemonic, "sbb") ||
      !strcmp(mnemonic, "shl") || !strcmp(mnemonic, "sal"))
    return 0;
  if (mnemonic[0] == 'f' || !strncmp(mnemonic, "movs", 4) ||
      !strncmp(mnemonic, "movz", 4))
    return 0;
  size_t len = strlen(mnemonic);
  if (len < 2)
    return 0;
  char c = mnemonic[len - 1];
  if (c == 'b' || c == 'w' || c == 'l' || c == 'q') {
    *base = cc_strndup(mnemonic, len - 1);
    return c == 'b' ? 1 : c == 'w' ? 2 : c == 'l' ? 4 : 8;
  }
  return 0;
}

static void parse_operands(Assembler *as, char *text, AsmOperand *ops,
                           int *count) {
  *count = 0;
  text = trim(text);
  if (!*text)
    return;

  char *start = text;
  for (char *p = text;; p++) {
    if (*p == ',' || *p == '\0') {
      char saved = *p;
      *p = '\0';
      if (*count == 3)
        error("assembler: too many operands");
      ops[*count] = parse_operand(as, start);
      (*count)++;
      if (!saved)
        break;
      start = p + 1;
    }
  }
}

static void emit_branch(Assembler *as, char *symbol, bool call) {
  emit8(as, call ? 0xe8 : 0xe9);
  add_fixup(as, normalize_symbol(as, symbol), 4, true, 0);
}

static int condition_code(char *mnemonic) {
  static const struct {
    const char *name;
    int code;
  } conditions[] = {
    {"jo", 0}, {"jno", 1}, {"jb", 2}, {"jc", 2}, {"jnae", 2},
    {"jae", 3}, {"jnb", 3}, {"jnc", 3}, {"je", 4}, {"jz", 4},
    {"jne", 5}, {"jnz", 5}, {"jbe", 6}, {"jna", 6}, {"ja", 7},
    {"jnbe", 7}, {"js", 8}, {"jns", 9}, {"jp", 10}, {"jpe", 10},
    {"jnp", 11}, {"jpo", 11}, {"jl", 12}, {"jnge", 12},
    {"jge", 13}, {"jnl", 13}, {"jle", 14}, {"jng", 14},
    {"jg", 15}, {"jnle", 15},
  };
  for (size_t i = 0; i < sizeof(conditions) / sizeof(*conditions); i++)
    if (!strcmp(mnemonic, conditions[i].name))
      return conditions[i].code;
  return -1;
}

static int cmov_condition_code(char *mnemonic) {
  if (strncmp(mnemonic, "cmov", 4))
    return -1;
  size_t len = strlen(mnemonic + 4);
  if (!len || len > 3)
    return -1;
  char jcc[5] = {'j'};
  memcpy(jcc + 1, mnemonic + 4, len + 1);
  return condition_code(jcc);
}

static int set_condition_code(char *mnemonic) {
  static const struct {
    const char *name;
    int code;
  } conditions[] = {
    {"seto", 0}, {"setno", 1}, {"setb", 2}, {"setc", 2},
    {"setnae", 2}, {"setae", 3}, {"setnb", 3}, {"setnc", 3},
    {"sete", 4}, {"setz", 4}, {"setne", 5}, {"setnz", 5},
    {"setbe", 6}, {"setna", 6}, {"seta", 7}, {"setnbe", 7},
    {"sets", 8}, {"setns", 9}, {"setp", 10}, {"setpe", 10},
    {"setnp", 11}, {"setpo", 11}, {"setl", 12}, {"setnge", 12},
    {"setge", 13}, {"setnl", 13}, {"setle", 14}, {"setng", 14},
    {"setg", 15}, {"setnle", 15},
  };
  for (size_t i = 0; i < sizeof(conditions) / sizeof(*conditions); i++)
    if (!strcmp(mnemonic, conditions[i].name))
      return conditions[i].code;
  return -1;
}

static int infer_size(int declared, AsmOperand a, AsmOperand b) {
  if (declared)
    return declared;
  if (a.kind == OPERAND_REG && !a.xmm)
    return a.size;
  if (b.kind == OPERAND_REG && !b.xmm)
    return b.size;
  return 8;
}

static void emit_immediate_alu(Assembler *as, int ext, int size,
                               AsmOperand imm, AsmOperand dest) {
  if (dest.kind != OPERAND_REG && dest.kind != OPERAND_MEM)
    error("assembler: invalid immediate destination");
  if (size == 8 && (imm.imm < INT32_MIN || imm.imm > INT32_MAX))
    error("assembler: 64-bit arithmetic immediate is out of range");

  uint8_t opcode = size == 1 ? 0x80 : 0x81;
  if (size != 1 && imm.imm >= -128 && imm.imm <= 127)
    opcode = 0x83;
  emit_prefix(as, size, size == 8, ext, dest, 0);
  emit8(as, opcode);
  emit_modrm(as, ext, dest);
  emit_value(as, (uint64_t)imm.imm, opcode == 0x83 ? 1 : size == 1 ? 1 : 4);
}

static void emit_move(Assembler *as, int size, AsmOperand src,
                      AsmOperand dest) {
  if (size == 8 && (src.xmm || dest.xmm)) {
    if (src.kind == OPERAND_REG && src.xmm &&
        dest.kind == OPERAND_REG && !dest.xmm) {
      emit_prefix(as, 8, true, src.reg, dest, 0x66);
      emit8(as, 0x0f); emit8(as, 0x7e);
      emit_modrm(as, src.reg, dest);
      return;
    }
    if (src.kind == OPERAND_REG && !src.xmm &&
        dest.kind == OPERAND_REG && dest.xmm) {
      emit_prefix(as, 8, true, dest.reg, src, 0x66);
      emit8(as, 0x0f); emit8(as, 0x6e);
      emit_modrm(as, dest.reg, src);
      return;
    }
    if (src.kind == OPERAND_REG && src.xmm &&
        (dest.kind == OPERAND_MEM ||
         (dest.kind == OPERAND_REG && dest.xmm))) {
      emit_prefix(as, 0, false, src.reg, dest, 0x66);
      emit8(as, 0x0f); emit8(as, 0xd6);
      emit_modrm(as, src.reg, dest);
      return;
    }
    if ((src.kind == OPERAND_MEM ||
         (src.kind == OPERAND_REG && src.xmm)) &&
        dest.kind == OPERAND_REG && dest.xmm) {
      emit_prefix(as, 0, false, dest.reg, src, 0xf3);
      emit8(as, 0x0f); emit8(as, 0x7e);
      emit_modrm(as, dest.reg, src);
      return;
    }
  }

  if (src.kind == OPERAND_IMM) {
    if (dest.kind == OPERAND_REG) {
      if (dest.xmm)
        error("assembler: integer immediate to SIMD register is unsupported");
      int width = size ? size : dest.size;
      emit_prefix(as, width, width == 8, dest.reg, dest, 0);
      emit8(as, (width == 1 ? 0xb0 : 0xb8) + (dest.reg & 7));
      emit_value(as, (uint64_t)src.imm, width == 8 ? 8 : width);
      return;
    }
    if (dest.kind == OPERAND_MEM) {
      int width = size ? size : 4;
      if (width == 8 && (src.imm < INT32_MIN || src.imm > INT32_MAX))
        error("assembler: 64-bit memory immediate is out of range");
      emit_prefix(as, width, width == 8, 0, dest, 0);
      emit8(as, width == 1 ? 0xc6 : 0xc7);
      emit_modrm(as, 0, dest);
      emit_value(as, (uint64_t)src.imm, width == 1 ? 1 : width == 2 ? 2 : 4);
      return;
    }
  }

  if (src.kind == OPERAND_REG &&
      (dest.kind == OPERAND_REG || dest.kind == OPERAND_MEM)) {
    if (src.xmm || dest.xmm)
      error("assembler: SIMD move requires movss, movsd, or movq");
    int width = size ? size : src.size;
    emit_prefix(as, width, width == 8, src.reg, dest, 0);
    emit8(as, width == 1 ? 0x88 : 0x89);
    emit_modrm(as, src.reg, dest);
    return;
  }

  if ((src.kind == OPERAND_REG || src.kind == OPERAND_MEM) &&
      dest.kind == OPERAND_REG) {
    if (src.xmm || dest.xmm)
      error("assembler: SIMD move requires movss, movsd, or movq");
    int width = size ? size : dest.size;
    emit_prefix(as, width, width == 8, dest.reg, src, 0);
    emit8(as, width == 1 ? 0x8a : 0x8b);
    emit_modrm(as, dest.reg, src);
    return;
  }

  error("assembler: unsupported mov operands");
}

static void emit_alu(Assembler *as, int size, int opcode_base, int ext,
                     AsmOperand src, AsmOperand dest) {
  size = infer_size(size, src, dest);
  if (src.kind == OPERAND_IMM) {
    emit_immediate_alu(as, ext, size, src, dest);
    return;
  }
  if (src.kind == OPERAND_REG &&
      (dest.kind == OPERAND_REG || dest.kind == OPERAND_MEM)) {
    emit_prefix(as, size, size == 8, src.reg, dest, 0);
    emit8(as, opcode_base + (size == 1 ? 0 : 1));
    emit_modrm(as, src.reg, dest);
    return;
  }
  if ((src.kind == OPERAND_REG || src.kind == OPERAND_MEM) &&
      dest.kind == OPERAND_REG) {
    emit_prefix(as, size, size == 8, dest.reg, src, 0);
    emit8(as, opcode_base + (size == 1 ? 2 : 3));
    emit_modrm(as, dest.reg, src);
    return;
  }
  error("assembler: unsupported arithmetic operands");
}

static void emit_instruction(Assembler *as, char *line) {
  line = trim(line);
  if (!*line)
    return;

  char *space = line;
  while (*space && !isspace((unsigned char)*space))
    space++;
  char *operands_text = space;
  if (*space)
    *space++ = '\0';
  operands_text = trim(space);

  if (!strcmp(line, "fstp") && !strcmp(operands_text, "%st(0)")) {
    emit8(as, 0xdd);
    emit8(as, 0xd8);
    return;
  }

  if (!strcmp(line, "lock")) {
    if (strncmp(operands_text, "cmpxchg ", 8))
      error("assembler: unsupported lock instruction: %s", operands_text);
    emit8(as, 0xf0);
    emit_instruction(as, operands_text);
    return;
  }

  AsmOperand ops[3] = {0};
  int count;
  parse_operands(as, operands_text, ops, &count);
  char *base;
  int size = suffix_size(line, &base);

  if (!strcmp(line, "ret") || !strcmp(line, "retq")) {
    emit8(as, 0xc3);
    return;
  }
  if (!strcmp(line, "nop")) {
    emit8(as, 0x90);
    return;
  }
  if (!strcmp(line, "leave")) {
    emit8(as, 0xc9);
    return;
  }
  if (!strcmp(line, "int3")) {
    emit8(as, 0xcc);
    return;
  }
  if (!strcmp(line, "syscall")) {
    emit8(as, 0x0f); emit8(as, 0x05);
    return;
  }
  if (!strcmp(line, "ud2")) {
    emit8(as, 0x0f); emit8(as, 0x0b);
    return;
  }
  if (!strcmp(line, "cqo")) {
    emit8(as, 0x48); emit8(as, 0x99);
    return;
  }
  if (!strcmp(line, "cdq")) {
    emit8(as, 0x99);
    return;
  }
  if (!strcmp(line, "fldz")) {
    emit8(as, 0xd9); emit8(as, 0xee);
    return;
  }
  if (!strcmp(line, "fchs")) {
    emit8(as, 0xd9); emit8(as, 0xe0);
    return;
  }
  if (!strcmp(line, "faddp") || !strcmp(line, "fmulp") ||
      !strcmp(line, "fsubrp") || !strcmp(line, "fdivrp") ||
      !strcmp(line, "fcomip") || !strcmp(line, "fucomip")) {
    if (count != 0)
      error("assembler: x87 stack instruction takes no operands");
    emit8(as, !strcmp(line, "fcomip") || !strcmp(line, "fucomip")
                 ? 0xdf : 0xde);
    emit8(as, !strcmp(line, "faddp") ? 0xc1 :
              !strcmp(line, "fmulp") ? 0xc9 :
              !strcmp(line, "fsubrp") ? 0xe9 :
              !strcmp(line, "fdivrp") ? 0xf9 :
              !strcmp(line, "fcomip") ? 0xf1 : 0xe9);
    return;
  }
  if (!strcmp(line, "rep")) {
    if (!strcmp(operands_text, "movsb")) {
      emit8(as, 0xf3); emit8(as, 0xa4);
      return;
    }
    if (!strcmp(operands_text, "stosb")) {
      emit8(as, 0xf3); emit8(as, 0xaa);
      return;
    }
    error("assembler: unsupported repeat instruction: %s", operands_text);
  }

  if (!strcmp(line, "movss") || !strcmp(line, "movsd")) {
    if (count != 2)
      error("assembler: SIMD move requires two operands");
    uint8_t prefix = !strcmp(line, "movss") ? 0xf3 : 0xf2;
    if (ops[1].kind == OPERAND_REG && ops[1].xmm) {
      emit_prefix(as, 0, false, ops[1].reg, ops[0], prefix);
      emit8(as, 0x0f); emit8(as, 0x10);
      emit_modrm(as, ops[1].reg, ops[0]);
    } else if (ops[0].kind == OPERAND_REG && ops[0].xmm &&
               (ops[1].kind == OPERAND_MEM ||
                (ops[1].kind == OPERAND_REG && ops[1].xmm))) {
      emit_prefix(as, 0, false, ops[0].reg, ops[1], prefix);
      emit8(as, 0x0f); emit8(as, 0x11);
      emit_modrm(as, ops[0].reg, ops[1]);
    } else {
      error("assembler: invalid SIMD move operands");
    }
    return;
  }

  if (!strcmp(line, "xorps") || !strcmp(line, "xorpd")) {
    if (count != 2 || !ops[0].xmm || !ops[1].xmm)
      error("assembler: invalid SIMD xor operands");
    emit_prefix(as, 0, false, ops[1].reg, ops[0],
                !strcmp(line, "xorpd") ? 0x66 : 0);
    emit8(as, 0x0f); emit8(as, 0x57);
    emit_modrm(as, ops[1].reg, ops[0]);
    return;
  }

  if (!strcmp(line, "pxor")) {
    if (count != 2 || !ops[0].xmm || !ops[1].xmm)
      error("assembler: invalid packed SIMD xor operands");
    emit_prefix(as, 0, false, ops[1].reg, ops[0], 0x66);
    emit8(as, 0x0f); emit8(as, 0xef);
    emit_modrm(as, ops[1].reg, ops[0]);
    return;
  }

  bool int_to_float = !strcmp(base, "cvtsi2ss") ||
                      !strcmp(base, "cvtsi2sd");
  bool float_to_int = !strcmp(base, "cvttss2si") ||
                      !strcmp(base, "cvttsd2si");
  bool float_convert = !strcmp(base, "cvtss2sd") ||
                       !strcmp(base, "cvtsd2ss");
  if (int_to_float || float_to_int || float_convert) {
    if (count != 2)
      error("assembler: conversion instruction requires two operands");

    uint8_t prefix = (!strcmp(base, "cvtsi2ss") ||
                      !strcmp(base, "cvttss2si") ||
                      !strcmp(base, "cvtss2sd")) ? 0xf3 : 0xf2;
    uint8_t opcode = float_convert ? 0x5a :
                     float_to_int ? 0x2c : 0x2a;
    AsmOperand src = ops[0];
    AsmOperand dest = ops[1];
    int width;

    if (int_to_float) {
      if (src.kind != OPERAND_REG || src.xmm ||
          dest.kind != OPERAND_REG || !dest.xmm)
        error("assembler: invalid integer-to-float operands");
      width = size ? size : src.size;
      if (width != 4 && width != 8)
        error("assembler: invalid integer source width");
      emit_prefix(as, width, width == 8, dest.reg, src, prefix);
      emit8(as, 0x0f); emit8(as, opcode);
      emit_modrm(as, dest.reg, src);
      return;
    }

    if (float_to_int) {
      if ((src.kind != OPERAND_MEM &&
           (src.kind != OPERAND_REG || !src.xmm)) ||
          dest.kind != OPERAND_REG || dest.xmm)
        error("assembler: invalid float-to-integer operands");
      width = size ? size : dest.size;
      if (width != 4 && width != 8)
        error("assembler: invalid integer destination width");
      emit_prefix(as, width, width == 8, dest.reg, src, prefix);
      emit8(as, 0x0f); emit8(as, opcode);
      emit_modrm(as, dest.reg, src);
      return;
    }

    if ((src.kind != OPERAND_MEM &&
         (src.kind != OPERAND_REG || !src.xmm)) ||
        dest.kind != OPERAND_REG || !dest.xmm)
      error("assembler: invalid float conversion operands");
    emit_prefix(as, 0, false, dest.reg, src, prefix);
    emit8(as, 0x0f); emit8(as, opcode);
    emit_modrm(as, dest.reg, src);
    return;
  }

  if (!strncmp(line, "ucomiss", 7) || !strncmp(line, "ucomisd", 7)) {
    if (count != 2 || !ops[0].xmm || !ops[1].xmm)
      error("assembler: invalid SIMD comparison operands");
    emit_prefix(as, 0, false, ops[1].reg, ops[0],
                line[6] == 'd' ? 0x66 : 0);
    emit8(as, 0x0f); emit8(as, 0x2e);
    emit_modrm(as, ops[1].reg, ops[0]);
    return;
  }

    if (!strncmp(line, "pause", 5) && (line[5] == '\0' || isspace((unsigned char)line[5]))) {
        if (count != 0)
        error("assembler: pause takes no operands");
        emit8(as, 0xf3);
        emit8(as, 0x90);
        return;
    }

  if (!strcmp(base, "addss") || !strcmp(base, "addsd") ||
      !strcmp(base, "subss") || !strcmp(base, "subsd") ||
      !strcmp(base, "mulss") || !strcmp(base, "mulsd") ||
      !strcmp(base, "divss") || !strcmp(base, "divsd")) {
    if (count != 2 || ops[1].kind != OPERAND_REG || !ops[1].xmm)
      error("assembler: invalid SIMD arithmetic operands");
    uint8_t opcode = base[0] == 'a' ? 0x58 : base[0] == 's' ? 0x5c :
                     base[0] == 'm' ? 0x59 : 0x5e;
    uint8_t prefix = base[strlen(base) - 1] == 's' ? 0xf3 : 0xf2;
    emit_prefix(as, 0, false, ops[1].reg, ops[0], prefix);
    emit8(as, 0x0f); emit8(as, opcode);
    emit_modrm(as, ops[1].reg, ops[0]);
    return;
  }

  if (!strcmp(line, "push") || !strcmp(line, "pop")) {
    if (count != 1 || ops[0].kind != OPERAND_REG || ops[0].xmm ||
        ops[0].size != 8)
      error("assembler: push/pop only supports 64-bit registers");
    if (ops[0].reg >= 8)
      emit8(as, 0x41);
    emit8(as, (line[1] == 'u' ? 0x50 : 0x58) + (ops[0].reg & 7));
    return;
  }

  if (!strcmp(line, "call") || !strcmp(line, "jmp")) {
    if (count != 1)
      error("assembler: invalid branch instruction");
    if (ops[0].kind == OPERAND_REG ||
        (ops[0].kind == OPERAND_MEM && ops[0].indirect)) {
      AsmOperand rm = ops[0];
      if (rm.kind == OPERAND_REG && !rm.indirect)
        rm.indirect = true;
      emit_prefix(as, 8, true, line[1] == 'a' ? 2 : 4, rm, 0);
      emit8(as, 0xff);
      emit_modrm(as, line[1] == 'a' ? 2 : 4, rm);
      return;
    }
    if (ops[0].kind != OPERAND_MEM)
      error("assembler: branch target must be a label or indirect operand");
    emit_branch(as, ops[0].symbol, line[1] == 'a');
    return;
  }

  int cc = condition_code(line);
  if (cc >= 0) {
    if (count != 1 || ops[0].kind != OPERAND_MEM || !ops[0].symbol)
      error("assembler: conditional branch requires a label");
    emit8(as, 0x0f);
    emit8(as, 0x80 + cc);
    add_fixup(as, ops[0].symbol, 4, true, ops[0].addend);
    return;
  }

  cc = cmov_condition_code(base);
  if (cc >= 0) {
    if (count != 2 || ops[1].kind != OPERAND_REG || ops[1].xmm ||
        (ops[0].kind != OPERAND_REG && ops[0].kind != OPERAND_MEM))
      error("assembler: invalid conditional move operands");
    int width = infer_size(size, ops[0], ops[1]);
    emit_prefix(as, width, width == 8, ops[1].reg, ops[0], 0);
    emit8(as, 0x0f); emit8(as, 0x40 + cc);
    emit_modrm(as, ops[1].reg, ops[0]);
    return;
  }

  cc = set_condition_code(line);
  if (cc >= 0) {
    if (count != 1 || ops[0].kind != OPERAND_REG || ops[0].size != 1)
      error("assembler: setcc requires an 8-bit register");
    emit_prefix(as, 1, false, 0, ops[0], 0);
    emit8(as, 0x0f); emit8(as, 0x90 + cc);
    emit_modrm(as, 0, ops[0]);
    return;
  }

  if (!strcmp(base, "mov")) {
    if (count != 2)
      error("assembler: mov requires two operands");
    emit_move(as, size, ops[0], ops[1]);
    return;
  }
  if (!strcmp(base, "lea")) {
    if (count != 2 || ops[0].kind != OPERAND_MEM ||
        ops[1].kind != OPERAND_REG || ops[1].xmm)
      error("assembler: invalid lea operands");
    emit_prefix(as, 8, true, ops[1].reg, ops[0], 0);
    emit8(as, 0x8d);
    emit_modrm(as, ops[1].reg, ops[0]);
    return;
  }

  int opcode_base = -1, ext = -1;
  if (!strcmp(base, "add")) { opcode_base = 0x00; ext = 0; }
  else if (!strcmp(base, "or")) { opcode_base = 0x08; ext = 1; }
  else if (!strcmp(base, "adc")) { opcode_base = 0x10; ext = 2; }
  else if (!strcmp(base, "sbb")) { opcode_base = 0x18; ext = 3; }
  else if (!strcmp(base, "and")) { opcode_base = 0x20; ext = 4; }
  else if (!strcmp(base, "sub")) { opcode_base = 0x28; ext = 5; }
  else if (!strcmp(base, "xor")) { opcode_base = 0x30; ext = 6; }
  else if (!strcmp(base, "cmp")) { opcode_base = 0x38; ext = 7; }
  if (opcode_base >= 0) {
    if (count != 2)
      error("assembler: arithmetic instruction requires two operands");
    emit_alu(as, size, opcode_base, ext, ops[0], ops[1]);
    return;
  }

  if (!strcmp(base, "test")) {
    if (count != 2)
      error("assembler: test requires two operands");
    int width = infer_size(size, ops[0], ops[1]);
    if (ops[0].kind == OPERAND_IMM) {
      emit_prefix(as, width, width == 8, 0, ops[1], 0);
      emit8(as, width == 1 ? 0xf6 : 0xf7);
      emit_modrm(as, 0, ops[1]);
      emit_value(as, (uint64_t)ops[0].imm, width == 1 ? 1 : 4);
    } else {
      emit_prefix(as, width, width == 8, ops[0].reg, ops[1], 0);
      emit8(as, width == 1 ? 0x84 : 0x85);
      emit_modrm(as, ops[0].reg, ops[1]);
    }
    return;
  }

  if (!strcmp(base, "imul")) {
    if (count == 1) {
      int width = infer_size(size, ops[0], ops[0]);
      emit_prefix(as, width, width == 8, 5, ops[0], 0);
      emit8(as, width == 1 ? 0xf6 : 0xf7);
      emit_modrm(as, 5, ops[0]);
      return;
    }

    if (count == 2 && ops[0].kind == OPERAND_REG &&
        !ops[0].xmm && (ops[1].kind == OPERAND_REG ||
                        ops[1].kind == OPERAND_MEM)) {
      int width = size ? size : ops[1].size;
      emit_prefix(as, width, width == 8, ops[1].reg, ops[0], 0);
      emit8(as, 0x0f); emit8(as, 0xaf);
      emit_modrm(as, ops[1].reg, ops[0]);
      return;
    }

    if (count == 3 && ops[0].kind == OPERAND_IMM &&
        ops[2].kind == OPERAND_REG && !ops[2].xmm &&
        (ops[1].kind == OPERAND_REG || ops[1].kind == OPERAND_MEM)) {
      int width = size ? size : ops[2].size;
      bool short_imm = ops[0].imm >= -128 && ops[0].imm <= 127;
      if (width == 8 && (ops[0].imm < INT32_MIN || ops[0].imm > INT32_MAX))
        error("assembler: imul immediate is out of range");
      emit_prefix(as, width, width == 8, ops[2].reg, ops[1], 0);
      emit8(as, short_imm ? 0x6b : 0x69);
      emit_modrm(as, ops[2].reg, ops[1]);
      emit_value(as, (uint64_t)ops[0].imm,
                 short_imm ? 1 : width == 2 ? 2 : 4);
      return;
    }

    error("assembler: unsupported imul form");
  }

  if (!strcmp(base, "cmpxchg") || !strcmp(base, "xchg") ||
      !strcmp(base, "xadd")) {
    if (count != 2 || ops[0].kind != OPERAND_REG ||
        ops[0].xmm || (ops[1].kind != OPERAND_REG &&
                       ops[1].kind != OPERAND_MEM))
      error("assembler: unsupported atomic instruction form");
    int width = size ? size : ops[0].size;
    emit_prefix(as, width, width == 8, ops[0].reg, ops[1], 0);
    if (!strcmp(base, "cmpxchg")) {
      emit8(as, 0x0f);
      emit8(as, width == 1 ? 0xb0 : 0xb1);
    } else if (!strcmp(base, "xadd")) {
      emit8(as, 0x0f);
      emit8(as, width == 1 ? 0xc0 : 0xc1);
    } else {
      emit8(as, width == 1 ? 0x86 : 0x87);
    }
    emit_modrm(as, ops[0].reg, ops[1]);
    return;
  }

  if (!strcmp(base, "mul") || !strcmp(base, "div") ||
      !strcmp(base, "idiv") ||
      !strcmp(base, "neg") || !strcmp(base, "not")) {
    if (count != 1)
      error("assembler: unary arithmetic instruction requires one operand");
    int ext = !strcmp(base, "mul") ? 4 :
              !strcmp(base, "div") ? 6 : !strcmp(base, "idiv") ? 7 :
              !strcmp(base, "not") ? 2 : 3;
    int width = infer_size(size, ops[0], ops[0]);
    emit_prefix(as, width, width == 8, ext, ops[0], 0);
    emit8(as, width == 1 ? 0xf6 : 0xf7);
    emit_modrm(as, ext, ops[0]);
    return;
  }

  if (!strcmp(base, "bswap")) {
    if (count != 1 || ops[0].kind != OPERAND_REG || ops[0].xmm ||
        (ops[0].size != 4 && ops[0].size != 8))
      error("assembler: bswap requires a 32-bit or 64-bit register");
    emit_prefix(as, ops[0].size, ops[0].size == 8, 0, ops[0], 0);
    emit8(as, 0x0f);
    emit8(as, 0xc8 + (ops[0].reg & 7));
    return;
  }

  if (!strcmp(base, "inc") || !strcmp(base, "dec")) {
    if (count != 1)
      error("assembler: inc/dec requires one operand");
    int width = infer_size(size, ops[0], ops[0]);
    int ext = !strcmp(base, "inc") ? 0 : 1;
    emit_prefix(as, width, width == 8, ext, ops[0], 0);
    emit8(as, 0xff); emit_modrm(as, ext, ops[0]);
    return;
  }

  if (!strcmp(base, "shl") || !strcmp(base, "sal") ||
      !strcmp(base, "shr") || !strcmp(base, "sar")) {
    if (count != 2)
      error("assembler: shift requires two operands");
    int ext = !strcmp(base, "shl") || !strcmp(base, "sal") ? 4 :
              !strcmp(base, "shr") ? 5 : 7;
    int width = size ? size : ops[1].size;
    if (ops[0].kind == OPERAND_REG && ops[0].reg == 1 &&
        ops[0].size == 1) {
      emit_prefix(as, width, width == 8, ext, ops[1], 0);
      emit8(as, width == 1 ? 0xd2 : 0xd3);
      emit_modrm(as, ext, ops[1]);
    } else if (ops[0].kind == OPERAND_IMM) {
      emit_prefix(as, width, width == 8, ext, ops[1], 0);
      emit8(as, width == 1 ? 0xc0 : 0xc1);
      emit_modrm(as, ext, ops[1]);
      emit8(as, (uint8_t)ops[0].imm);
    } else {
      error("assembler: unsupported shift count");
    }
    return;
  }

  if (!strcmp(base, "movzx") || !strcmp(base, "movsx") ||
      !strcmp(base, "movzb") || !strcmp(base, "movzbl") ||
      !strcmp(base, "movzwl") || !strcmp(base, "movzbq") ||
      !strcmp(base, "movzwq") || !strcmp(base, "movsbl") ||
      !strcmp(base, "movswl") || !strcmp(base, "movsbq") ||
      !strcmp(base, "movswq") || !strcmp(base, "movsxd")) {
    if (count != 2 || ops[1].kind != OPERAND_REG)
      error("assembler: invalid sign/zero extension operands");
    int dest_width = ops[1].size;
    if (!strcmp(line, "movsxd")) {
      emit_prefix(as, 8, true, ops[1].reg, ops[0], 0);
      emit8(as, 0x63); emit_modrm(as, ops[1].reg, ops[0]);
    } else {
      int source_width = !strcmp(line, "movzwl") ||
                         !strcmp(line, "movzwq") ||
                         !strcmp(line, "movswl") ||
                         !strcmp(line, "movswq") ? 2 :
                         !strcmp(line, "movzx") ||
                         !strcmp(line, "movsx") ? ops[0].size : 1;
      if (source_width != 1 && source_width != 2)
        error("assembler: invalid sign/zero extension source width");
      if (dest_width != 2 && dest_width != 4 && dest_width != 8)
        error("assembler: invalid sign/zero extension destination width");
      if (dest_width <= source_width)
        error("assembler: sign/zero extension destination is not wider");
      bool sign_extend = line[3] == 's';
      int opcode = sign_extend ? 0xbe : 0xb6;
      if (source_width == 2)
        opcode = sign_extend ? 0xbf : 0xb7;
      emit_prefix(as, dest_width, dest_width == 8, ops[1].reg, ops[0], 0);
      emit8(as, 0x0f); emit8(as, opcode);
      emit_modrm(as, ops[1].reg, ops[0]);
    }
    return;
  }

  if (!strcmp(line, "fldt")) {
    emit_x87_mem(as, 0xdb, 5, ops[0]);
    return;
  }
  if (!strcmp(line, "fldl")) {
    emit_x87_mem(as, 0xdd, 0, ops[0]);
    return;
  }
  if (!strcmp(line, "flds")) {
    emit_x87_mem(as, 0xd9, 0, ops[0]);
    return;
  }
  if (!strcmp(line, "fstpt")) {
    emit_x87_mem(as, 0xdb, 7, ops[0]);
    return;
  }
  if (!strcmp(line, "fstpl")) {
    emit_x87_mem(as, 0xdd, 3, ops[0]);
    return;
  }
  if (!strcmp(line, "fstps")) {
    emit_x87_mem(as, 0xd9, 3, ops[0]);
    return;
  }
  if (!strcmp(line, "fildl")) {
    emit_x87_mem(as, 0xdb, 0, ops[0]);
    return;
  }
  if (!strcmp(line, "fildll") || !strcmp(line, "fildq")) {
    emit_x87_mem(as, 0xdf, 5, ops[0]);
    return;
  }
  if (!strcmp(line, "fistps")) {
    emit_x87_mem(as, 0xdf, 3, ops[0]);
    return;
  }
  if (!strcmp(line, "fistpl")) {
    emit_x87_mem(as, 0xdb, 3, ops[0]);
    return;
  }
  if (!strcmp(line, "fistpq")) {
    emit_x87_mem(as, 0xdf, 7, ops[0]);
    return;
  }
  if (!strcmp(line, "fadds")) {
    emit_x87_mem(as, 0xd8, 0, ops[0]);
    return;
  }
  if (!strcmp(line, "faddl")) {
    emit_x87_mem(as, 0xdc, 0, ops[0]);
    return;
  }
  if (!strcmp(line, "fldcw")) {
    emit_x87_mem(as, 0xd9, 5, ops[0]);
    return;
  }
  if (!strcmp(line, "fnstcw")) {
    emit_x87_mem(as, 0xd9, 7, ops[0]);
    return;
  }

  error("assembler: unsupported instruction: %s", line);
}

static void emit_directive(Assembler *as, char *line) {
  char *space = line;
  while (*space && !isspace((unsigned char)*space))
    space++;
  char *args = *space ? trim(space + 1) : space;
  if (*space)
    *space = '\0';

  if (!strcmp(line, ".text")) {
    as->section = ASM_TEXT;
    return;
  }
  if (!strcmp(line, ".data")) {
    as->section = ASM_DATA;
    return;
  }
  if (!strcmp(line, ".bss")) {
    as->section = ASM_BSS;
    return;
  }
  if (!strcmp(line, ".globl") || !strcmp(line, ".global") ||
      !strcmp(line, ".local") || !strcmp(line, ".type") ||
      !strcmp(line, ".size") || !strcmp(line, ".file") ||
      !strcmp(line, ".loc"))
    return;
  if (!strcmp(line, ".align")) {
    int64_t n;
    if (!parse_integer(args, &n) || n <= 0)
      error("assembler: invalid alignment: %s", args);
    size_t aligned = (as->sections[as->section].len + (size_t)n - 1) /
                     (size_t)n * (size_t)n;
    emit_padding(as, aligned - as->sections[as->section].len);
    return;
  }
  if (!strcmp(line, ".zero")) {
    int64_t n;
    if (!parse_integer(args, &n) || n < 0)
      error("assembler: invalid .zero size: %s", args);
    emit_padding(as, (size_t)n);
    return;
  }
  if (!strcmp(line, ".byte")) {
    char *p = args;
    while (*p) {
      char *comma = strchr(p, ',');
      if (comma)
        *comma = '\0';
      int64_t n;
      if (!parse_integer(p, &n))
        error("assembler: invalid .byte value: %s", p);
      emit8(as, (uint8_t)n);
      if (!comma)
        break;
      p = comma + 1;
    }
    return;
  }
  if (!strcmp(line, ".quad")) {
    int64_t value;
    if (parse_integer(args, &value)) {
      emit_value(as, (uint64_t)value, 8);
      return;
    }
    int64_t addend = 0;
    char *symbol = parse_symbol_addend(as, args, &addend);
    add_fixup(as, symbol, 8, false, addend);
    return;
  }

  error("assembler: unsupported directive: %s", line);
}

static void process_statement(Assembler *as, char *statement) {
  statement = trim(statement);
  if (!*statement)
    return;

  char *colon = strchr(statement, ':');
  if (colon) {
    bool is_label = true;
    for (char *p = statement; p < colon; p++)
      if (isspace((unsigned char)*p))
        is_label = false;
    if (is_label) {
      *colon = '\0';
      char *name = statement;
      if (strlen(name) == 1 && name[0] >= '0' && name[0] <= '9') {
        int digit = name[0] - '0';
        int serial = ++as->numeric_labels[digit];
        name = numeric_label_name(digit, serial);
      }
      add_symbol(as, name);
      process_statement(as, colon + 1);
      return;
    }
  }

  if (*statement == '.') {
    emit_directive(as, statement);
    return;
  }
  emit_instruction(as, statement);
}

static void assemble_text(Assembler *as, char *text) {
  char *line = text;
  for (char *p = text;; p++) {
    if (*p == '#' || *p == '\n' || *p == '\0' || *p == ';') {
      char saved = *p;
      *p = '\0';
      process_statement(as, line);
      if (saved == '#' || saved == '\0')
        while (*p && *p != '\n')
          p++;
      if (!saved)
        break;
      line = p + 1;
    }
  }
}

static size_t align_up(size_t n, size_t align) {
  return (n + align - 1) & ~(align - 1);
}

static void write_u16(uint8_t *p, uint16_t n) {
  p[0] = (uint8_t)n;
  p[1] = (uint8_t)(n >> 8);
}

static void write_u32(uint8_t *p, uint32_t n) {
  for (int i = 0; i < 4; i++)
    p[i] = (uint8_t)(n >> (8 * i));
}

static void write_u64(uint8_t *p, uint64_t n) {
  for (int i = 0; i < 8; i++)
    p[i] = (uint8_t)(n >> (8 * i));
}

static uint64_t symbol_address(Assembler *as, AsmSymbol *sym,
                               uint64_t text_address, uint64_t data_address,
                               uint64_t bss_address) {
  uint64_t base = sym->section == ASM_TEXT ? text_address :
                  sym->section == ASM_DATA ? data_address : bss_address;
  return base + sym->offset;
}

static void resolve_fixups(Assembler *as, uint64_t text_address,
                           uint64_t data_address, uint64_t bss_address) {
  for (int i = 0; i < as->fixup_count; i++) {
    AsmFixup *fix = &as->fixups[i];
    AsmSymbol *sym = find_symbol(as, fix->symbol);
    if (!sym)
      error("assembler: undefined symbol: %s", fix->symbol);

    uint64_t target = symbol_address(as, sym, text_address, data_address,
                                     bss_address) + fix->addend;
    uint64_t place = (fix->section == ASM_TEXT ? text_address :
                      fix->section == ASM_DATA ? data_address : bss_address) +
                     fix->offset;
    int64_t value = fix->pc_relative
                    ? (int64_t)target - (int64_t)(place + fix->width)
                                     : (int64_t)target;
    if (fix->section == ASM_BSS)
      error("assembler: relocation in bss");
    uint8_t *dst = as->sections[fix->section].data + fix->offset;
    for (int b = 0; b < fix->width; b++)
      dst[b] = (uint8_t)((uint64_t)value >> (8 * b));
  }
}

static void write_executable(Assembler *as, char *output) {
  size_t text_size = as->sections[ASM_TEXT].len;
  size_t data_size = as->sections[ASM_DATA].len;
  size_t bss_size = as->sections[ASM_BSS].len;
  size_t text_offset = ASM_PAGE_SIZE;
  size_t data_offset = align_up(text_offset + text_size, ASM_PAGE_SIZE);
  uint64_t text_address = ASM_BASE;
  uint64_t data_address = ASM_BASE + data_offset - text_offset;
  uint64_t bss_address = bss_size
                         ? align_up(data_address + data_size, ASM_PAGE_SIZE)
                         : data_address + data_size;

  AsmSymbol *entry = find_symbol(as, "_start");
  if (!entry || entry->section != ASM_TEXT)
    error("assembler: missing _start entry point");
  resolve_fixups(as, text_address, data_address, bss_address);

  size_t file_size = data_offset + data_size;
  uint8_t *image = cc_calloc(file_size, 1);
  if (!image)
    error("assembler: out of memory creating executable");

  image[0] = 0x7f; image[1] = 'E'; image[2] = 'L'; image[3] = 'F';
  image[4] = 2;
  image[5] = 1;
  image[6] = 1;
  image[7] = 0x44;
  write_u16(image + 16, 2);
  write_u16(image + 18, 62);
  write_u32(image + 20, 1);
  write_u64(image + 24, symbol_address(as, entry, text_address, data_address,
                                       bss_address));
  write_u64(image + 32, 64);
  write_u16(image + 52, 64);
  write_u16(image + 54, 56);
  write_u16(image + 56, 2);

  uint8_t *text_phdr = image + 64;
  write_u32(text_phdr, 1);
  write_u32(text_phdr + 4, 5);
  write_u64(text_phdr + 8, text_offset);
  write_u64(text_phdr + 16, text_address);
  write_u64(text_phdr + 24, text_address);
  write_u64(text_phdr + 32, text_size);
  write_u64(text_phdr + 40, text_size);
  write_u64(text_phdr + 48, ASM_PAGE_SIZE);

  uint8_t *data_phdr = image + 120;
  write_u32(data_phdr, 1);
  write_u32(data_phdr + 4, 6);
  write_u64(data_phdr + 8, data_offset);
  write_u64(data_phdr + 16, data_address);
  write_u64(data_phdr + 24, data_address);
  write_u64(data_phdr + 32, data_size);
  write_u64(data_phdr + 40, bss_address - data_address + bss_size);
  write_u64(data_phdr + 48, ASM_PAGE_SIZE);

  memcpy(image + text_offset, as->sections[ASM_TEXT].data, text_size);
  if (data_size)
    memcpy(image + data_offset, as->sections[ASM_DATA].data, data_size);

  FILE *fp = fopen(output, "w");
  if (!fp)
    error("assembler: cannot create output file: %s", output);
  if (fwrite(image, 1, file_size, fp) != file_size) {
    fclose(fp);
    error("assembler: failed writing executable: %s", output);
  }
  if (fclose(fp) != 0)
    error("assembler: failed closing executable: %s", output);
}

void assemble_and_link(char *text, char *output) {
  Assembler as = {.section = ASM_TEXT};
  static char startup[] =
    ".text\n"
    ".globl _start\n"
    "_start:\n"
    "  call main\n"
    "  mov %eax, %esi\n"
    "  mov $1, %edi\n"
    "  mov $3, %eax\n"
    "  syscall\n"
    "  ud2\n";
  assemble_text(&as, startup);
  assemble_text(&as, text);
  write_executable(&as, output);
}
