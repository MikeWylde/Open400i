/*
 * occ driver.
 *
 *   occ [-o OUTPUT] [-B BASE] [-I DIR] [-D NAME[=VALUE]] [-nostdlib] FILE...
 *   occ -c [-o OBJECT] [-I DIR] [-D NAME[=VALUE]] FILE.c...
 *   occ -a -o LIBRARY.a OBJECT.o...
 *   occ -E FILE.c...
 *
 * Compiles the C library (BASE/lib/libc.c, unless -nostdlib) and the given
 * sources, adds the given objects (.o) and the members of libraries (.a)
 * that the program needs, and writes a PPC64 ELF executable for Open400i
 * (default a.out). Only the functions and variables the program can reach
 * are kept. -c writes one object per source instead; -a collects objects
 * into a library; -E prints the preprocessed tokens. BASE holds include/
 * and lib/ (default: the directory given at build time, OCC_BASE). Each
 * source is its own translation unit; external names are linked by name.
 * -t prints each library member the linker takes.
 */
#include "occ.h"

#ifndef OCC_BASE
#define OCC_BASE "languages/c"
#endif

static void apply_defines(char **defines, int count)
{
    for (int i = 0; i < count; i++) {
        char *eq = strchr(defines[i], '=');
        if (eq) define_macro(occ_strndup(defines[i], (size_t)(eq - defines[i])), eq + 1);
        else define_macro(defines[i], "1");
    }
}

static void print_tokens(Token *tok)
{
    int line = 1;
    for (; tok->kind != TK_EOF; tok = tok->next) {
        if (line > 1 && tok->at_bol) printf("\n");
        if (tok->has_space && !tok->at_bol) printf(" ");
        printf("%.*s", tok->len, tok->loc);
        line++;
    }
    printf("\n");
}

/*
 * An argument naming a file that ends in ".lst" is replaced by the words of
 * that file (separated by spaces or new lines): a list of sources and
 * options, so CRTBNDC SRCSTMF(prog.lst) can build a program of many files.
 */
static int ends_with(const char *text, const char *tail)
{
    size_t a = strlen(text), b = strlen(tail);
    return a >= b && strcmp(text + a - b, tail) == 0;
}

static char **expand_lists(int *argc, char **argv)
{
    int capacity = *argc + 1;
    char **out = occ_alloc(sizeof(char *) * (size_t)capacity);
    int count = 0;
    for (int i = 0; i < *argc; i++) {
        if (i == 0 || argv[i][0] == '-' || !ends_with(argv[i], ".lst") ||
            (i > 0 && !strcmp(argv[i - 1], "-o"))) {
            if (count + 1 >= capacity) {
                char **bigger = occ_alloc(sizeof(char *) * (size_t)(capacity * 2));
                memcpy(bigger, out, sizeof(char *) * (size_t)count);
                out = bigger;
                capacity *= 2;
            }
            out[count++] = argv[i];
            continue;
        }
        char *text = read_whole_file(argv[i], NULL);
        if (!text) occ_fatal("cannot open %s", argv[i]);
        for (char *p = text; *p;) {
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
            if (!*p) break;
            char *start = p;
            while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
            if (count + 1 >= capacity) {
                char **bigger = occ_alloc(sizeof(char *) * (size_t)(capacity * 2));
                memcpy(bigger, out, sizeof(char *) * (size_t)count);
                out = bigger;
                capacity *= 2;
            }
            out[count++] = occ_strndup(start, (size_t)(p - start));
        }
    }
    out[count] = NULL;
    *argc = count;
    return out;
}

static ObjFile *compile_unit(const char *path, char **defines, int define_count)
{
    occ_unit_begin();
    pp_new_unit();
    apply_defines(defines, define_count);
    Token *tok = tokenize_file((char *)path);
    if (!tok) occ_fatal("cannot open %s", path);
    tok = preprocess(tok);
    parse_new_unit();
    ObjFile *unit = generate_unit(parse(tok), path);
    occ_unit_pause();
    ObjFile *kept = persist_object(unit);
    occ_unit_end();
    return kept;
}

