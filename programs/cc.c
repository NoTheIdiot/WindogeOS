#include "cc/chibicc.h"
#include "../dogec/stdio.h"
#include "../dogec/dogeio.h"
#include "../dogec/string.h"

#define CC_TRACE(...) do { \
  fprintf(stderr, "[cc trace] "); \
  fprintf(stderr, __VA_ARGS__); \
  fprintf(stderr, "\n"); \
  fflush(stderr); \
} while (0)

void codegen(Obj *prog, FILE *out);

typedef enum {
  FILE_NONE, FILE_C, FILE_ASM, FILE_OBJ, FILE_AR, FILE_DSO,
} FileType;

StringArray include_paths;
bool opt_fcommon = true;
bool opt_fpic;

static FileType opt_x;
static StringArray opt_include;
static bool opt_E;
static bool opt_M;
static bool opt_MD;
static bool opt_MMD;
static bool opt_MP;
static bool opt_S;
static bool opt_c;
static bool opt_cc1;
static bool opt_static;
static bool opt_shared;
static char *opt_MF;
static char *opt_MT;
static char *opt_o;

static StringArray std_include_paths;

char *base_file;
static char *output_file;

static StringArray input_paths;

static void usage(int status) {
  fprintf(stderr, "cc [-S] [-o <path>] <file.c|file.s>\n");
  doge_exit();
}

static char *cc_dirname(const char *path) {
  if (!path || !*path)
    return ".";
  char *copy = cc_strdup(path);
  char *slash = strrchr(copy, '/');
  if (!slash)
    return ".";
  if (slash == copy) {
    copy[1] = '\0';
    return copy;
  }
  *slash = '\0';
  return copy;
}

static char *cc_basename(const char *path) {
  if (!path || !*path)
    return ".";
  char *copy = cc_strdup(path);
  size_t len = strlen(copy);
  while (len > 1 && copy[len - 1] == '/')
    copy[--len] = '\0';
  if (len == 1 && copy[0] == '/')
    return copy;
  char *slash = strrchr(copy, '/');
  return slash ? slash + 1 : copy;
}

static bool take_arg(char *arg) {
  char *x[] = {
    "-o", "-I", "-idirafter", "-include", "-x", "-MF", "-MT", "-Xlinker",
  };
  for (int i = 0; i < sizeof(x) / sizeof(*x); i++)
    if (!strcmp(arg, x[i]))
      return true;
  return false;
}

static void add_default_include_paths(char *argv0) {
  strarray_push(&include_paths, format("%s/include", cc_dirname(argv0)));
  strarray_push(&include_paths, "/programs/include");
  strarray_push(&include_paths, "/usr/local/include");
  strarray_push(&include_paths, "/usr/include/x86_64-linux-gnu");
  strarray_push(&include_paths, "/usr/include");

  for (int i = 0; i < include_paths.len; i++)
    strarray_push(&std_include_paths, include_paths.data[i]);
}

static void define(char *str) {
  char *eq = strchr(str, '=');
  if (eq)
    define_macro(cc_strndup(str, (size_t)(eq - str)), eq + 1);
  else
    define_macro(str, "1");
}

static FileType parse_opt_x(char *s) {
  if (!strcmp(s, "c"))
    return FILE_C;
  if (!strcmp(s, "assembler"))
    return FILE_ASM;
  if (!strcmp(s, "none"))
    return FILE_NONE;
  error("<command line>: unknown argument for -x: %s", s);
}

static char *quote_makefile(char *s) {
  char *buf = cc_calloc(1, strlen(s) * 2 + 1);

  for (int i = 0, j = 0; s[i]; i++) {
    switch (s[i]) {
    case '$':
      buf[j++] = '$';
      buf[j++] = '$';
      break;
    case '#':
      buf[j++] = '\\';
      buf[j++] = '#';
      break;
    case ' ':
    case '\t':
      for (int k = i - 1; k >= 0 && s[k] == '\\'; k--)
        buf[j++] = '\\';
      buf[j++] = '\\';
      buf[j++] = s[i];
      break;
    default:
      buf[j++] = s[i];
      break;
    }
  }
  return buf;
}

