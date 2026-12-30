#include "../library/dogeio.h"
#include "../library/string.h"

#define BASE_ADDR   0x400000ULL
#define MAX_CODE    16384
#define MAX_LABELS  128
#define MAX_FIXUPS  256

typedef struct {
    char name[32];
    uint32_t offset;
} label_t;

typedef struct {
    char target[32];
    uint32_t patch_offset;
    uint32_t next_ip;
} fixup_t;

static uint8_t  code[MAX_CODE];
static uint32_t code_len = 0;

static label_t  labels[MAX_LABELS];
static int      label_count = 0;

static fixup_t  fixups[MAX_FIXUPS];
static int      fixup_count = 0;

// registers (for 64 bit)
static int parse_reg64(const char *s) {
    static const char *names[16] = {
        "rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi",
        "r8",  "r9",  "r10", "r11", "r12", "r13", "r14", "r15"
    };
    for (int i = 0; i < 16; i++) {
        if (strcmp(s, names[i]) == 0) return i;
    }
    return -1;
}

// parse some immediate operand.
// like mov rdi, 10
static int parse_imm(const char *s, int64_t *out) {
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    if (*s == '\0') return 0;

    uint64_t val = 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) return 0;
        while (*s) {
            char c = *s++;
            val <<= 4;
            if (c >= '0' && c <= '9') val |= (uint64_t)(c - '0');
            else if (c >= 'a' && c <= 'f') val |= (uint64_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') val |= (uint64_t)(c - 'A' + 10);
            else return 0;
        }
    } else if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        s += 2;
        if (!*s) return 0;
        while (*s == '0' || *s == '1') {
            val = (val << 1) | (uint64_t)(*s++ - '0');
        }
        if (*s) return 0;
    } else {
        while (*s >= '0' && *s <= '9') {
            val = val * 10 + (uint64_t)(*s++ - '0');
        }
        if (*s) return 0;
    }
    *out = neg ? -(int64_t)val : (int64_t)val;
    return 1;
}

// emit a 8 bit instruction
static void emit8(uint8_t b) {
    if (code_len < MAX_CODE) code[code_len++] = b;
}

// 32 bit
static void emit32(uint32_t v) {
    emit8(v & 0xFF); emit8((v >> 8) & 0xFF);
    emit8((v >> 16) & 0xFF); emit8((v >> 24) & 0xFF);
}

// 64 bit
static void emit64(uint64_t v) {
    emit32((uint32_t)(v & 0xFFFFFFFF));
    emit32((uint32_t)(v >> 32));
}

static void emit_rex_w(int reg, int rm) {
    uint8_t rex = 0x48;
    if (reg >= 8) rex |= 0x04;
    if (rm  >= 8) rex |= 0x01;
    emit8(rex);
}

// add a label that you can jump to
static void add_label(const char *name, uint32_t off) {
    if (label_count >= MAX_LABELS) return;
    strncpy(labels[label_count].name, name, 31);
    labels[label_count].name[31] = '\0';
    labels[label_count].offset = off;
    label_count++;
}

// find a label for stuff
static int find_label(const char *name, uint32_t *off) {
    for (int i = 0; i < label_count; i++) {
        if (strcmp(labels[i].name, name) == 0) {
            *off = labels[i].offset;
            return 1;
        }
    }
    return 0;
}

static void add_fixup(const char *target) {
    if (fixup_count >= MAX_FIXUPS) return;
    strncpy(fixups[fixup_count].target, target, 31);
    fixups[fixup_count].target[31] = '\0';
    fixups[fixup_count].patch_offset = code_len;
    fixups[fixup_count].next_ip = code_len + 4;
    fixup_count++;
    emit32(0);
}

// trim a bunch of useless stuff that leaves what we actually need and
// want like instructions and middle fingers.
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = '\0';
    }
    return s;
}

