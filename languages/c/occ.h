/*
 * occ: the Open400i C compiler.
 *
 * An original, small C compiler that turns C source into a static PPC64
 * big-endian ELFv2 executable for Open400i in one step: preprocessor,
 * parser and code generator are in this directory and the machine code is
 * written directly (no assembler or linker is needed). The whole program,
 * its own C library included, is compiled as one unit.
 *
 * The compiler is written in the plain C it accepts, using only the small
 * C library that Open400i programs get (see languages/c/lib), so the same
 * source builds a host compiler (for checks), a guest compiler built by a
 * cross compiler, and later the compiler compiled by itself.
 *
 * Files: occ.h (shared declarations), lex.c (tokens), pp.c (preprocessor),
 * parse.c (declarations, statements, expressions, types), gen.c (PPC64
 * code), main.c (driver and ELF output).
 */
#ifndef OCC_H
#define OCC_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Type Type;
typedef struct Token Token;
typedef struct Node Node;
typedef struct Obj Obj;
typedef struct Member Member;
typedef struct Reloc Reloc;
typedef struct File File;

/* ---- util ---- */
void *occ_alloc(size_t size); /* zeroed; inside a unit, freed by occ_unit_end */
void occ_unit_begin(void);
void occ_unit_pause(void);
void occ_unit_end(void);
char *occ_strndup(const char *text, size_t length);
char *occ_format(const char *format, ...);
void occ_fatal(const char *format, ...);
void error_at_token(Token *token, const char *format, ...);
void warn_at_token(Token *token, const char *format, ...);
char *read_whole_file(const char *path, size_t *length);
/* The bytes of a file as they are (no added newline); NULL if unreadable. */
unsigned char *read_binary_file(const char *path, size_t *length);
typedef struct {
    const char *name;
    const char *text;
    size_t length;
} OccBuiltin;
extern const OccBuiltin occ_builtins[];
extern const int occ_builtin_count;
const char *occ_builtin_file(const char *path, size_t *length);

/* A growing byte buffer. */
typedef struct {
    unsigned char *data;
    size_t length;
    size_t capacity;
} Buffer;
void buffer_put(Buffer *buffer, const void *bytes, size_t length);
void buffer_byte(Buffer *buffer, int byte);
void buffer_align(Buffer *buffer, size_t alignment);

/* ---- tokens ---- */
typedef enum {
    TK_IDENT,
    TK_PUNCT,
    TK_KEYWORD,
    TK_STR,
    TK_NUM,
    TK_PPNUM,
    TK_EOF,
} TokenKind;

struct File {
    char *name;
    char *contents;
    int number;
};

typedef struct Hideset Hideset;
struct Hideset {
    Hideset *next;
    char *name;
};

struct Token {
    TokenKind kind;
    Token *next;
    char *loc;          /* the token's text in its file */
    int len;
    int64_t val;        /* TK_NUM integer value */
    double fval;        /* TK_NUM floating value */
    Type *ty;           /* TK_NUM, TK_STR */
    char *str;          /* TK_STR contents (with the final NUL) */
    File *file;
    int line;
    int at_bol;         /* first token of a line */
    int has_space;      /* preceded by white space */
    Hideset *hideset;   /* macros not to expand again */
    Token *origin;      /* the macro use this token came from */
};

Token *tokenize_file(const char *path);
Token *tokenize_text(File *file);
File *new_file(const char *name, int number, char *contents);
int token_is(Token *token, const char *text);
Token *token_skip(Token *token, const char *text);
int token_consume(Token **rest, Token *token, const char *text);
void convert_keywords(Token *token);
void convert_pp_tokens(Token *token);
Token *copy_token(Token *token);
Token *new_eof(Token *token);
char *token_text(Token *token);

/* ---- preprocessor ---- */
Token *preprocess(Token *token);
void define_macro(const char *name, const char *body);
void add_include_path(const char *path);
extern char **include_paths;
extern int include_path_count;

/* ---- types ---- */
typedef enum {
    TY_VOID,
    TY_BOOL,
    TY_CHAR,
    TY_SHORT,
    TY_INT,
    TY_LONG,
    TY_FLOAT,
    TY_DOUBLE,
    TY_ENUM,
    TY_PTR,
    TY_FUNC,
    TY_ARRAY,
    TY_STRUCT,
    TY_UNION,
} TypeKind;

struct Type {
    TypeKind kind;
    int size;
    int align;
    int is_unsigned;
    Type *origin;       /* for typedef'd copies */
    Type *base;         /* pointer / array element */
    Token *name;        /* declarator name */
    Token *name_pos;
    int array_len;      /* -1: incomplete */
    Member *members;
    int is_flexible;
    int is_packed;
    Type *return_ty;
    Type *params;       /* linked through next */
    int is_variadic;
    int has_prototype;
    Type *next;
};

struct Member {
    Member *next;
    Type *ty;
    Token *tok;
    Token *name;
    int idx;
    int align;
    int offset;
    int is_bitfield;
    int bit_offset;
    int bit_width;
};

extern Type *ty_void, *ty_bool, *ty_char, *ty_short, *ty_int, *ty_long;
extern Type *ty_schar, *ty_uchar, *ty_ushort, *ty_uint, *ty_ulong;
extern Type *ty_float, *ty_double;