static void parse_args(int argc, char **argv) {
  for (int i = 1; i < argc; i++)
    if (take_arg(argv[i]))
      if (!argv[++i])
        usage(1);

  StringArray idirafter = {};

  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "-cc1")) {
      opt_cc1 = true;
      continue;
    }
    if (!strcmp(argv[i], "--help"))
      usage(0);
    if (!strcmp(argv[i], "-o")) {
      opt_o = argv[++i];
      continue;
    }
    if (!strncmp(argv[i], "-o", 2)) {
      opt_o = argv[i] + 2;
      continue;
    }
    if (!strcmp(argv[i], "-S")) {
      opt_S = true;
      continue;
    }
    if (!strcmp(argv[i], "-fcommon")) {
      opt_fcommon = true;
      continue;
    }
    if (!strcmp(argv[i], "-fno-common")) {
      opt_fcommon = false;
      continue;
    }
    if (!strcmp(argv[i], "-c")) {
      opt_c = true;
      continue;
    }
    if (!strcmp(argv[i], "-E")) {
      opt_E = true;
      continue;
    }
    if (!strncmp(argv[i], "-I", 2)) {
      strarray_push(&include_paths, argv[i] + 2);
      continue;
    }
    if (!strcmp(argv[i], "-D")) {
      define(argv[++i]);
      continue;
    }
    if (!strncmp(argv[i], "-D", 2)) {
      define(argv[i] + 2);
      continue;
    }
    if (!strcmp(argv[i], "-U")) {
      undef_macro(argv[++i]);
      continue;
    }
    if (!strncmp(argv[i], "-U", 2)) {
      undef_macro(argv[i] + 2);
      continue;
    }
    if (!strcmp(argv[i], "-include")) {
      strarray_push(&opt_include, argv[++i]);
      continue;
    }
    if (!strcmp(argv[i], "-x")) {
      opt_x = parse_opt_x(argv[++i]);
      continue;
    }
    if (!strncmp(argv[i], "-x", 2)) {
      opt_x = parse_opt_x(argv[i] + 2);
      continue;
    }
    if (!strncmp(argv[i], "-l", 2) || !strncmp(argv[i], "-Wl,", 4)) {
      strarray_push(&input_paths, argv[i]);
      continue;
    }
    if (!strcmp(argv[i], "-Xlinker")) {
      i++;
      continue;
    }
    if (!strcmp(argv[i], "-s"))
      continue;
    if (!strcmp(argv[i], "-M")) {
      opt_M = true;
      continue;
    }
    if (!strcmp(argv[i], "-MF")) {
      opt_MF = argv[++i];
      continue;
    }
    if (!strcmp(argv[i], "-MP")) {
      opt_MP = true;
      continue;
    }
    if (!strcmp(argv[i], "-MT")) {
      opt_MT = opt_MT ? format("%s %s", opt_MT, argv[++i]) : argv[++i];
      continue;
    }
    if (!strcmp(argv[i], "-MD")) {
      opt_MD = true;
      continue;
    }
    if (!strcmp(argv[i], "-MQ")) {
      char *q = quote_makefile(argv[++i]);
      opt_MT = opt_MT ? format("%s %s", opt_MT, q) : q;
      continue;
    }
    if (!strcmp(argv[i], "-MMD")) {
      opt_MD = opt_MMD = true;
      continue;
    }
    if (!strcmp(argv[i], "-fpic") || !strcmp(argv[i], "-fPIC")) {
      opt_fpic = true;
      continue;
    }
    if (!strcmp(argv[i], "-cc1-input")) {
      base_file = argv[++i];
      continue;
    }
    if (!strcmp(argv[i], "-cc1-output")) {
      output_file = argv[++i];
      continue;
    }
    if (!strcmp(argv[i], "-idirafter")) {
      strarray_push(&idirafter, argv[++i]);
      continue;
    }
    if (!strcmp(argv[i], "-static")) {
      opt_static = true;
      continue;
    }
    if (!strcmp(argv[i], "-shared")) {
      opt_shared = true;
      continue;
    }
    if (!strcmp(argv[i], "-L")) {
      i++;
      continue;
    }
    if (!strncmp(argv[i], "-L", 2))
      continue;
    if (!strcmp(argv[i], "-hashmap-test")) {
      hashmap_test();
      doge_exit();
    }
    if (!strncmp(argv[i], "-O", 2) ||
        !strncmp(argv[i], "-W", 2) ||
        !strncmp(argv[i], "-g", 2) ||
        !strncmp(argv[i], "-std=", 5) ||
        !strcmp(argv[i], "-ffreestanding") ||
        !strcmp(argv[i], "-fno-builtin") ||
        !strcmp(argv[i], "-fno-omit-frame-pointer") ||
        !strcmp(argv[i], "-fno-stack-protector") ||
        !strcmp(argv[i], "-fno-strict-aliasing") ||
        !strcmp(argv[i], "-m64") ||
        !strcmp(argv[i], "-mno-red-zone") ||
        !strcmp(argv[i], "-w"))
      continue;

    if (argv[i][0] == '-' && argv[i][1] != '\0')
      error("unknown argument: %s", argv[i]);

    strarray_push(&input_paths, argv[i]);
  }

  for (int i = 0; i < idirafter.len; i++)
    strarray_push(&include_paths, idirafter.data[i]);

  if (input_paths.len == 0)
    error("no input files");

  if (opt_E)
    opt_x = FILE_C;
}