// assemble a line of code.
// simply parse the line of code and then emit the instruction
// to the file.
static int assemble_line(char *line, int line_num) {
    int in_str = 0;
    for (char *p = line; *p; p++) {
        if (*p == '"') in_str = !in_str;
        else if (*p == ';' && !in_str) { *p = '\0'; break; }
    }
    line = trim(line);
    if (!*line) return 0;

    char *colon = strchr(line, ':');
    if (colon && !in_str) {
        *colon = '\0';
        char *lbl = trim(line);
        if (*lbl) add_label(lbl, code_len);
        line = trim(colon + 1);
        if (!*line) return 0;
    }

    char *ops = line;
    while (*ops && *ops != ' ' && *ops != '\t') ops++;
    if (*ops) { *ops++ = '\0'; ops = trim(ops); }
    char *mnem = line;

    if (strcmp(mnem, "bits") == 0 || strcmp(mnem, "global") == 0 || strcmp(mnem, "section") == 0) {
        return 0;
    }

    if (strcmp(mnem, "db") == 0) {
        char *p = ops;
        while (*p) {
            while (*p == ' ' || *p == '\t' || *p == ',') p++;
            if (!*p) break;
            if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && *(p + 1)) {
                        p++;
                        if (*p == 'n') emit8('\n');
                        else if (*p == 'r') emit8('\r');
                        else if (*p == 't') emit8('\t');
                        else if (*p == '0') emit8('\0');
                        else emit8((uint8_t)*p);
                    } else {
                        emit8((uint8_t)*p);
                    }
                    p++;
                }
                if (*p == '"') p++;
            } else {
                char tok[32]; int ti = 0;
                while (*p && *p != ',' && ti < 31) tok[ti++] = *p++;
                tok[ti] = '\0';
                int64_t val = 0;
                if (!parse_imm(trim(tok), &val)) {
                    printf("line %d: invalid db byte '%s'\n", line_num, tok);
                    return -1;
                }
                emit8((uint8_t)(val & 0xFF));
            }
        }
        return 0;
    }

    if (strcmp(mnem, "nop") == 0)     { emit8(0x90); return 0; }
    if (strcmp(mnem, "ret") == 0)     { emit8(0xC3); return 0; }
    if (strcmp(mnem, "hlt") == 0)     { emit8(0xF4); return 0; }
    if (strcmp(mnem, "syscall") == 0) { emit8(0x0F); emit8(0x05); return 0; }

    if (strcmp(mnem, "push") == 0 || strcmp(mnem, "pop") == 0) {
        int r = parse_reg64(ops);
        if (r < 0) { printf("line %d: bad reg '%s'\n", line_num, ops); return -1; }
        if (r >= 8) emit8(0x41);
        emit8((strcmp(mnem, "push") == 0 ? 0x50 : 0x58) + (r & 7));
        return 0;
    }
    if (strcmp(mnem, "jmp") == 0)  { emit8(0xE9); add_fixup(ops); return 0; }
    if (strcmp(mnem, "call") == 0) { emit8(0xE8); add_fixup(ops); return 0; }
    if (strcmp(mnem, "je") == 0 || strcmp(mnem, "jz") == 0)   { emit8(0x0F); emit8(0x84); add_fixup(ops); return 0; }
    if (strcmp(mnem, "jne") == 0 || strcmp(mnem, "jnz") == 0) { emit8(0x0F); emit8(0x85); add_fixup(ops); return 0; }

    char *comma = strchr(ops, ',');
    if (!comma) {
        printf("line %d: unknown instruction '%s'\n", line_num, mnem);
        return -1;
    }
    *comma = '\0';
    char *dst_s = trim(ops);
    char *src_s = trim(comma + 1);
    int dst = parse_reg64(dst_s);
    if (dst < 0) { printf("line %d: bad dst reg '%s'\n", line_num, dst_s); return -1; }

    if (strcmp(mnem, "lea") == 0) {
        if (strncmp(src_s, "[rel ", 5) == 0) {
            char *lbl = src_s + 5;
            char *rb = strchr(lbl, ']');
            if (rb) *rb = '\0';
            lbl = trim(lbl);
            emit_rex_w(dst, 0);
            emit8(0x8D);
            emit8((uint8_t)(((dst & 7) << 3) | 0x05));
            add_fixup(lbl);
            return 0;
        }
        printf("line %d: lea only supports [rel label]\n", line_num);
        return -1;
    }

    int src = parse_reg64(src_s);
    int64_t imm = 0;

    if (strcmp(mnem, "mov") == 0) {
        if (src >= 0) {
            emit_rex_w(src, dst);
            emit8(0x89);
            emit8((uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
            return 0;
        }
        if (parse_imm(src_s, &imm)) {
            if (imm >= 0 && imm <= 0xFFFFFFFFLL) {
                if (dst >= 8) emit8(0x41);
                emit8(0xB8 + (dst & 7));
                emit32((uint32_t)imm);
            } else {
                emit_rex_w(0, dst);
                emit8(0xB8 + (dst & 7));
                emit64((uint64_t)imm);
            }
            return 0;
        }
    }

    int alu_op = -1;
    uint8_t reg_opcode = 0;
    if (strcmp(mnem, "add") == 0)      { alu_op = 0; reg_opcode = 0x01; }
    else if (strcmp(mnem, "sub") == 0) { alu_op = 5; reg_opcode = 0x29; }
    else if (strcmp(mnem, "xor") == 0) { alu_op = 6; reg_opcode = 0x31; }
    else if (strcmp(mnem, "cmp") == 0) { alu_op = 7; reg_opcode = 0x39; }

    if (alu_op >= 0) {
        if (src >= 0) {
            emit_rex_w(src, dst);
            emit8(reg_opcode);
            emit8((uint8_t)(0xC0 | ((src & 7) << 3) | (dst & 7)));
            return 0;
        }
        if (parse_imm(src_s, &imm)) {
            emit_rex_w(0, dst);
            if (imm >= -128 && imm <= 127) {
                emit8(0x83);
                emit8((uint8_t)(0xC0 | (alu_op << 3) | (dst & 7)));
                emit8((uint8_t)(imm & 0xFF));
            } else {
                emit8(0x81);
                emit8((uint8_t)(0xC0 | (alu_op << 3) | (dst & 7)));
                emit32((uint32_t)imm);
            }
            return 0;
        }
    }

    printf("line %d: unsupported operands '%s, %s'\n", line_num, dst_s, src_s);
    return -1;
}

static int write_elf64(const char *out_path, uint32_t entry_off) {
    static uint8_t elf[120 + MAX_CODE];
    memset(elf, 0, 120);

    uint64_t total_size = 120 + (uint64_t)code_len;
    uint64_t entry_vaddr = BASE_ADDR + 120 + entry_off;

    elf[0] = 0x7F; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2;
    elf[5] = 1;
    elf[6] = 1;
    *(uint16_t *)(elf + 16) = 2;
    *(uint16_t *)(elf + 18) = 0x3E;
    *(uint32_t *)(elf + 20) = 1;
    *(uint64_t *)(elf + 24) = entry_vaddr;
    *(uint64_t *)(elf + 32) = 64;
    *(uint16_t *)(elf + 52) = 64;
    *(uint16_t *)(elf + 54) = 56;
    *(uint16_t *)(elf + 56) = 1;

    uint8_t *ph = elf + 64;
    *(uint32_t *)(ph + 0)  = 1;
    *(uint32_t *)(ph + 4)  = 7;
    *(uint64_t *)(ph + 8)  = 0;
    *(uint64_t *)(ph + 16) = BASE_ADDR;
    *(uint64_t *)(ph + 24) = BASE_ADDR;
    *(uint64_t *)(ph + 32) = total_size;
    *(uint64_t *)(ph + 40) = total_size;
    *(uint64_t *)(ph + 48) = 0x1000;

    memcpy(elf + 120, code, code_len);

    fs.delete((char *)out_path);
    fs.create((char *)out_path);
    if (fs.write((char *)out_path, (char *)elf, (size_t)total_size) < 0) {
        return -1;
    }
    return 0;
}

void _start(int argc, char **argv) {
    char in_file[128]  = "/programs/test.asm";
    char out_file[128] = "/programs/test.elf";

    if (argc >= 2) strncpy(in_file, argv[1], sizeof(in_file) - 1);
    if (argc >= 3) strncpy(out_file, argv[2], sizeof(out_file) - 1);

    static char src[16384];
    memset(src, 0, sizeof(src));
    int n = fs.read(in_file, src, sizeof(src) - 1);
    if (n <= 0) {
        printf("tinyasm: cannot read %s\n", in_file);
        proccess.exit();
    }
    src[n] = '\0';

    int line_num = 1;
    int start = 0;
    for (int i = 0; i <= n; i++) {
        if (src[i] == '\n' || src[i] == '\0') {
            src[i] = '\0';
            if (assemble_line(src + start, line_num++) < 0) {
                proccess.exit();
            }
            start = i + 1;
        }
    }

    for (int i = 0; i < fixup_count; i++) {
        uint32_t target_off = 0;
        if (!find_label(fixups[i].target, &target_off)) {
            printf("tinyasm: undefined label '%s'\n", fixups[i].target);
            proccess.exit();
        }
        int32_t rel = (int32_t)target_off - (int32_t)fixups[i].next_ip;
        uint32_t p = fixups[i].patch_offset;
        code[p + 0] = rel & 0xFF;
        code[p + 1] = (rel >> 8) & 0xFF;
        code[p + 2] = (rel >> 16) & 0xFF;
        code[p + 3] = (rel >> 24) & 0xFF;
    }

    uint32_t entry_off = 0;
    find_label("_start", &entry_off);

    if (write_elf64(out_file, entry_off) < 0) {
        printf("tinyasm: failed to write %s\n", out_file);
        proccess.exit();
    }

    printf("Assembled %s -> %s (%u bytes code)\n", in_file, out_file, code_len);
    proccess.exit();
}