/* name.c -> name.o */
static char *object_name(const char *source)
{
    size_t n = strlen(source);
    if (n > 2 && source[n - 2] == '.' && source[n - 1] == 'c')
        return occ_format("%.*s.o", (int)(n - 2), source);
    return occ_format("%s.o", source);
}

int main(int argc, char **argv)
{
    argv = expand_lists(&argc, argv);
    const char *output = NULL;
    const char *base = OCC_BASE;
    int nostdlib = 0;
    int preprocess_only = 0;
    int compile_only = 0;
    int make_library = 0;
    char **inputs = occ_alloc(sizeof(char *) * (size_t)(argc + 1));
    int input_count = 0;
    char **defines = occ_alloc(sizeof(char *) * (size_t)(argc + 1));
    int define_count = 0;
    char **user_includes = occ_alloc(sizeof(char *) * (size_t)(argc + 1));
    int user_include_count = 0;

    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        if (!strcmp(arg, "-o") && i + 1 < argc) output = argv[++i];
        else if (!strncmp(arg, "-o", 2) && arg[2]) output = arg + 2;
        else if (!strcmp(arg, "-B") && i + 1 < argc) base = argv[++i];
        else if (!strcmp(arg, "-I") && i + 1 < argc) user_includes[user_include_count++] = argv[++i];
        else if (!strncmp(arg, "-I", 2) && arg[2]) user_includes[user_include_count++] = arg + 2;
        else if (!strcmp(arg, "-D") && i + 1 < argc) defines[define_count++] = argv[++i];
        else if (!strncmp(arg, "-D", 2) && arg[2]) defines[define_count++] = arg + 2;
        else if (!strcmp(arg, "-E")) preprocess_only = 1;
        else if (!strcmp(arg, "-c")) compile_only = 1;
        else if (!strcmp(arg, "-a")) make_library = 1;
        else if (!strcmp(arg, "-nostdlib")) nostdlib = 1;
        else if (!strcmp(arg, "-t")) occ_trace_members = 1;
        else if (!strcmp(arg, "-O") || !strcmp(arg, "-O1") || !strcmp(arg, "-O2")) occ_optimize = 1;
        else if (arg[0] == '-' && arg[1]) occ_fatal("unknown option %s", arg);
        else inputs[input_count++] = arg;
    }
    if (input_count == 0)
        occ_fatal("no input files (occ [-c | -a] [-o OUTPUT] [-I DIR] [-D NAME[=VALUE]] FILE...)");

    if (make_library) {
        if (!output) occ_fatal("-a needs -o LIBRARY");
        write_library(output, inputs, input_count);
        return 0;
    }
    for (int i = 0; i < user_include_count; i++) add_include_path(user_includes[i]);
    add_include_path(occ_format("%s/include", base));
    if (preprocess_only) {
        for (int i = 0; i < input_count; i++) {
            pp_new_unit();
            apply_defines(defines, define_count);
            Token *tok = tokenize_file(inputs[i]);
            if (!tok) occ_fatal("cannot open %s", inputs[i]);
            print_tokens(preprocess(tok));
        }
        return 0;
    }
    if (compile_only) {
        if (output && input_count > 1) occ_fatal("-c with -o takes one source file");
        for (int i = 0; i < input_count; i++)
            write_object(compile_unit(inputs[i], defines, define_count),
                         output ? output : object_name(inputs[i]));
        return 0;
    }

    /* Each source file, and the C library first, is its own translation
     * unit; objects (.o) and libraries (.a) are added as they are. */
    if (!nostdlib) link_add_unit(compile_unit(occ_format("%s/lib/libc.c", base), defines, define_count));
    for (int i = 0; i < input_count; i++) {
        size_t n = strlen(inputs[i]);
        if (n > 2 && inputs[i][n - 2] == '.' && (inputs[i][n - 1] == 'o' || inputs[i][n - 1] == 'a'))
            link_add_path(inputs[i]);
        else
            link_add_unit(compile_unit(inputs[i], defines, define_count));
    }
    link_program(output ? output : "a.out");
    return 0;
}