static FILE *open_file(char *path) {
  if (!path || strcmp(path, "-") == 0)
    return stdout;

  FILE *out = fopen(path, "w");
  if (!out)
    error("cannot open output file: %s", path);
  return out;
}

static bool endswith(char *p, char *q) {
  int len1 = strlen(p);
  int len2 = strlen(q);
  return (len1 >= len2) && !strcmp(p + len1 - len2, q);
}

static char *replace_extn(char *tmpl, char *extn) {
  char *filename = cc_basename(tmpl);
  char *dot = strrchr(filename, '.');
  if (dot)
    *dot = '\0';
  return format("%s%s", filename, extn);
}

static void print_tokens(Token *tok) {
  FILE *out = open_file(opt_o ? opt_o : "-");

  int line = 1;
  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (line > 1 && tok->at_bol)
      fprintf(out, "\n");
    if (tok->has_space && !tok->at_bol)
      fprintf(out, " ");
    fprintf(out, "%.*s", tok->len, tok->loc);
    line++;
  }
  fprintf(out, "\n");
}

static bool in_std_include_path(char *path) {
  for (int i = 0; i < std_include_paths.len; i++) {
    char *dir = std_include_paths.data[i];
    int len = strlen(dir);
    if (strncmp(dir, path, len) == 0 && path[len] == '/')
      return true;
  }
  return false;
}

static void print_dependencies(void) {
  char *path;
  if (opt_MF)
    path = opt_MF;
  else if (opt_MD)
    path = replace_extn(opt_o ? opt_o : base_file, ".d");
  else if (opt_o)
    path = opt_o;
  else
    path = "-";

  FILE *out = open_file(path);
  if (opt_MT)
    fprintf(out, "%s:", opt_MT);
  else
    fprintf(out, "%s:", quote_makefile(replace_extn(base_file, ".o")));

  File **files = get_input_files();

  for (int i = 0; files[i]; i++) {
    if (opt_MMD && in_std_include_path(files[i]->name))
      continue;
    fprintf(out, " \\\n  %s", files[i]->name);
  }

  fprintf(out, "\n\n");

  if (opt_MP) {
    for (int i = 1; files[i]; i++) {
      if (opt_MMD && in_std_include_path(files[i]->name))
        continue;
      fprintf(out, "%s:\n\n", quote_makefile(files[i]->name));
    }
  }
}

static Token *must_tokenize_file(char *path) {
  CC_TRACE("tokenize begin: %s", path);
  Token *tok = tokenize_file(path);
  if (!tok)
    error("cannot open file: %s", path);
  int count = 0;
  for (Token *t = tok; t && t->kind != TK_EOF; t = t->next)
    count++;
  CC_TRACE("tokenize complete: %s (%d tokens)", path, count);
  return tok;
}

static Token *append_tokens(Token *tok1, Token *tok2) {
  if (!tok1 || tok1->kind == TK_EOF)
    return tok2;

  Token *t = tok1;
  while (t->next->kind != TK_EOF)
    t = t->next;
  t->next = tok2;
  return tok1;
}

static char *generate_assembly(bool include_runtime) {
  CC_TRACE("assembly generation begin: input=%s runtime=%d",
           base_file ? base_file : "(unset)", include_runtime);
  Token *tok = NULL;

  for (int i = 0; i < opt_include.len; i++) {
    char *incl = opt_include.data[i];
    char *path = fs_exists(incl) ? incl : search_include_paths(incl);
    if (!path)
      error("-include: %s: not found", incl);
    CC_TRACE("adding forced include: %s", path);
    tok = append_tokens(tok, must_tokenize_file(path));
  }

  tok = append_tokens(tok, must_tokenize_file(base_file));
  if (include_runtime) {
    CC_TRACE("adding runtime source: /programs/libc/libc.c");
    tok = append_tokens(tok, must_tokenize_file("/programs/libc/libc.c"));
  }
  CC_TRACE("preprocessing begin: %s", base_file);
  tok = preprocess(tok);
  CC_TRACE("preprocessing complete: %s", base_file);

  if (opt_M || opt_MD) {
    CC_TRACE("writing dependency output");
    print_dependencies();
    if (opt_M)
      return NULL;
  }

  if (opt_E) {
    CC_TRACE("writing preprocessor output");
    print_tokens(tok);
    return NULL;
  }

  CC_TRACE("parsing begin: %s", base_file);
  Obj *prog = parse(tok);
  CC_TRACE("parsing complete: %s", base_file);
  char *assembly;
  size_t assembly_size;
  FILE *out = open_memstream(&assembly, &assembly_size);
  if (!out)
    error("cannot allocate assembly output buffer");
  CC_TRACE("code generation begin: %s", base_file);
  codegen(prog, out);
  if (fclose(out) != 0)
    error("failed writing assembly output buffer");
  CC_TRACE("code generation complete: %s (%llu bytes)", base_file,
           (unsigned long long)assembly_size);
  return assembly;
}