int is_integer(Type *ty);
int is_flonum(Type *ty);
int is_numeric(Type *ty);
int is_compatible(Type *a, Type *b);
Type *copy_type(Type *ty);
Type *pointer_to(Type *base);
Type *func_type(Type *return_ty);
Type *array_of(Type *base, int length);
Type *enum_type(void);
Type *struct_type(void);
void add_type(Node *node);

/* ---- syntax tree ---- */
typedef enum {
    ND_NULL_EXPR,
    ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD, ND_NEG,
    ND_BITAND, ND_BITOR, ND_BITXOR, ND_SHL, ND_SHR,
    ND_EQ, ND_NE, ND_LT, ND_LE,
    ND_ASSIGN, ND_COND, ND_COMMA, ND_MEMBER, ND_ADDR, ND_DEREF,
    ND_NOT, ND_BITNOT, ND_LOGAND, ND_LOGOR,
    ND_RETURN, ND_IF, ND_FOR, ND_DO, ND_SWITCH, ND_CASE, ND_BLOCK,
    ND_GOTO, ND_GOTO_EXPR, ND_LABEL, ND_LABEL_VAL, ND_FUNCALL,
    ND_EXPR_STMT, ND_STMT_EXPR, ND_VAR, ND_NUM, ND_CAST, ND_MEMZERO,
    ND_VA_START, ND_VA_ARG, ND_SYSCALL,
} NodeKind;

struct Node {
    NodeKind kind;
    Node *next;
    Type *ty;
    Token *tok;
    Node *lhs, *rhs;
    Node *cond, *then, *els, *init, *inc;
    char *brk_label, *cont_label;
    Node *body;
    Member *member;
    Type *func_ty;
    Node *args;
    Obj *ret_buffer;    /* struct results */
    char *label, *unique_label;
    Node *goto_next;
    Node *case_next, *default_case;
    int64_t begin, end; /* case ranges */
    Obj *var;
    int64_t val;
    double fval;
};

/* A pointer inside initialized data. */
struct Reloc {
    Reloc *next;
    int offset;
    char **label;
    int64_t addend;
};

struct Obj {
    Obj *next;
    char *name;
    Type *ty;
    Token *tok;
    int is_local;
    int align;
    int offset;         /* locals: from the frame pointer */
    int is_function;
    int is_definition;
    int is_static;
    int is_tentative;
    int is_used;
    /* globals */
    char *init_data;
    Reloc *rel;
    /* functions */
    Obj *params;
    Node *body;
    Obj *locals;
    Obj *va_area;
    int stack_size;
    int is_inline;
    int unit;           /* translation unit: statics are visible only in theirs */
    /* code generation */
    int address_known;
    uint64_t address;
    int symbol_index;
};

Obj *parse(Token *token);
Obj *find_global(const char *name);
/* Starts a new translation unit: a fresh file scope (statics, typedefs,
 * tags); external names are linked by name when the program is written. */
void parse_new_unit(void);
/* A fresh macro table for the next translation unit. */
void pp_new_unit(void);

/* ---- code generation: one object per translation unit ---- */
/*
 * An object holds atoms: one per function (text) or variable (data, or bss
 * when zero-filled). Relocations name their target; a name is looked up
 * among the atoms of the same object first (static names), then among the
 * external names of the whole program. link.c reads and writes objects
 * (OCCOBJ01) and libraries (OCCLIB01), keeps only the atoms the program
 * can reach, and writes the ELF program.
 */
enum { SEC_TEXT = 1, SEC_DATA = 2, SEC_BSS = 3 };
enum { REL_CALL = 0, REL_ADDR = 1, REL_DATA64 = 2 };
typedef struct {
    int kind;
    uint32_t offset;     /* in the atom: the bl, the lis of lis/ori, or 8 bytes */
    char *sym;
    int64_t addend;
} Rel;
typedef struct Atom Atom;
typedef struct ObjFile ObjFile;
struct Atom {
    char *name;
    int section;
    int is_local;        /* static */
    int is_common;       /* tentative external definition: merged at link */
    int align;
    uint64_t size;
    unsigned char *bytes;  /* NULL for bss */
    Rel *rels;
    int nrels, rels_cap;
    ObjFile *file;
    /* link time */
    int live;
    int replaced;        /* a common that lost to a stronger definition */
    uint64_t address;
};
struct ObjFile {
    char *name;
    Atom **atoms;
    int natoms, cap;
    void *index;         /* link.c: names of this object's atoms */
    ObjFile *next;
};
ObjFile *generate_unit(Obj *program, const char *unit_name);
ObjFile *generate_start(int use_entry, int use_exit);
ObjFile *persist_object(ObjFile *unit); /* a copy outside the unit's memory */
extern int occ_optimize;
extern int occ_trace_members; /* -t: print each library member the linker loads */

/* ---- link.c ---- */
void write_object(ObjFile *file, const char *path);
void write_library(const char *path, char **inputs, int count);
/* Adds a compiled unit, an object file or a library (by its magic). */
void link_add_unit(ObjFile *file);
void link_add_path(const char *path);
void link_program(const char *output_path);

#endif