static void cc1(void) {
  CC_TRACE("cc1 begin: input=%s output=%s",
           base_file ? base_file : "(unset)",
           output_file ? output_file : "(unset)");
  char *assembly = generate_assembly(false);
  if (!assembly)
    return;
  CC_TRACE("opening assembly output: %s", output_file);
  FILE *out = open_file(output_file);
  if (fputs(assembly, out) == EOF) {
    fclose(out);
    error("cannot write output file: %s", output_file);
  }
  if (fclose(out) != 0)
    error("cannot close output file: %s", output_file);
  CC_TRACE("cc1 complete: %s", output_file);
}

static FileType get_file_type(char *filename) {
  if (opt_x != FILE_NONE)
    return opt_x;
  if (endswith(filename, ".a"))
    return FILE_AR;
  if (endswith(filename, ".so"))
    return FILE_DSO;
  if (endswith(filename, ".o"))
    return FILE_OBJ;
  if (endswith(filename, ".c"))
    return FILE_C;
  if (endswith(filename, ".s"))
    return FILE_ASM;

  error("<command line>: unknown file extension: %s", filename);
}

void _start(int argc, char **argv) {
  CC_TRACE("compiler entry: argc=%d argv0=%s",
           argc, argc > 0 && argv[0] ? argv[0] : "(unset)");
  CC_TRACE("initializing built-in macros");
  init_macros();
  CC_TRACE("built-in macros initialized");
  parse_args(argc, argv);
  CC_TRACE("arguments parsed: input_count=%d output=%s",
           input_paths.len, opt_o ? opt_o : "(default)");

  if (opt_cc1) {
    add_default_include_paths(argv[0]);
    cc1();
    doge_exit();
  }

  if (opt_c)
    error("-c object output is not supported yet; use -S or link an executable");
  if (opt_shared)
    error("shared libraries are not supported by the built-in linker");

  char *source = NULL;
  FileType source_type = FILE_NONE;
  for (int i = 0; i < input_paths.len; i++) {
    char *input = input_paths.data[i];
    if (!strncmp(input, "-l", 2) || !strncmp(input, "-Wl,", 4))
      error("external linker options are not supported by the built-in linker: %s",
            input);
    FileType type = get_file_type(input);
    if (type == FILE_C || type == FILE_ASM) {
      if (source)
        error("the built-in linker currently accepts one source file");
      source = input;
      source_type = type;
    } else {
      error("the built-in linker does not accept this input type: %s", input);
    }
  }

  if (!source)
    error("no C or assembly input file");
  CC_TRACE("selected source: %s type=%d", source, source_type);

  if (source_type == FILE_C) {
    base_file = source;
    add_default_include_paths(argv[0]);
    if (opt_S || opt_E || opt_M || opt_MD) {
      output_file = opt_o ? opt_o : replace_extn(source, ".s");
      CC_TRACE("C compile to assembly mode: output=%s", output_file);
      cc1();
    } else {
      char *assembly = generate_assembly(true);
      if (assembly) {
        CC_TRACE("assembly and link begin: output=%s",
                 opt_o ? opt_o : "a.out");
        assemble_and_link(assembly, opt_o ? opt_o : "a.out");
        CC_TRACE("assembly and link complete");
      }
    }
  } else if (source_type == FILE_ASM) {
    CC_TRACE("assembly source loading begin: %s", source);
    FILE *in = fopen(source, "r");
    if (!in)
      error("cannot open assembly source: %s", source);
    char *assembly;
    size_t assembly_size;
    FILE *mem = open_memstream(&assembly, &assembly_size);
    if (!mem)
      error("cannot allocate assembly input buffer");
    char chunk[1024];
    for (;;) {
      size_t n = fread(chunk, 1, sizeof(chunk), in);
      if (!n)
        break;
      if (fwrite(chunk, 1, n, mem) != n)
        error("failed reading assembly source: %s", source);
    }
    fclose(in);
    fclose(mem);
    CC_TRACE("assembly source loaded: %s (%llu bytes)", source,
             (unsigned long long)assembly_size);
    assemble_and_link(assembly, opt_o ? opt_o : "a.out");
  }

  CC_TRACE("compiler exiting successfully");
  doge_exit();
}