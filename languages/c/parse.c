/*
 * occ: parser. Recursive descent over the preprocessed tokens; builds typed
 * syntax trees for functions and the bytes (plus relocations) of global
 * variables. The grammar follows C11 with a few GNU extensions that real
 * code needs (statement expressions, case ranges, __attribute__ skipped,
 * typeof, ", ## __VA_ARGS__" in the preprocessor).
 */
#include "occ.h"

/* ---- a small string-keyed hash map ---- */
typedef struct {
    char *key;
    int keylen;
    void *val;
} MapEntry;

typedef struct {
    MapEntry *buckets;
    int capacity;
    int used;
} Map;

static unsigned map_hash(const char *key, int keylen)
{
    unsigned h = 2166136261u;
    for (int i = 0; i < keylen; i++) h = (h ^ (unsigned char)key[i]) * 16777619u;
    return h;
}

static void map_put2(Map *map, char *key, int keylen, void *val);

static void map_rehash(Map *map)
{
    Map bigger = {0};
    bigger.capacity = map->capacity ? map->capacity * 2 : 16;
    bigger.buckets = occ_alloc(sizeof(MapEntry) * (size_t)bigger.capacity);
    for (int i = 0; i < map->capacity; i++)
        if (map->buckets[i].key) map_put2(&bigger, map->buckets[i].key, map->buckets[i].keylen, map->buckets[i].val);
    *map = bigger;
}

static void map_put2(Map *map, char *key, int keylen, void *val)
{
    if (map->used * 2 >= map->capacity) map_rehash(map);
    unsigned h = map_hash(key, keylen);
    for (int i = 0;; i++) {
        MapEntry *e = &map->buckets[(h + (unsigned)i) % (unsigned)map->capacity];
        if (e->key == NULL) {
            e->key = key;
            e->keylen = keylen;
            e->val = val;
            map->used++;
            return;
        }
        if (e->keylen == keylen && memcmp(e->key, key, (size_t)keylen) == 0) {
            e->val = val;
            return;
        }
    }
}

static void *map_get2(Map *map, const char *key, int keylen)
{
    if (map->capacity == 0) return NULL;
    unsigned h = map_hash(key, keylen);
    for (int i = 0; i < map->capacity; i++) {
        MapEntry *e = &map->buckets[(h + (unsigned)i) % (unsigned)map->capacity];
        if (e->key == NULL) return NULL;
        if (e->keylen == keylen && memcmp(e->key, key, (size_t)keylen) == 0) return e->val;
    }
    return NULL;
}

/* ---- scopes ---- */
typedef struct {
    Obj *var;
    Type *type_def;
    Type *enum_ty;
    int enum_val;
} VarScope;

typedef struct Scope Scope;
struct Scope {
    Scope *next;
    Map vars;
    Map tags;
};

typedef struct {
    int is_typedef;
    int is_static;
    int is_extern;
    int is_inline;
    int align;
} VarAttr;

typedef struct Initializer Initializer;
struct Initializer {
    Initializer *next;
    Type *ty;
    Token *tok;
    int is_flexible;
    Node *expr;
    Initializer **children;
    Member *mem;
};

typedef struct InitDesg InitDesg;
struct InitDesg {
    InitDesg *next;
    int idx;
    Member *member;
    Obj *var;
};

static Obj *locals;
static Obj *globals;
static Scope *scope;
static Obj *current_fn;
static Node *gotos;
static Node *labels;
static char *brk_label;
static char *cont_label;
static Node *current_switch;
static Map global_names;

static Scope global_scope_storage;
static int current_unit;

void parse_new_unit(void)
{
    memset(&global_scope_storage, 0, sizeof(global_scope_storage));
    memset(&global_names, 0, sizeof(global_names));
    globals = NULL; /* parse() returns this unit's globals only */
    current_unit++;
}

static int is_typename(Token *tok);
static Type *declspec(Token **rest, Token *tok, VarAttr *attr);
static Type *typename_(Token **rest, Token *tok);
static Type *enum_specifier(Token **rest, Token *tok);
static Type *typeof_specifier(Token **rest, Token *tok);
static Type *type_suffix(Token **rest, Token *tok, Type *ty);
static Type *declarator(Token **rest, Token *tok, Type *ty);
static Node *declaration(Token **rest, Token *tok, Type *basety, VarAttr *attr);
static void initializer2(Token **rest, Token *tok, Initializer *init);
static Initializer *initializer(Token **rest, Token *tok, Type *ty, Type **new_ty);
static Node *lvar_initializer(Token **rest, Token *tok, Obj *var);
static void gvar_initializer(Token **rest, Token *tok, Obj *var);
static Node *compound_stmt(Token **rest, Token *tok);
static Node *stmt(Token **rest, Token *tok);
static Node *expr_stmt(Token **rest, Token *tok);
static Node *expr(Token **rest, Token *tok);
static int64_t eval(Node *node);
static int64_t eval2(Node *node, char ***label);
static int64_t eval_rval(Node *node, char ***label);
static int is_const_expr(Node *node);
static Node *assign(Token **rest, Token *tok);
static Node *logor(Token **rest, Token *tok);
static double eval_double(Node *node);
static Node *conditional(Token **rest, Token *tok);
static Node *logand(Token **rest, Token *tok);
static Node *bitor_(Token **rest, Token *tok);
static Node *bitxor_(Token **rest, Token *tok);
static Node *bitand_(Token **rest, Token *tok);
static Node *equality(Token **rest, Token *tok);
static Node *relational(Token **rest, Token *tok);
static Node *shift(Token **rest, Token *tok);
static Node *add(Token **rest, Token *tok);
static Node *new_add(Node *lhs, Node *rhs, Token *tok);
static Node *new_sub(Node *lhs, Node *rhs, Token *tok);
static Node *mul(Token **rest, Token *tok);
static Node *cast(Token **rest, Token *tok);
static Member *get_struct_member(Type *ty, Token *tok);
static Type *struct_decl(Token **rest, Token *tok);
static Type *union_decl(Token **rest, Token *tok);
static Node *postfix(Token **rest, Token *tok);
static Node *funcall(Token **rest, Token *tok, Node *node);
static Node *unary(Token **rest, Token *tok);
static Node *primary(Token **rest, Token *tok);
static Token *parse_typedef(Token *tok, Type *basety);
static int is_function(Token *tok);
static Token *function(Token *tok, Type *basety, VarAttr *attr);
static Token *global_variable(Token *tok, Type *basety, VarAttr *attr);

static int align_to(int n, int align)
{
    return (n + align - 1) / align * align;
}

static void enter_scope(void)
{
    Scope *sc = occ_alloc(sizeof(Scope));
    sc->next = scope;
    scope = sc;
}

static void leave_scope(void)
{
    scope = scope->next;
}

static VarScope *find_var(Token *tok)
{
    for (Scope *sc = scope; sc; sc = sc->next) {
        VarScope *sc2 = map_get2(&sc->vars, tok->loc, tok->len);
        if (sc2) return sc2;
    }
    return NULL;
}

static Type *find_tag(Token *tok)
{
    for (Scope *sc = scope; sc; sc = sc->next) {
        Type *ty = map_get2(&sc->tags, tok->loc, tok->len);
        if (ty) return ty;
    }
    return NULL;
}

static Node *new_node(NodeKind kind, Token *tok)
{
    Node *node = occ_alloc(sizeof(Node));
    node->kind = kind;
    node->tok = tok;
    return node;
}

static Node *new_binary(NodeKind kind, Node *lhs, Node *rhs, Token *tok)
{
    Node *node = new_node(kind, tok);
    node->lhs = lhs;
    node->rhs = rhs;
    return node;
}

static Node *new_unary(NodeKind kind, Node *expr, Token *tok)
{
    Node *node = new_node(kind, tok);
    node->lhs = expr;
    return node;
}

static Node *new_num(int64_t val, Token *tok)
{
    Node *node = new_node(ND_NUM, tok);
    node->val = val;
    return node;
}

static Node *new_long(int64_t val, Token *tok)
{
    Node *node = new_node(ND_NUM, tok);
    node->val = val;
    node->ty = ty_long;
    return node;
}

static Node *new_ulong(int64_t val, Token *tok)
{
    Node *node = new_node(ND_NUM, tok);
    node->val = val;
    node->ty = ty_ulong;
    return node;
}

static Node *new_var_node(Obj *var, Token *tok)
{
    Node *node = new_node(ND_VAR, tok);
    node->var = var;
    return node;
}

Node *new_cast(Node *expr, Type *ty)
{
    add_type(expr);
    Node *node = occ_alloc(sizeof(Node));
    node->kind = ND_CAST;
    node->tok = expr->tok;
    node->lhs = expr;
    node->ty = copy_type(ty);
    return node;
}

static VarScope *push_scope(char *name)
{
    VarScope *sc = occ_alloc(sizeof(VarScope));
    map_put2(&scope->vars, name, (int)strlen(name), sc);
    return sc;
}

static Initializer *new_initializer(Type *ty, int is_flexible)
{
    Initializer *init = occ_alloc(sizeof(Initializer));
    init->ty = ty;
    if (ty->kind == TY_ARRAY) {
        if (is_flexible && ty->size == 0 && ty->array_len < 0) {
            init->is_flexible = 1;
            return init;
        }
        init->children = occ_alloc(sizeof(Initializer *) * (size_t)(ty->array_len > 0 ? ty->array_len : 1));
        for (int i = 0; i < ty->array_len; i++) init->children[i] = new_initializer(ty->base, 0);
        return init;
    }
    if (ty->kind == TY_STRUCT || ty->kind == TY_UNION) {
        int len = 0;
        for (Member *mem = ty->members; mem; mem = mem->next) len++;
        init->children = occ_alloc(sizeof(Initializer *) * (size_t)(len ? len : 1));
        for (Member *mem = ty->members; mem; mem = mem->next) {
            if (is_flexible && ty->is_flexible && !mem->next) {
                Initializer *child = occ_alloc(sizeof(Initializer));
                child->ty = mem->ty;
                child->is_flexible = 1;
                init->children[mem->idx] = child;
            } else {
                init->children[mem->idx] = new_initializer(mem->ty, 0);
            }
        }
        return init;
    }
    return init;
}

static Obj *new_var(char *name, Type *ty)
{
    Obj *var = occ_alloc(sizeof(Obj));
    var->name = name;
    var->ty = ty;
    var->align = ty->align;
    var->unit = current_unit;
    push_scope(name)->var = var;
    return var;
}

static Obj *new_lvar(char *name, Type *ty)
{
    Obj *var = new_var(name, ty);
    var->is_local = 1;
    var->next = locals;
    locals = var;
    return var;
}

static Obj *new_gvar(char *name, Type *ty)
{
    Obj *var = new_var(name, ty);
    var->next = globals;
    var->is_static = 1;
    var->is_definition = 1;
    globals = var;
    return var;
}

static int unique_id;

static char *new_unique_name(void)
{
    return occ_format(".L..%d", unique_id++);
}

static Obj *new_anon_gvar(Type *ty)
{
    return new_gvar(new_unique_name(), ty);
}

static Obj *new_string_literal(char *p, Type *ty)
{
    Obj *var = new_anon_gvar(ty);
    var->init_data = p;
    return var;
}

static char *get_ident(Token *tok)
{
    if (tok->kind != TK_IDENT) error_at_token(tok, "expected an identifier");
    return token_text(tok);
}

static Type *find_typedef(Token *tok)
{
    if (tok->kind == TK_IDENT) {
        VarScope *sc = find_var(tok);
        if (sc) return sc->type_def;
    }
    return NULL;
}

static void push_tag_scope(Token *tok, Type *ty)
{
    map_put2(&scope->tags, tok->loc, tok->len, ty);
}

/* __attribute__((...)) and similar are skipped (packed is honoured). */
static Token *skip_attributes(Token *tok, Type *ty)
{
    for (;;) {
        if (token_is(tok, "__attribute__")) {
            tok = token_skip(tok->next, "(");
            tok = token_skip(tok, "(");
            int depth = 2;
            while (depth > 0) {
                if (tok->kind == TK_EOF) error_at_token(tok, "unterminated __attribute__");
                if (ty && (token_is(tok, "packed") || token_is(tok, "__packed__"))) ty->is_packed = 1;
                if (token_is(tok, "(")) depth++;
                if (token_is(tok, ")")) depth--;
                tok = tok->next;
            }
            continue;
        }
        if (token_is(tok, "__asm__") || token_is(tok, "asm")) {
            tok = token_skip(tok->next, "(");
            int depth = 1;
            while (depth > 0) {
                if (token_is(tok, "(")) depth++;
                if (token_is(tok, ")")) depth--;
                tok = tok->next;
            }
            continue;
        }
        if (token_is(tok, "__extension__")) {
            tok = tok->next;
            continue;
        }
        return tok;
    }
}

/* declspec = ("void" | "_Bool" | "char" | "short" | "int" | "long" | ...
 *            | "typedef" | "static" | "extern" | "inline" | qualifiers)+ */
static Type *declspec(Token **rest, Token *tok, VarAttr *attr)
{
    enum {
        VOID = 1 << 0,
        BOOL = 1 << 2,
        CHAR = 1 << 4,
        SHORT = 1 << 6,
        INT = 1 << 8,
        LONG = 1 << 10,
        FLOAT = 1 << 12,
        DOUBLE = 1 << 14,
        OTHER = 1 << 16,
        SIGNED = 1 << 17,
        UNSIGNED = 1 << 18,
    };
    Type *ty = ty_int;
    int counter = 0;
    while (is_typename(tok)) {
        if (token_is(tok, "__attribute__") || token_is(tok, "__extension__")) {
            tok = skip_attributes(tok, NULL);
            continue;
        }
        if (token_is(tok, "typedef") || token_is(tok, "static") || token_is(tok, "extern") ||
            token_is(tok, "inline") || token_is(tok, "__inline") || token_is(tok, "__inline__") ||
            token_is(tok, "_Thread_local") || token_is(tok, "__thread")) {
            if (!attr) error_at_token(tok, "storage class specifier is not allowed in this context");
            if (token_is(tok, "typedef")) attr->is_typedef = 1;
            else if (token_is(tok, "static")) attr->is_static = 1;
            else if (token_is(tok, "extern")) attr->is_extern = 1;
            else if (token_is(tok, "_Thread_local") || token_is(tok, "__thread")) {
            } else attr->is_inline = 1;
            tok = tok->next;
            continue;
        }
        if (token_is(tok, "const") || token_is(tok, "volatile") || token_is(tok, "auto") ||
            token_is(tok, "register") || token_is(tok, "restrict") || token_is(tok, "__restrict") ||
            token_is(tok, "__restrict__") || token_is(tok, "_Noreturn") || token_is(tok, "__const") ||
            token_is(tok, "__const__") || token_is(tok, "__volatile__")) {
            tok = tok->next;
            continue;
        }
        if (token_is(tok, "_Alignas")) {
            if (!attr) error_at_token(tok, "_Alignas is not allowed in this context");
            tok = token_skip(tok->next, "(");
            if (is_typename(tok))
                attr->align = typename_(&tok, tok)->align;
            else
                attr->align = (int)eval(conditional(&tok, tok));
            tok = token_skip(tok, ")");
            continue;
        }
        Type *ty2 = find_typedef(tok);
        if (token_is(tok, "struct") || token_is(tok, "union") || token_is(tok, "enum") ||
            token_is(tok, "typeof") || token_is(tok, "__typeof__") || ty2) {
            if (counter) break;
            if (token_is(tok, "struct")) ty = struct_decl(&tok, tok->next);
            else if (token_is(tok, "union")) ty = union_decl(&tok, tok->next);
            else if (token_is(tok, "enum")) ty = enum_specifier(&tok, tok->next);
            else if (token_is(tok, "typeof") || token_is(tok, "__typeof__")) ty = typeof_specifier(&tok, tok->next);
            else {
                ty = ty2;
                tok = tok->next;
            }
            counter += OTHER;
            continue;
        }
        if (token_is(tok, "void")) counter += VOID;
        else if (token_is(tok, "_Bool")) counter += BOOL;
        else if (token_is(tok, "char")) counter += CHAR;
        else if (token_is(tok, "short")) counter += SHORT;
        else if (token_is(tok, "int")) counter += INT;
        else if (token_is(tok, "long")) counter += LONG;
        else if (token_is(tok, "float")) counter += FLOAT;
        else if (token_is(tok, "double")) counter += DOUBLE;
        else if (token_is(tok, "signed") || token_is(tok, "__signed__")) counter |= SIGNED;
        else if (token_is(tok, "unsigned")) counter |= UNSIGNED;
        else error_at_token(tok, "unexpected token in a declaration");

        switch (counter) {
        case VOID: ty = ty_void; break;
        case BOOL: ty = ty_bool; break;
        case CHAR: ty = ty_char; break;
        case SIGNED + CHAR: ty = ty_schar; break;
        case UNSIGNED + CHAR: ty = ty_uchar; break;
        case SHORT: case SHORT + INT: case SIGNED + SHORT: case SIGNED + SHORT + INT: ty = ty_short; break;
        case UNSIGNED + SHORT: case UNSIGNED + SHORT + INT: ty = ty_ushort; break;
        case INT: case SIGNED: case SIGNED + INT: ty = ty_int; break;
        case UNSIGNED: case UNSIGNED + INT: ty = ty_uint; break;
        case LONG: case LONG + INT: case LONG + LONG: case LONG + LONG + INT: case SIGNED + LONG:
        case SIGNED + LONG + INT: case SIGNED + LONG + LONG: case SIGNED + LONG + LONG + INT:
            ty = ty_long;
            break;
        case UNSIGNED + LONG: case UNSIGNED + LONG + INT: case UNSIGNED + LONG + LONG:
        case UNSIGNED + LONG + LONG + INT:
            ty = ty_ulong;
            break;
        case FLOAT: ty = ty_float; break;
        case DOUBLE: case LONG + DOUBLE: ty = ty_double; break;
        default: error_at_token(tok, "invalid type");
        }
        tok = tok->next;
    }
    *rest = tok;
    return ty;
}

/* func-params = ("void" | param ("," param)* ("," "...")?)? ")" */
static Type *func_params(Token **rest, Token *tok, Type *ty)
{
    if (token_is(tok, "void") && token_is(tok->next, ")")) {
        *rest = tok->next->next;
        Type *fn = func_type(ty);
        fn->has_prototype = 1;
        return fn;
    }
    Type head = {0};
    Type *cur = &head;
    int is_variadic = 0;
    int has_prototype = 1;
    if (token_is(tok, ")")) has_prototype = 0;
    /* K&R identifier lists: f(a, b) int a; char *b; { ... } */
    if (tok->kind == TK_IDENT && !is_typename(tok) && (token_is(tok->next, ",") || token_is(tok->next, ")"))) {
        while (!token_is(tok, ")")) {
            if (cur != &head) tok = token_skip(tok, ",");
            Type *param = copy_type(ty_int);
            param->name = tok;
            cur = cur->next = param;
            tok = tok->next;
        }
        Type *fn = func_type(ty);
        fn->params = head.next;
        fn->has_prototype = 0;
        fn->is_variadic = 0;
        *rest = tok->next;
        return fn;
    }
    while (!token_is(tok, ")")) {
        if (cur != &head) tok = token_skip(tok, ",");
        if (token_is(tok, "...")) {
            is_variadic = 1;
            tok = tok->next;
            token_skip(tok, ")");
            break;
        }
        Type *ty2 = declspec(&tok, tok, NULL);
        ty2 = declarator(&tok, tok, ty2);
        Token *name = ty2->name;
        if (ty2->kind == TY_ARRAY) {
            ty2 = pointer_to(ty2->base);
            ty2->name = name;
        } else if (ty2->kind == TY_FUNC) {
            ty2 = pointer_to(ty2);
            ty2->name = name;
        }
        cur = cur->next = copy_type(ty2);
    }
    Type *fn = func_type(ty);
    fn->params = head.next;
    fn->is_variadic = is_variadic || !has_prototype;
    fn->has_prototype = has_prototype;
    *rest = tok->next;
    return fn;
}

/* array-dimensions = ("static" | "restrict")* const-expr? "]" type-suffix */
static Type *array_dimensions(Token **rest, Token *tok, Type *ty)
{
    while (token_is(tok, "static") || token_is(tok, "restrict") || token_is(tok, "const")) tok = tok->next;
    if (token_is(tok, "]")) {
        ty = type_suffix(rest, tok->next, ty);
        return array_of(ty, -1);
    }
    Node *expr = conditional(&tok, tok);
    tok = token_skip(tok, "]");
    ty = type_suffix(rest, tok, ty);
    if (!is_const_expr(expr)) error_at_token(expr->tok, "variable-length arrays are not supported");
    return array_of(ty, (int)eval(expr));
}

static Type *type_suffix(Token **rest, Token *tok, Type *ty)
{
    if (token_is(tok, "(")) return func_params(rest, tok->next, ty);
    if (token_is(tok, "[")) return array_dimensions(rest, tok->next, ty);
    *rest = tok;
    return ty;
}

static Type *pointers(Token **rest, Token *tok, Type *ty)
{
    while (token_consume(&tok, tok, "*")) {
        ty = pointer_to(ty);
        while (token_is(tok, "const") || token_is(tok, "volatile") || token_is(tok, "restrict") ||
               token_is(tok, "__restrict") || token_is(tok, "__restrict__") || token_is(tok, "__const") ||
               token_is(tok, "__attribute__"))
            tok = token_is(tok, "__attribute__") ? skip_attributes(tok, NULL) : tok->next;
    }
    *rest = tok;
    return ty;
}

/* declarator = pointers ("(" ident ")" | "(" declarator ")" | ident) type-suffix */
static Type *declarator(Token **rest, Token *tok, Type *ty)
{
    tok = skip_attributes(tok, NULL);
    ty = pointers(&tok, tok, ty);
    tok = skip_attributes(tok, NULL);
    if (token_is(tok, "(") && !is_typename(tok->next) && !token_is(tok->next, ")")) {
        Token *start = tok;
        Type dummy = {0};
        declarator(&tok, start->next, &dummy);
        tok = token_skip(tok, ")");
        ty = type_suffix(rest, tok, ty);
        return declarator(&tok, start->next, ty);
    }
    Token *name = NULL;
    Token *name_pos = tok;
    if (tok->kind == TK_IDENT) {
        name = tok;
        tok = tok->next;
    }
    ty = type_suffix(&tok, tok, ty);
    tok = skip_attributes(tok, NULL);
    ty->name = name;
    ty->name_pos = name_pos;
    *rest = tok;
    return ty;
}

static Type *abstract_declarator(Token **rest, Token *tok, Type *ty)
{
    ty = pointers(&tok, tok, ty);
    if (token_is(tok, "(") && !is_typename(tok->next) && !token_is(tok->next, ")")) {
        Token *start = tok;
        Type dummy = {0};
        abstract_declarator(&tok, start->next, &dummy);
        tok = token_skip(tok, ")");
        ty = type_suffix(rest, tok, ty);
        return abstract_declarator(&tok, start->next, ty);
    }
    return type_suffix(rest, tok, ty);
}

static Type *typename_(Token **rest, Token *tok)
{
    Type *ty = declspec(&tok, tok, NULL);
    return abstract_declarator(rest, tok, ty);
}

static int is_end(Token *tok)
{
    return token_is(tok, "}") || (token_is(tok, ",") && token_is(tok->next, "}"));
}

static int consume_end(Token **rest, Token *tok)
{
    if (token_is(tok, "}")) {
        *rest = tok->next;
        return 1;
    }
    if (token_is(tok, ",") && token_is(tok->next, "}")) {
        *rest = tok->next->next;
        return 1;
    }
    return 0;
}

static Type *enum_specifier(Token **rest, Token *tok)
{
    Type *ty = enum_type();
    tok = skip_attributes(tok, NULL);
    Token *tag = NULL;
    if (tok->kind == TK_IDENT) {
        tag = tok;
        tok = tok->next;
    }
    if (tag && !token_is(tok, "{")) {
        Type *ty2 = find_tag(tag);
        if (!ty2) {
            /* A forward-declared enum. */
            push_tag_scope(tag, ty);
            *rest = tok;
            return ty;
        }
        if (ty2->kind != TY_ENUM) error_at_token(tag, "not an enum tag");
        *rest = tok;
        return ty2;
    }
    tok = token_skip(tok, "{");
    int i = 0;
    int val = 0;
    while (!consume_end(rest, tok)) {
        if (i++ > 0) tok = token_skip(tok, ",");
        char *name = get_ident(tok);
        tok = tok->next;
        tok = skip_attributes(tok, NULL);
        if (token_is(tok, "=")) val = (int)eval(conditional(&tok, tok->next));
        VarScope *sc = push_scope(name);
        sc->enum_ty = ty;
        sc->enum_val = val++;
    }
    *rest = skip_attributes(*rest, NULL);
    if (tag) push_tag_scope(tag, ty);
    return ty;
}

static Type *typeof_specifier(Token **rest, Token *tok)
{
    tok = token_skip(tok, "(");
    Type *ty;
    if (is_typename(tok)) {
        ty = typename_(&tok, tok);
    } else {
        Node *node = expr(&tok, tok);
        add_type(node);
        ty = node->ty;
    }
    *rest = token_skip(tok, ")");
    return ty;
}

static Node *declaration(Token **rest, Token *tok, Type *basety, VarAttr *attr)
{
    Node head = {0};
    Node *cur = &head;
    int i = 0;
    while (!token_is(tok, ";")) {
        if (i++ > 0) tok = token_skip(tok, ",");
        Type *ty = declarator(&tok, tok, basety);
        if (ty->kind == TY_VOID) error_at_token(tok, "variable declared void");
        if (!ty->name) error_at_token(ty->name_pos, "variable name omitted");
        if (attr && attr->is_static) {
            /* A static local is a global with a unique name. */
            Obj *var = new_anon_gvar(ty);
            push_scope(get_ident(ty->name))->var = var;
            if (token_is(tok, "=")) gvar_initializer(&tok, tok->next, var);
            continue;
        }
        if (attr && attr->is_extern) {
            /* A block-scope extern declaration refers to a global. */
            char *name = get_ident(ty->name);
            Obj *global = map_get2(&global_names, name, (int)strlen(name));
            if (!global) {
                global = new_gvar(name, ty);
                global->is_definition = 0;
                global->is_static = 0;
                map_put2(&global_names, name, (int)strlen(name), global);
            } else {
                push_scope(name)->var = global;
            }
            if (ty->kind == TY_FUNC) global->is_function = 1;
            continue;
        }
        if (ty->kind == TY_FUNC) {
            /* A block-scope function declaration. */
            char *name = get_ident(ty->name);
            Obj *global = map_get2(&global_names, name, (int)strlen(name));
            if (!global) {
                global = new_gvar(name, ty);
                global->is_function = 1;
                global->is_definition = 0;
                global->is_static = 0;
                map_put2(&global_names, name, (int)strlen(name), global);
            } else {
                push_scope(name)->var = global;
            }
            continue;
        }
        Obj *var = new_lvar(get_ident(ty->name), ty);
        if (attr && attr->align) var->align = attr->align;
        if (token_is(tok, "=")) {
            Node *expr = lvar_initializer(&tok, tok->next, var);
            cur = cur->next = new_unary(ND_EXPR_STMT, expr, tok);
        }
        if (var->ty->size < 0) error_at_token(ty->name, "variable has incomplete type");
        if (var->ty->kind == TY_VOID) error_at_token(ty->name, "variable declared void");
    }
    Node *node = new_node(ND_BLOCK, tok);
    node->body = head.next;
    *rest = tok->next;
    return node;
}

static Token *skip_excess_element(Token *tok)
{
    if (token_is(tok, "{")) {
        tok = skip_excess_element(tok->next);
        return token_skip(tok, "}");
    }
    assign(&tok, tok);
    return tok;
}

static void string_initializer(Token **rest, Token *tok, Initializer *init)
{
    if (init->is_flexible) *init = *new_initializer(array_of(init->ty->base, tok->ty->array_len), 0);
    int len = init->ty->array_len < tok->ty->array_len ? init->ty->array_len : tok->ty->array_len;
    for (int i = 0; i < len; i++) init->children[i]->expr = new_num((unsigned char)tok->str[i], tok);
    *rest = tok->next;
}

static void array_designator(Token **rest, Token *tok, Type *ty, int *begin, int *end)
{
    *begin = (int)eval(conditional(&tok, tok->next));
    if (*begin >= ty->array_len && ty->array_len >= 0) error_at_token(tok, "array designator index exceeds array bounds");
    if (token_is(tok, "...")) {
        *end = (int)eval(conditional(&tok, tok->next));
        if (*end < *begin) error_at_token(tok, "array designator range is empty");
    } else {
        *end = *begin;
    }
    *rest = token_skip(tok, "]");
}

static Member *struct_designator(Token **rest, Token *tok, Type *ty)
{
    Token *start = tok;
    tok = token_skip(tok, ".");
    if (tok->kind != TK_IDENT) error_at_token(tok, "expected a field designator");
    for (Member *mem = ty->members; mem; mem = mem->next) {
        if (mem->ty->kind == TY_STRUCT && !mem->name) {
            if (get_struct_member(mem->ty, tok)) {
                *rest = start;
                return mem;
            }
            continue;
        }
        if (mem->name && mem->name->len == tok->len && !strncmp(mem->name->loc, tok->loc, (size_t)tok->len)) {
            *rest = tok->next;
            return mem;
        }
    }
    error_at_token(tok, "struct has no such member");
    return NULL;
}

static void designation(Token **rest, Token *tok, Initializer *init)
{
    if (token_is(tok, "[")) {
        if (init->ty->kind != TY_ARRAY) error_at_token(tok, "array index in non-array initializer");
        int begin, end;
        array_designator(&tok, tok, init->ty, &begin, &end);
        Token *tok2;
        for (int i = begin; i <= end; i++) designation(&tok2, tok, init->children[i]);
        /* Continue after the designated element. */
        *rest = tok2;
        return;
    }
    if (token_is(tok, ".") && init->ty->kind == TY_STRUCT) {
        Member *mem = struct_designator(&tok, tok, init->ty);
        designation(&tok, tok, init->children[mem->idx]);
        init->expr = NULL;
        *rest = tok;
        return;
    }
    if (token_is(tok, ".") && init->ty->kind == TY_UNION) {
        Member *mem = struct_designator(&tok, tok, init->ty);
        init->mem = mem;
        designation(rest, tok, init->children[mem->idx]);
        return;
    }
    if (token_is(tok, ".")) error_at_token(tok, "field name not in struct or union initializer");
    if (token_is(tok, "=")) tok = tok->next;
    initializer2(rest, tok, init);
}

static int count_array_init_elements(Token *tok, Type *ty)
{
    int first = 1;
    Initializer *dummy = new_initializer(ty->base, 1);
    int i = 0, max = 0;
    while (!consume_end(&tok, tok)) {
        if (!first) tok = token_skip(tok, ",");
        first = 0;
        if (token_is(tok, "[")) {
            i = (int)eval(conditional(&tok, tok->next));
            if (token_is(tok, "...")) i = (int)eval(conditional(&tok, tok->next));
            tok = token_skip(tok, "]");
            designation(&tok, tok, dummy);
        } else {
            initializer2(&tok, tok, dummy);
        }
        i++;
        if (i > max) max = i;
    }
    return max;
}

static void array_initializer1(Token **rest, Token *tok, Initializer *init)
{
    tok = token_skip(tok, "{");
    if (init->is_flexible) {
        int len = count_array_init_elements(tok, init->ty);
        *init = *new_initializer(array_of(init->ty->base, len), 0);
    }
    int first = 1;
    for (int i = 0; !consume_end(rest, tok); i++) {
        if (!first) tok = token_skip(tok, ",");
        first = 0;
        if (token_is(tok, "[")) {
            int begin, end;
            array_designator(&tok, tok, init->ty, &begin, &end);
            Token *tok2 = tok;
            for (int j = begin; j <= end; j++) designation(&tok2, tok, init->children[j]);
            tok = tok2;
            i = end;
            continue;
        }
        if (i < init->ty->array_len)
            initializer2(&tok, tok, init->children[i]);
        else
            tok = skip_excess_element(tok);
    }
}

static void array_initializer2(Token **rest, Token *tok, Initializer *init, int i)
{
    if (init->is_flexible) {
        int len = count_array_init_elements(tok, init->ty);
        *init = *new_initializer(array_of(init->ty->base, len), 0);
    }
    for (; i < init->ty->array_len && !is_end(tok); i++) {
        Token *start = tok;
        if (i > 0) tok = token_skip(tok, ",");
        if (token_is(tok, "[") || token_is(tok, ".")) {
            *rest = start;
            return;
        }
        initializer2(&tok, tok, init->children[i]);
    }
    *rest = tok;
}

static void struct_initializer1(Token **rest, Token *tok, Initializer *init)
{
    tok = token_skip(tok, "{");
    Member *mem = init->ty->members;
    int first = 1;
    while (!consume_end(rest, tok)) {
        if (!first) tok = token_skip(tok, ",");
        first = 0;
        if (token_is(tok, ".")) {
            mem = struct_designator(&tok, tok, init->ty);
            designation(&tok, tok, init->children[mem->idx]);
            mem = mem->next;
            continue;
        }
        if (mem) {
            initializer2(&tok, tok, init->children[mem->idx]);
            mem = mem->next;
        } else {
            tok = skip_excess_element(tok);
        }
    }
}

static void struct_initializer2(Token **rest, Token *tok, Initializer *init, Member *mem)
{
    int first = 1;
    for (; mem && !is_end(tok); mem = mem->next) {
        Token *start = tok;
        if (!first) tok = token_skip(tok, ",");
        first = 0;
        if (token_is(tok, "[") || token_is(tok, ".")) {
            *rest = start;
            return;
        }
        initializer2(&tok, tok, init->children[mem->idx]);
    }
    *rest = tok;
}

static void union_initializer(Token **rest, Token *tok, Initializer *init)
{
    if (token_is(tok, "{") && token_is(tok->next, ".")) {
        Member *mem = struct_designator(&tok, tok->next, init->ty);
        init->mem = mem;
        designation(&tok, tok, init->children[mem->idx]);
        *rest = token_skip(tok, "}");
        return;
    }
    init->mem = init->ty->members;
    if (token_is(tok, "{")) {
        initializer2(&tok, tok->next, init->children[0]);
        token_consume(&tok, tok, ",");
        *rest = token_skip(tok, "}");
    } else {
        initializer2(rest, tok, init->children[0]);
    }
}

static void initializer2(Token **rest, Token *tok, Initializer *init)
{
    if (init->ty->kind == TY_ARRAY && tok->kind == TK_STR) {
        string_initializer(rest, tok, init);
        return;
    }
    if (init->ty->kind == TY_ARRAY && token_is(tok, "{") && tok->next->kind == TK_STR &&
        token_is(tok->next->next, "}")) {
        string_initializer(&tok, tok->next, init);
        *rest = token_skip(tok, "}");
        return;
    }
    if (init->ty->kind == TY_ARRAY) {
        if (token_is(tok, "{"))
            array_initializer1(rest, tok, init);
        else
            array_initializer2(rest, tok, init, 0);
        return;
    }
    if (init->ty->kind == TY_STRUCT) {
        if (token_is(tok, "{")) {
            struct_initializer1(rest, tok, init);
            return;
        }
        Node *expr = assign(rest, tok);
        add_type(expr);
        if (expr->ty->kind == TY_STRUCT) {
            init->expr = expr;
            return;
        }
        struct_initializer2(rest, tok, init, init->ty->members);
        return;
    }
    if (init->ty->kind == TY_UNION) {
        union_initializer(rest, tok, init);
        return;
    }
    if (token_is(tok, "{")) {
        /* A scalar in braces: int x = {3}; */
        initializer2(&tok, tok->next, init);
        token_consume(&tok, tok, ",");
        *rest = token_skip(tok, "}");
        return;
    }
    init->expr = assign(rest, tok);
}

static Type *copy_struct_type(Type *ty)
{
    ty = copy_type(ty);
    Member head = {0};
    Member *cur = &head;
    for (Member *mem = ty->members; mem; mem = mem->next) {
        Member *m = occ_alloc(sizeof(Member));
        *m = *mem;
        cur = cur->next = m;
    }
    ty->members = head.next;
    return ty;
}

static Initializer *initializer(Token **rest, Token *tok, Type *ty, Type **new_ty)
{
    Initializer *init = new_initializer(ty, 1);
    initializer2(rest, tok, init);
    if ((ty->kind == TY_STRUCT || ty->kind == TY_UNION) && ty->is_flexible) {
        ty = copy_struct_type(ty);
        Member *mem = ty->members;
        while (mem->next) mem = mem->next;
        mem->ty = init->children[mem->idx]->ty;
        ty->size += mem->ty->size;
        *new_ty = ty;
        return init;
    }
    *new_ty = init->ty;
    return init;
}

static Node *init_desg_expr(InitDesg *desg, Token *tok)
{
    if (desg->var) return new_var_node(desg->var, tok);
    if (desg->member) {
        Node *node = new_unary(ND_MEMBER, init_desg_expr(desg->next, tok), tok);
        node->member = desg->member;
        return node;
    }
    Node *lhs = init_desg_expr(desg->next, tok);
    Node *rhs = new_num(desg->idx, tok);
    return new_unary(ND_DEREF, new_add(lhs, rhs, tok), tok);
}

static Node *create_lvar_init(Initializer *init, Type *ty, InitDesg *desg, Token *tok)
{
    if (ty->kind == TY_ARRAY) {
        Node *node = new_node(ND_NULL_EXPR, tok);
        for (int i = 0; i < ty->array_len; i++) {
            InitDesg desg2 = {desg, i, NULL, NULL};
            Node *rhs = create_lvar_init(init->children[i], ty->base, &desg2, tok);
            node = new_binary(ND_COMMA, node, rhs, tok);
        }
        return node;
    }
    if (ty->kind == TY_STRUCT && !init->expr) {
        Node *node = new_node(ND_NULL_EXPR, tok);
        for (Member *mem = ty->members; mem; mem = mem->next) {
            InitDesg desg2 = {desg, 0, mem, NULL};
            Node *rhs = create_lvar_init(init->children[mem->idx], mem->ty, &desg2, tok);
            node = new_binary(ND_COMMA, node, rhs, tok);
        }
        return node;
    }
    if (ty->kind == TY_UNION) {
        Member *mem = init->mem ? init->mem : ty->members;
        InitDesg desg2 = {desg, 0, mem, NULL};
        return create_lvar_init(init->children[mem->idx], mem->ty, &desg2, tok);
    }
    if (!init->expr) return new_node(ND_NULL_EXPR, tok);
    Node *lhs = init_desg_expr(desg, tok);
    return new_binary(ND_ASSIGN, lhs, init->expr, tok);
}

static Node *lvar_initializer(Token **rest, Token *tok, Obj *var)
{
    Initializer *init = initializer(rest, tok, var->ty, &var->ty);
    InitDesg desg = {NULL, 0, NULL, var};
    Node *lhs = new_node(ND_MEMZERO, tok);
    lhs->var = var;
    Node *rhs = create_lvar_init(init, var->ty, &desg, tok);
    return new_binary(ND_COMMA, lhs, rhs, tok);
}

static uint64_t read_buf(char *buf, int sz)
{
    uint64_t v = 0;
    for (int i = 0; i < sz; i++) v = (v << 8) | (unsigned char)buf[i];
    return v;
}

static void write_buf(char *buf, uint64_t val, int sz)
{
    for (int i = sz - 1; i >= 0; i--) {
        buf[i] = (char)(val & 0xff);
        val >>= 8;
    }
}

static uint64_t double_bits(double d)
{
    uint64_t bits;
    memcpy(&bits, &d, 8);
    return bits;
}

static uint32_t float_bits(float f)
{
    uint32_t bits;
    memcpy(&bits, &f, 4);
    return bits;
}

static Reloc *write_gvar_data(Reloc *cur, Initializer *init, Type *ty, char *buf, int offset)
{
    if (ty->kind == TY_ARRAY) {
        int sz = ty->base->size;
        for (int i = 0; i < ty->array_len; i++)
            cur = write_gvar_data(cur, init->children[i], ty->base, buf, offset + sz * i);
        return cur;
    }
    if (ty->kind == TY_STRUCT && !init->expr) {
        for (Member *mem = ty->members; mem; mem = mem->next) {
            if (mem->is_bitfield) {
                Node *expr = init->children[mem->idx]->expr;
                if (!expr) continue;
                char *loc = buf + offset + mem->offset;
                int unit = mem->ty->size * 8;
                uint64_t oldval = read_buf(loc, mem->ty->size);
                uint64_t newval = (uint64_t)eval(expr);
                uint64_t mask = mem->bit_width >= 64 ? ~0ULL : ((1ULL << mem->bit_width) - 1);
                int shift = unit - mem->bit_offset - mem->bit_width;
                uint64_t combined = (oldval & ~(mask << shift)) | ((newval & mask) << shift);
                write_buf(loc, combined, mem->ty->size);
            } else {
                cur = write_gvar_data(cur, init->children[mem->idx], mem->ty, buf, offset + mem->offset);
            }
        }
        return cur;
    }
    if (ty->kind == TY_UNION) {
        Member *mem = init->mem ? init->mem : ty->members;
        if (!mem) return cur;
        return write_gvar_data(cur, init->children[mem->idx], mem->ty, buf, offset);
    }
    if (!init->expr) return cur;
    if (ty->kind == TY_STRUCT) {
        error_at_token(init->expr->tok, "a struct value cannot initialize a global");
    }
    if (ty->kind == TY_FLOAT) {
        write_buf(buf + offset, float_bits((float)eval_double(init->expr)), 4);
        return cur;
    }
    if (ty->kind == TY_DOUBLE) {
        write_buf(buf + offset, double_bits(eval_double(init->expr)), 8);
        return cur;
    }
    char **label = NULL;
    uint64_t val = (uint64_t)eval2(init->expr, &label);
    if (!label) {
        write_buf(buf + offset, val, ty->size);
        return cur;
    }
    Reloc *rel = occ_alloc(sizeof(Reloc));
    rel->offset = offset;
    rel->label = label;
    rel->addend = (int64_t)val;
    cur->next = rel;
    return cur->next;
}

static void gvar_initializer(Token **rest, Token *tok, Obj *var)
{
    Initializer *init = initializer(rest, tok, var->ty, &var->ty);
    Reloc head = {0};
    char *buf = occ_alloc((size_t)(var->ty->size > 0 ? var->ty->size : 1));
    write_gvar_data(&head, init, var->ty, buf, 0);
    var->init_data = buf;
    var->rel = head.next;
}

static int is_typename(Token *tok)
{
    static const char *const kw[] = {
        "void", "_Bool", "char", "short", "int", "long", "struct", "union", "typedef", "enum",
        "static", "extern", "_Alignas", "signed", "unsigned", "const", "volatile", "auto",
        "register", "restrict", "__restrict", "__restrict__", "_Noreturn", "float", "double",
        "typeof", "inline", "__inline", "__inline__", "_Thread_local", "__thread", "__typeof__",
        "__attribute__", "__extension__", "__const", "__const__", "__volatile__", "__signed__",
    };
    for (size_t i = 0; i < sizeof(kw) / sizeof(kw[0]); i++)
        if (token_is(tok, kw[i])) return 1;
    return find_typedef(tok) != NULL;
}

/* ---- statements ---- */
static Node *stmt(Token **rest, Token *tok)
{
    if (token_is(tok, "return")) {
        Node *node = new_node(ND_RETURN, tok);
        if (token_consume(rest, tok->next, ";")) return node;
        Node *exp = expr(&tok, tok->next);
        *rest = token_skip(tok, ";");
        add_type(exp);
        Type *ty = current_fn->ty->return_ty;
        if (ty->kind != TY_STRUCT && ty->kind != TY_UNION && ty->kind != TY_VOID) exp = new_cast(exp, ty);
        node->lhs = exp;
        return node;
    }
    if (token_is(tok, "if")) {
        Node *node = new_node(ND_IF, tok);
        tok = token_skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = token_skip(tok, ")");
        node->then = stmt(&tok, tok);
        if (token_is(tok, "else")) node->els = stmt(&tok, tok->next);
        *rest = tok;
        return node;
    }
    if (token_is(tok, "switch")) {
        Node *node = new_node(ND_SWITCH, tok);
        tok = token_skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = token_skip(tok, ")");
        Node *sw = current_switch;
        current_switch = node;
        char *brk = brk_label;
        brk_label = node->brk_label = new_unique_name();
        node->then = stmt(rest, tok);
        current_switch = sw;
        brk_label = brk;
        return node;
    }
    if (token_is(tok, "case")) {
        if (!current_switch) error_at_token(tok, "stray case");
        Node *node = new_node(ND_CASE, tok);
        int64_t begin = eval(conditional(&tok, tok->next));
        int64_t end;
        if (token_is(tok, "...")) {
            end = eval(conditional(&tok, tok->next));
            if (end < begin) error_at_token(tok, "empty case range specified");
        } else {
            end = begin;
        }
        tok = token_skip(tok, ":");
        node->label = new_unique_name();
        if (token_is(tok, "}")) node->lhs = new_node(ND_NULL_EXPR, tok);
        else node->lhs = stmt(rest, tok);
        if (token_is(tok, "}")) *rest = tok;
        node->begin = begin;
        node->end = end;
        node->case_next = current_switch->case_next;
        current_switch->case_next = node;
        return node;
    }
    if (token_is(tok, "default")) {
        if (!current_switch) error_at_token(tok, "stray default");
        Node *node = new_node(ND_CASE, tok);
        tok = token_skip(tok->next, ":");
        node->label = new_unique_name();
        if (token_is(tok, "}")) {
            node->lhs = new_node(ND_NULL_EXPR, tok);
            *rest = tok;
        } else {
            node->lhs = stmt(rest, tok);
        }
        current_switch->default_case = node;
        return node;
    }
    if (token_is(tok, "for")) {
        Node *node = new_node(ND_FOR, tok);
        tok = token_skip(tok->next, "(");
        enter_scope();
        char *brk = brk_label;
        char *cont = cont_label;
        brk_label = node->brk_label = new_unique_name();
        cont_label = node->cont_label = new_unique_name();
        if (is_typename(tok)) {
            Type *basety = declspec(&tok, tok, NULL);
            node->init = declaration(&tok, tok, basety, NULL);
        } else {
            node->init = expr_stmt(&tok, tok);
        }
        if (!token_is(tok, ";")) node->cond = expr(&tok, tok);
        tok = token_skip(tok, ";");
        if (!token_is(tok, ")")) node->inc = expr(&tok, tok);
        tok = token_skip(tok, ")");
        node->then = stmt(rest, tok);
        leave_scope();
        brk_label = brk;
        cont_label = cont;
        return node;
    }
    if (token_is(tok, "while")) {
        Node *node = new_node(ND_FOR, tok);
        tok = token_skip(tok->next, "(");
        node->cond = expr(&tok, tok);
        tok = token_skip(tok, ")");
        char *brk = brk_label;
        char *cont = cont_label;
        brk_label = node->brk_label = new_unique_name();
        cont_label = node->cont_label = new_unique_name();
        node->then = stmt(rest, tok);
        brk_label = brk;
        cont_label = cont;
        return node;
    }
    if (token_is(tok, "do")) {
        Node *node = new_node(ND_DO, tok);
        char *brk = brk_label;
        char *cont = cont_label;
        brk_label = node->brk_label = new_unique_name();
        cont_label = node->cont_label = new_unique_name();
        node->then = stmt(&tok, tok->next);
        brk_label = brk;
        cont_label = cont;
        tok = token_skip(tok, "while");
        tok = token_skip(tok, "(");
        node->cond = expr(&tok, tok);
        tok = token_skip(tok, ")");
        *rest = token_skip(tok, ";");
        return node;
    }
    if (token_is(tok, "asm") || token_is(tok, "__asm__")) error_at_token(tok, "inline assembly is not supported");
    if (token_is(tok, "goto")) {
        if (token_is(tok->next, "*")) error_at_token(tok, "computed goto is not supported");
        Node *node = new_node(ND_GOTO, tok);
        node->label = get_ident(tok->next);
        node->goto_next = gotos;
        gotos = node;
        *rest = token_skip(tok->next->next, ";");
        return node;
    }
    if (token_is(tok, "break")) {
        if (!brk_label) error_at_token(tok, "stray break");
        Node *node = new_node(ND_GOTO, tok);
        node->unique_label = brk_label;
        *rest = token_skip(tok->next, ";");
        return node;
    }
    if (token_is(tok, "continue")) {
        if (!cont_label) error_at_token(tok, "stray continue");
        Node *node = new_node(ND_GOTO, tok);
        node->unique_label = cont_label;
        *rest = token_skip(tok->next, ";");
        return node;
    }
    if (tok->kind == TK_IDENT && token_is(tok->next, ":")) {
        Node *node = new_node(ND_LABEL, tok);
        node->label = token_text(tok);
        node->unique_label = new_unique_name();
        tok = tok->next->next;
        if (token_is(tok, "}")) {
            node->lhs = new_node(ND_NULL_EXPR, tok);
            *rest = tok;
        } else {
            node->lhs = stmt(rest, tok);
        }
        node->goto_next = labels;
        labels = node;
        return node;
    }
    if (token_is(tok, "{")) return compound_stmt(rest, tok->next);
    return expr_stmt(rest, tok);
}

static Node *compound_stmt(Token **rest, Token *tok)
{
    Node *node = new_node(ND_BLOCK, tok);
    Node head = {0};
    Node *cur = &head;
    enter_scope();
    while (!token_is(tok, "}")) {
        if (token_is(tok, "_Static_assert")) {
            tok = token_skip(tok->next, "(");
            int64_t v = eval(conditional(&tok, tok));
            if (token_is(tok, ",")) tok = tok->next->next;
            tok = token_skip(tok, ")");
            tok = token_skip(tok, ";");
            if (!v) error_at_token(tok, "static assertion failed");
            continue;
        }
        if (is_typename(tok) && !token_is(tok->next, ":")) {
            VarAttr attr = {0};
            Type *basety = declspec(&tok, tok, &attr);
            if (attr.is_typedef) {
                tok = parse_typedef(tok, basety);
                continue;
            }
            if (is_function(tok) && !attr.is_static && !attr.is_extern && token_is(tok, ";")) {
                cur = cur->next = declaration(&tok, tok, basety, &attr);
                continue;
            }
            cur = cur->next = declaration(&tok, tok, basety, &attr);
        } else {
            cur = cur->next = stmt(&tok, tok);
        }
        add_type(cur);
    }
    leave_scope();
    node->body = head.next;
    *rest = tok->next;
    return node;
}

static Node *expr_stmt(Token **rest, Token *tok)
{
    if (token_is(tok, ";")) {
        *rest = tok->next;
        return new_node(ND_BLOCK, tok);
    }
    Node *node = new_node(ND_EXPR_STMT, tok);
    node->lhs = expr(&tok, tok);
    *rest = token_skip(tok, ";");
    return node;
}

static Node *expr(Token **rest, Token *tok)
{
    Node *node = assign(&tok, tok);
    if (token_is(tok, ",")) return new_binary(ND_COMMA, node, expr(rest, tok->next), tok);
    *rest = tok;
    return node;
}

/* ---- constant evaluation ---- */
static int64_t eval(Node *node)
{
    return eval2(node, NULL);
}

static int64_t eval2(Node *node, char ***label)
{
    add_type(node);
    if (is_flonum(node->ty)) return (int64_t)eval_double(node);
    switch (node->kind) {
    case ND_ADD: return eval2(node->lhs, label) + eval(node->rhs);
    case ND_SUB: return eval2(node->lhs, label) - eval(node->rhs);
    case ND_MUL: return eval(node->lhs) * eval(node->rhs);
    case ND_DIV: {
        int64_t r = eval(node->rhs);
        if (r == 0) error_at_token(node->tok, "division by zero");
        if (node->ty->is_unsigned) return (int64_t)((uint64_t)eval(node->lhs) / (uint64_t)r);
        return eval(node->lhs) / r;
    }
    case ND_NEG: return -eval(node->lhs);
    case ND_MOD: {
        int64_t r = eval(node->rhs);
        if (r == 0) error_at_token(node->tok, "division by zero");
        if (node->ty->is_unsigned) return (int64_t)((uint64_t)eval(node->lhs) % (uint64_t)r);
        return eval(node->lhs) % r;
    }
    case ND_BITAND: return eval(node->lhs) & eval(node->rhs);
    case ND_BITOR: return eval(node->lhs) | eval(node->rhs);
    case ND_BITXOR: return eval(node->lhs) ^ eval(node->rhs);
    case ND_SHL: return (int64_t)((uint64_t)eval(node->lhs) << eval(node->rhs));
    case ND_SHR:
        if (node->ty->is_unsigned && node->ty->size == 8) return (int64_t)((uint64_t)eval(node->lhs) >> eval(node->rhs));
        if (node->ty->is_unsigned) return (int64_t)((uint32_t)eval(node->lhs) >> eval(node->rhs));
        return eval(node->lhs) >> eval(node->rhs);
    case ND_EQ: return eval(node->lhs) == eval(node->rhs);
    case ND_NE: return eval(node->lhs) != eval(node->rhs);
    case ND_LT:
        if (node->lhs->ty->is_unsigned) return (uint64_t)eval(node->lhs) < (uint64_t)eval(node->rhs);
        return eval(node->lhs) < eval(node->rhs);
    case ND_LE:
        if (node->lhs->ty->is_unsigned) return (uint64_t)eval(node->lhs) <= (uint64_t)eval(node->rhs);
        return eval(node->lhs) <= eval(node->rhs);
    case ND_COND: return eval(node->cond) ? eval2(node->then, label) : eval2(node->els, label);
    case ND_COMMA: return eval2(node->rhs, label);
    case ND_NOT: return !eval(node->lhs);
    case ND_BITNOT: return ~eval(node->lhs);
    case ND_LOGAND: return eval(node->lhs) && eval(node->rhs);
    case ND_LOGOR: return eval(node->lhs) || eval(node->rhs);
    case ND_CAST: {
        int64_t val = eval2(node->lhs, label);
        if (is_integer(node->ty)) {
            switch (node->ty->size) {
            case 1:
                if (node->ty->kind == TY_BOOL) return val != 0;
                return node->ty->is_unsigned ? (uint8_t)val : (int8_t)val;
            case 2: return node->ty->is_unsigned ? (uint16_t)val : (int16_t)val;
            case 4: return node->ty->is_unsigned ? (uint32_t)val : (int32_t)val;
            }
        }
        return val;
    }
    case ND_ADDR: return eval_rval(node->lhs, label);
    case ND_LABEL_VAL: error_at_token(node->tok, "label values are not supported"); return 0;
    case ND_MEMBER:
        if (!label) error_at_token(node->tok, "not a compile-time constant");
        if (node->ty->kind != TY_ARRAY) error_at_token(node->tok, "invalid initializer");
        return eval_rval(node->lhs, label) + node->member->offset;
    case ND_VAR:
        if (!label) error_at_token(node->tok, "not a compile-time constant");
        if (node->var->ty->kind != TY_ARRAY && node->var->ty->kind != TY_FUNC)
            error_at_token(node->tok, "invalid initializer");
        if (node->var->is_local) error_at_token(node->tok, "not a compile-time constant");
        *label = &node->var->name;
        node->var->is_used = 1;
        return 0;
    case ND_NUM: return node->val;
    default: break;
    }
    error_at_token(node->tok, "not a compile-time constant");
    return 0;
}

static int64_t eval_rval(Node *node, char ***label)
{
    switch (node->kind) {
    case ND_VAR:
        if (node->var->is_local) error_at_token(node->tok, "not a compile-time constant");
        if (!label) error_at_token(node->tok, "not a compile-time constant");
        *label = &node->var->name;
        node->var->is_used = 1;
        return 0;
    case ND_DEREF: return eval2(node->lhs, label);
    case ND_MEMBER: return eval_rval(node->lhs, label) + node->member->offset;
    default: break;
    }
    error_at_token(node->tok, "invalid initializer");
    return 0;
}

static int is_const_expr(Node *node)
{
    add_type(node);
    switch (node->kind) {
    case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_BITAND: case ND_BITOR:
    case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE:
    case ND_LOGAND: case ND_LOGOR: case ND_MOD:
        return is_const_expr(node->lhs) && is_const_expr(node->rhs);
    case ND_COND:
        if (!is_const_expr(node->cond)) return 0;
        return is_const_expr(eval(node->cond) ? node->then : node->els);
    case ND_COMMA: return is_const_expr(node->rhs);
    case ND_NEG: case ND_NOT: case ND_BITNOT: case ND_CAST: return is_const_expr(node->lhs);
    case ND_NUM: return 1;
    default: return 0;
    }
}

static double eval_double(Node *node)
{
    add_type(node);
    if (is_integer(node->ty)) {
        if (node->ty->is_unsigned) return (double)(uint64_t)eval(node);
        return (double)eval(node);
    }
    switch (node->kind) {
    case ND_ADD: return eval_double(node->lhs) + eval_double(node->rhs);
    case ND_SUB: return eval_double(node->lhs) - eval_double(node->rhs);
    case ND_MUL: return eval_double(node->lhs) * eval_double(node->rhs);
    case ND_DIV: return eval_double(node->lhs) / eval_double(node->rhs);
    case ND_NEG: return -eval_double(node->lhs);
    case ND_COND: return eval_double(node->cond) ? eval_double(node->then) : eval_double(node->els);
    case ND_COMMA: return eval_double(node->rhs);
    case ND_CAST:
        if (is_flonum(node->lhs->ty)) return eval_double(node->lhs);
        return eval_double(node->lhs);
    case ND_NUM: return node->fval;
    default: break;
    }
    error_at_token(node->tok, "not a compile-time constant");
    return 0;
}

/* ---- expressions ---- */

/* a op= b becomes tmp = &a, *tmp = *tmp op b (members keep their bitfield). */
static Node *to_assign(Node *binary)
{
    add_type(binary->lhs);
    add_type(binary->rhs);
    Token *tok = binary->tok;
    if (binary->lhs->kind == ND_MEMBER) {
        Obj *var = new_lvar("", pointer_to(binary->lhs->lhs->ty));
        Node *expr1 = new_binary(ND_ASSIGN, new_var_node(var, tok), new_unary(ND_ADDR, binary->lhs->lhs, tok), tok);
        Node *expr2 = new_unary(ND_MEMBER, new_unary(ND_DEREF, new_var_node(var, tok), tok), tok);
        expr2->member = binary->lhs->member;
        Node *expr3 = new_unary(ND_MEMBER, new_unary(ND_DEREF, new_var_node(var, tok), tok), tok);
        expr3->member = binary->lhs->member;
        Node *expr4 = new_binary(ND_ASSIGN, expr2, new_binary(binary->kind, expr3, binary->rhs, tok), tok);
        return new_binary(ND_COMMA, expr1, expr4, tok);
    }
    Obj *var = new_lvar("", pointer_to(binary->lhs->ty));
    Node *expr1 = new_binary(ND_ASSIGN, new_var_node(var, tok), new_unary(ND_ADDR, binary->lhs, tok), tok);
    Node *expr2 = new_binary(ND_ASSIGN, new_unary(ND_DEREF, new_var_node(var, tok), tok),
                             new_binary(binary->kind, new_unary(ND_DEREF, new_var_node(var, tok), tok), binary->rhs, tok),
                             tok);
    return new_binary(ND_COMMA, expr1, expr2, tok);
}

static Node *assign(Token **rest, Token *tok)
{
    Node *node = conditional(&tok, tok);
    if (token_is(tok, "=")) return new_binary(ND_ASSIGN, node, assign(rest, tok->next), tok);
    if (token_is(tok, "+=")) return to_assign(new_add(node, assign(rest, tok->next), tok));
    if (token_is(tok, "-=")) return to_assign(new_sub(node, assign(rest, tok->next), tok));
    if (token_is(tok, "*=")) return to_assign(new_binary(ND_MUL, node, assign(rest, tok->next), tok));
    if (token_is(tok, "/=")) return to_assign(new_binary(ND_DIV, node, assign(rest, tok->next), tok));
    if (token_is(tok, "%=")) return to_assign(new_binary(ND_MOD, node, assign(rest, tok->next), tok));
    if (token_is(tok, "&=")) return to_assign(new_binary(ND_BITAND, node, assign(rest, tok->next), tok));
    if (token_is(tok, "|=")) return to_assign(new_binary(ND_BITOR, node, assign(rest, tok->next), tok));
    if (token_is(tok, "^=")) return to_assign(new_binary(ND_BITXOR, node, assign(rest, tok->next), tok));
    if (token_is(tok, "<<=")) return to_assign(new_binary(ND_SHL, node, assign(rest, tok->next), tok));
    if (token_is(tok, ">>=")) return to_assign(new_binary(ND_SHR, node, assign(rest, tok->next), tok));
    *rest = tok;
    return node;
}

static Node *conditional(Token **rest, Token *tok)
{
    Node *cond = logor(&tok, tok);
    if (!token_is(tok, "?")) {
        *rest = tok;
        return cond;
    }
    if (token_is(tok->next, ":")) {
        /* a ?: b */
        add_type(cond);
        Obj *var = new_lvar("", cond->ty);
        Node *lhs = new_binary(ND_ASSIGN, new_var_node(var, tok), cond, tok);
        Node *rhs = new_node(ND_COND, tok);
        rhs->cond = new_var_node(var, tok);
        rhs->then = new_var_node(var, tok);
        rhs->els = conditional(rest, tok->next->next);
        return new_binary(ND_COMMA, lhs, rhs, tok);
    }
    Node *node = new_node(ND_COND, tok);
    node->cond = cond;
    node->then = expr(&tok, tok->next);
    tok = token_skip(tok, ":");
    node->els = conditional(rest, tok);
    return node;
}

static Node *logor(Token **rest, Token *tok)
{
    Node *node = logand(&tok, tok);
    while (token_is(tok, "||")) {
        Token *start = tok;
        node = new_binary(ND_LOGOR, node, logand(&tok, tok->next), start);
    }
    *rest = tok;
    return node;
}

static Node *logand(Token **rest, Token *tok)
{
    Node *node = bitor_(&tok, tok);
    while (token_is(tok, "&&")) {
        Token *start = tok;
        node = new_binary(ND_LOGAND, node, bitor_(&tok, tok->next), start);
    }
    *rest = tok;
    return node;
}

static Node *bitor_(Token **rest, Token *tok)
{
    Node *node = bitxor_(&tok, tok);
    while (token_is(tok, "|")) {
        Token *start = tok;
        node = new_binary(ND_BITOR, node, bitxor_(&tok, tok->next), start);
    }
    *rest = tok;
    return node;
}

static Node *bitxor_(Token **rest, Token *tok)
{
    Node *node = bitand_(&tok, tok);
    while (token_is(tok, "^")) {
        Token *start = tok;
        node = new_binary(ND_BITXOR, node, bitand_(&tok, tok->next), start);
    }
    *rest = tok;
    return node;
}

static Node *bitand_(Token **rest, Token *tok)
{
    Node *node = equality(&tok, tok);
    while (token_is(tok, "&")) {
        Token *start = tok;
        node = new_binary(ND_BITAND, node, equality(&tok, tok->next), start);
    }
    *rest = tok;
    return node;
}

static Node *equality(Token **rest, Token *tok)
{
    Node *node = relational(&tok, tok);
    for (;;) {
        Token *start = tok;
        if (token_is(tok, "==")) {
            node = new_binary(ND_EQ, node, relational(&tok, tok->next), start);
            continue;
        }
        if (token_is(tok, "!=")) {
            node = new_binary(ND_NE, node, relational(&tok, tok->next), start);
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *relational(Token **rest, Token *tok)
{
    Node *node = shift(&tok, tok);
    for (;;) {
        Token *start = tok;
        if (token_is(tok, "<")) { node = new_binary(ND_LT, node, shift(&tok, tok->next), start); continue; }
        if (token_is(tok, "<=")) { node = new_binary(ND_LE, node, shift(&tok, tok->next), start); continue; }
        if (token_is(tok, ">")) { node = new_binary(ND_LT, shift(&tok, tok->next), node, start); continue; }
        if (token_is(tok, ">=")) { node = new_binary(ND_LE, shift(&tok, tok->next), node, start); continue; }
        *rest = tok;
        return node;
    }
}

static Node *shift(Token **rest, Token *tok)
{
    Node *node = add(&tok, tok);
    for (;;) {
        Token *start = tok;
        if (token_is(tok, "<<")) { node = new_binary(ND_SHL, node, add(&tok, tok->next), start); continue; }
        if (token_is(tok, ">>")) { node = new_binary(ND_SHR, node, add(&tok, tok->next), start); continue; }
        *rest = tok;
        return node;
    }
}

/* Pointer arithmetic scales by the element size. */
static Node *new_add(Node *lhs, Node *rhs, Token *tok)
{
    add_type(lhs);
    add_type(rhs);
    if (is_numeric(lhs->ty) && is_numeric(rhs->ty)) return new_binary(ND_ADD, lhs, rhs, tok);
    if (lhs->ty->base && rhs->ty->base) error_at_token(tok, "invalid operands");
    if (!lhs->ty->base && rhs->ty->base) {
        Node *tmp = lhs;
        lhs = rhs;
        rhs = tmp;
    }
    if (!lhs->ty->base) error_at_token(tok, "invalid operands");
    int size = lhs->ty->base->kind == TY_VOID || lhs->ty->base->kind == TY_FUNC ? 1 : lhs->ty->base->size;
    rhs = new_binary(ND_MUL, new_cast(rhs, ty_long), new_long(size, tok), tok);
    Node *node = new_binary(ND_ADD, lhs, rhs, tok);
    node->ty = lhs->ty->kind == TY_ARRAY ? pointer_to(lhs->ty->base) : lhs->ty;
    return node;
}

static Node *new_sub(Node *lhs, Node *rhs, Token *tok)
{
    add_type(lhs);
    add_type(rhs);
    if (is_numeric(lhs->ty) && is_numeric(rhs->ty)) return new_binary(ND_SUB, lhs, rhs, tok);
    if (lhs->ty->base && is_integer(rhs->ty)) {
        int size = lhs->ty->base->kind == TY_VOID ? 1 : lhs->ty->base->size;
        rhs = new_binary(ND_MUL, new_cast(rhs, ty_long), new_long(size, tok), tok);
        add_type(rhs);
        Node *node = new_binary(ND_SUB, lhs, rhs, tok);
        node->ty = lhs->ty->kind == TY_ARRAY ? pointer_to(lhs->ty->base) : lhs->ty;
        return node;
    }
    if (lhs->ty->base && rhs->ty->base) {
        int size = lhs->ty->base->kind == TY_VOID ? 1 : lhs->ty->base->size;
        Node *node = new_binary(ND_SUB, new_cast(lhs, ty_long), new_cast(rhs, ty_long), tok);
        node->ty = ty_long;
        return new_binary(ND_DIV, node, new_num(size, tok), tok);
    }
    error_at_token(tok, "invalid operands");
    return NULL;
}

static Node *add(Token **rest, Token *tok)
{
    Node *node = mul(&tok, tok);
    for (;;) {
        Token *start = tok;
        if (token_is(tok, "+")) { node = new_add(node, mul(&tok, tok->next), start); continue; }
        if (token_is(tok, "-")) { node = new_sub(node, mul(&tok, tok->next), start); continue; }
        *rest = tok;
        return node;
    }
}

static Node *mul(Token **rest, Token *tok)
{
    Node *node = cast(&tok, tok);
    for (;;) {
        Token *start = tok;
        if (token_is(tok, "*")) { node = new_binary(ND_MUL, node, cast(&tok, tok->next), start); continue; }
        if (token_is(tok, "/")) { node = new_binary(ND_DIV, node, cast(&tok, tok->next), start); continue; }
        if (token_is(tok, "%")) { node = new_binary(ND_MOD, node, cast(&tok, tok->next), start); continue; }
        *rest = tok;
        return node;
    }
}

static Node *cast(Token **rest, Token *tok)
{
    if (token_is(tok, "(") && is_typename(tok->next)) {
        Token *start = tok;
        Type *ty = typename_(&tok, tok->next);
        tok = token_skip(tok, ")");
        if (token_is(tok, "{")) return unary(rest, start); /* compound literal */
        Node *node = new_cast(cast(rest, tok), ty);
        node->tok = start;
        return node;
    }
    return unary(rest, tok);
}

static Node *unary(Token **rest, Token *tok)
{
    if (token_is(tok, "+")) return cast(rest, tok->next);
    if (token_is(tok, "-")) return new_unary(ND_NEG, cast(rest, tok->next), tok);
    if (token_is(tok, "&")) {
        Node *lhs = cast(rest, tok->next);
        add_type(lhs);
        if (lhs->kind == ND_MEMBER && lhs->member->is_bitfield) error_at_token(tok, "cannot take the address of a bitfield");
        return new_unary(ND_ADDR, lhs, tok);
    }
    if (token_is(tok, "*")) {
        Node *node = cast(rest, tok->next);
        add_type(node);
        if (node->ty->kind == TY_FUNC) return node;
        return new_unary(ND_DEREF, node, tok);
    }
    if (token_is(tok, "!")) return new_unary(ND_NOT, cast(rest, tok->next), tok);
    if (token_is(tok, "~")) return new_unary(ND_BITNOT, cast(rest, tok->next), tok);
    if (token_is(tok, "++")) return to_assign(new_add(unary(rest, tok->next), new_num(1, tok), tok));
    if (token_is(tok, "--")) return to_assign(new_sub(unary(rest, tok->next), new_num(1, tok), tok));
    if (token_is(tok, "&&")) error_at_token(tok, "label values are not supported");
    return postfix(rest, tok);
}

static void struct_members(Token **rest, Token *tok, Type *ty)
{
    Member head = {0};
    Member *cur = &head;
    int idx = 0;
    while (!token_is(tok, "}")) {
        VarAttr attr = {0};
        Type *basety = declspec(&tok, tok, &attr);
        int first = 1;
        /* Anonymous struct or union member. */
        if ((basety->kind == TY_STRUCT || basety->kind == TY_UNION) && token_consume(&tok, tok, ";")) {
            Member *mem = occ_alloc(sizeof(Member));
            mem->ty = basety;
            mem->idx = idx++;
            mem->align = attr.align ? attr.align : mem->ty->align;
            cur = cur->next = mem;
            continue;
        }
        while (!token_consume(&tok, tok, ";")) {
            if (!first) tok = token_skip(tok, ",");
            first = 0;
            Member *mem = occ_alloc(sizeof(Member));
            if (token_is(tok, ":")) {
                mem->ty = basety;
            } else {
                mem->ty = declarator(&tok, tok, basety);
                mem->name = mem->ty->name;
            }
            mem->idx = idx++;
            mem->align = attr.align ? attr.align : mem->ty->align;
            if (token_consume(&tok, tok, ":")) {
                mem->is_bitfield = 1;
                mem->bit_width = (int)eval(conditional(&tok, tok));
            }
            tok = skip_attributes(tok, NULL);
            cur = cur->next = mem;
        }
    }
    /* A flexible array member at the end. */
    if (cur != &head && cur->ty->kind == TY_ARRAY && cur->ty->array_len < 0) {
        cur->ty = array_of(cur->ty->base, 0);
        ty->is_flexible = 1;
    }
    *rest = tok->next;
    ty->members = head.next;
}

static Type *struct_union_decl(Token **rest, Token *tok)
{
    Type *ty = struct_type();
    tok = skip_attributes(tok, ty);
    Token *tag = NULL;
    if (tok->kind == TK_IDENT) {
        tag = tok;
        tok = tok->next;
    }
    if (tag && !token_is(tok, "{")) {
        *rest = tok;
        Type *ty2 = find_tag(tag);
        if (ty2) return ty2;
        ty->size = -1;
        push_tag_scope(tag, ty);
        return ty;
    }
    tok = token_skip(tok, "{");
    struct_members(&tok, tok, ty);
    *rest = skip_attributes(tok, ty);
    if (tag) {
        /* Complete an earlier incomplete declaration in this scope. */
        Type *ty2 = map_get2(&scope->tags, tag->loc, tag->len);
        if (ty2) {
            *ty2 = *ty;
            return ty2;
        }
        push_tag_scope(tag, ty);
    }
    return ty;
}

static Type *struct_decl(Token **rest, Token *tok)
{
    Type *ty = struct_union_decl(rest, tok);
    ty->kind = TY_STRUCT;
    if (ty->size < 0) return ty;
    /* Layout; bitfields fill units of their type from the high bit down,
     * as GCC does on big-endian PowerPC. */
    int bits = 0;
    for (Member *mem = ty->members; mem; mem = mem->next) {
        if (mem->is_bitfield && mem->bit_width == 0) {
            bits = align_to(bits, mem->ty->size * 8);
        } else if (mem->is_bitfield) {
            int sz = mem->ty->size;
            if (bits / (sz * 8) != (bits + mem->bit_width - 1) / (sz * 8)) bits = align_to(bits, sz * 8);
            mem->offset = (bits / 8) / sz * sz;
            mem->bit_offset = bits - mem->offset * 8;
            bits += mem->bit_width;
        } else {
            int align = ty->is_packed ? 1 : mem->align;
            bits = align_to(bits, align * 8);
            mem->offset = bits / 8;
            bits += mem->ty->size * 8;
        }
        if (!ty->is_packed && ty->align < mem->align) ty->align = mem->align;
    }
    ty->size = align_to(bits, ty->align * 8) / 8;
    return ty;
}

static Type *union_decl(Token **rest, Token *tok)
{
    Type *ty = struct_union_decl(rest, tok);
    ty->kind = TY_UNION;
    if (ty->size < 0) return ty;
    for (Member *mem = ty->members; mem; mem = mem->next) {
        if (ty->align < mem->align) ty->align = mem->align;
        if (ty->size < mem->ty->size) ty->size = mem->ty->size;
        if (mem->is_bitfield) {
            mem->offset = 0;
            mem->bit_offset = 0;
        }
    }
    ty->size = align_to(ty->size, ty->align);
    return ty;
}

static Member *get_struct_member(Type *ty, Token *tok)
{
    for (Member *mem = ty->members; mem; mem = mem->next) {
        if ((mem->ty->kind == TY_STRUCT || mem->ty->kind == TY_UNION) && !mem->name) {
            if (get_struct_member(mem->ty, tok)) return mem;
            continue;
        }
        if (mem->name && mem->name->len == tok->len && !strncmp(mem->name->loc, tok->loc, (size_t)tok->len))
            return mem;
    }
    return NULL;
}

static Node *struct_ref(Node *node, Token *tok)
{
    add_type(node);
    if (node->ty->kind != TY_STRUCT && node->ty->kind != TY_UNION) error_at_token(node->tok, "not a struct nor a union");
    Type *ty = node->ty;
    for (;;) {
        Member *mem = get_struct_member(ty, tok);
        if (!mem) error_at_token(tok, "no such member");
        node = new_unary(ND_MEMBER, node, tok);
        node->member = mem;
        if (mem->name) break;
        ty = mem->ty;
    }
    return node;
}

/* x++ becomes (typeof x)((x += 1) - 1) */
static Node *new_inc_dec(Node *node, Token *tok, int addend)
{
    add_type(node);
    return new_cast(new_add(to_assign(new_add(node, new_num(addend, tok), tok)), new_num(-addend, tok), tok), node->ty);
}

static Node *postfix(Token **rest, Token *tok)
{
    if (token_is(tok, "(") && is_typename(tok->next)) {
        /* Compound literal. */
        Token *start = tok;
        Type *ty = typename_(&tok, tok->next);
        tok = token_skip(tok, ")");
        if (scope->next == NULL) {
            Obj *var = new_anon_gvar(ty);
            gvar_initializer(rest, tok, var);
            return new_var_node(var, start);
        }
        Obj *var = new_lvar("", ty);
        Node *lhs = lvar_initializer(rest, tok, var);
        Node *rhs = new_var_node(var, tok);
        return new_binary(ND_COMMA, lhs, rhs, start);
    }
    Node *node = primary(&tok, tok);
    for (;;) {
        if (token_is(tok, "(")) {
            node = funcall(&tok, tok->next, node);
            continue;
        }
        if (token_is(tok, "[")) {
            Token *start = tok;
            Node *idx = expr(&tok, tok->next);
            tok = token_skip(tok, "]");
            node = new_unary(ND_DEREF, new_add(node, idx, start), start);
            continue;
        }
        if (token_is(tok, ".")) {
            node = struct_ref(node, tok->next);
            tok = tok->next->next;
            continue;
        }
        if (token_is(tok, "->")) {
            node = new_unary(ND_DEREF, node, tok);
            node = struct_ref(node, tok->next);
            tok = tok->next->next;
            continue;
        }
        if (token_is(tok, "++")) {
            node = new_inc_dec(node, tok, 1);
            tok = tok->next;
            continue;
        }
        if (token_is(tok, "--")) {
            node = new_inc_dec(node, tok, -1);
            tok = tok->next;
            continue;
        }
        *rest = tok;
        return node;
    }
}

static Node *funcall(Token **rest, Token *tok, Node *fn)
{
    add_type(fn);
    if (fn->ty->kind != TY_FUNC && (fn->ty->kind != TY_PTR || fn->ty->base->kind != TY_FUNC))
        error_at_token(fn->tok, "not a function");
    Type *ty = fn->ty->kind == TY_FUNC ? fn->ty : fn->ty->base;
    Type *param_ty = ty->has_prototype ? ty->params : NULL;
    Node head = {0};
    Node *cur = &head;
    while (!token_is(tok, ")")) {
        if (cur != &head) tok = token_skip(tok, ",");
        Node *arg = assign(&tok, tok);
        add_type(arg);
        if (!param_ty && !ty->is_variadic && ty->has_prototype) error_at_token(tok, "too many arguments");
        if (param_ty) {
            if (param_ty->kind != TY_STRUCT && param_ty->kind != TY_UNION) arg = new_cast(arg, param_ty);
            param_ty = param_ty->next;
        } else if (arg->ty->kind == TY_FLOAT) {
            arg = new_cast(arg, ty_double);
        } else if (is_integer(arg->ty) && arg->ty->size < 4) {
            arg = new_cast(arg, ty_int);
        } else if (arg->ty->kind == TY_ARRAY) {
            arg = new_cast(arg, pointer_to(arg->ty->base));
        } else if (arg->ty->kind == TY_FUNC) {
            arg = new_cast(arg, pointer_to(arg->ty));
        }
        cur = cur->next = arg;
    }
    if (param_ty) error_at_token(tok, "too few arguments");
    *rest = token_skip(tok, ")");
    Node *node = new_unary(ND_FUNCALL, fn, tok);
    node->func_ty = ty;
    node->ty = ty->return_ty;
    node->args = head.next;
    if (node->ty->kind == TY_STRUCT || node->ty->kind == TY_UNION) node->ret_buffer = new_lvar("", node->ty);
    return node;
}

static Node *primary(Token **rest, Token *tok)
{
    Token *start = tok;
    if (token_is(tok, "(") && token_is(tok->next, "{")) {
        /* GNU statement expression. */
        Node *node = new_node(ND_STMT_EXPR, tok);
        node->body = compound_stmt(&tok, tok->next->next)->body;
        *rest = token_skip(tok, ")");
        return node;
    }
    if (token_is(tok, "(")) {
        Node *node = expr(&tok, tok->next);
        *rest = token_skip(tok, ")");
        return node;
    }
    if (token_is(tok, "sizeof") && token_is(tok->next, "(") && is_typename(tok->next->next)) {
        Type *ty = typename_(&tok, tok->next->next);
        *rest = token_skip(tok, ")");
        if (ty->size < 0) error_at_token(start, "sizeof of an incomplete type");
        return new_ulong(ty->size, start);
    }
    if (token_is(tok, "sizeof")) {
        Node *node = unary(rest, tok->next);
        add_type(node);
        return new_ulong(node->ty->size, tok);
    }
    if (token_is(tok, "_Alignof") && token_is(tok->next, "(") && is_typename(tok->next->next)) {
        Type *ty = typename_(&tok, tok->next->next);
        *rest = token_skip(tok, ")");
        return new_ulong(ty->align, tok);
    }
    if (token_is(tok, "_Alignof")) {
        Node *node = unary(rest, tok->next);
        add_type(node);
        return new_ulong(node->ty->align, tok);
    }
    if (token_is(tok, "__builtin_va_start")) {
        Node *node = new_node(ND_VA_START, tok);
        tok = token_skip(tok->next, "(");
        node->lhs = assign(&tok, tok);
        if (token_is(tok, ",")) assign(&tok, tok->next);
        *rest = token_skip(tok, ")");
        node->ty = ty_void;
        return node;
    }
    if (token_is(tok, "__builtin_va_arg")) {
        Node *node = new_node(ND_VA_ARG, tok);
        tok = token_skip(tok->next, "(");
        node->lhs = assign(&tok, tok);
        tok = token_skip(tok, ",");
        Type *ty = typename_(&tok, tok);
        *rest = token_skip(tok, ")");
        node->ty = pointer_to(ty);
        return new_unary(ND_DEREF, node, start);
    }
    if (token_is(tok, "__builtin_va_end")) {
        tok = token_skip(tok->next, "(");
        Node *node = assign(&tok, tok);
        *rest = token_skip(tok, ")");
        return new_cast(node, ty_void);
    }
    if (token_is(tok, "__builtin_va_copy")) {
        tok = token_skip(tok->next, "(");
        Node *dst = assign(&tok, tok);
        tok = token_skip(tok, ",");
        Node *src = assign(&tok, tok);
        *rest = token_skip(tok, ")");
        return new_binary(ND_ASSIGN, dst, src, start);
    }
    if (token_is(tok, "__builtin_offsetof")) {
        tok = token_skip(tok->next, "(");
        Type *ty = typename_(&tok, tok);
        tok = token_skip(tok, ",");
        int offset = 0;
        for (;;) {
            Member *mem = get_struct_member(ty, tok);
            if (!mem) error_at_token(tok, "no such member");
            offset += mem->offset;
            ty = mem->ty;
            if (mem->name) tok = tok->next;
            if (!token_is(tok, ".")) break;
            tok = tok->next;
        }
        *rest = token_skip(tok, ")");
        return new_ulong(offset, start);
    }
    if (token_is(tok, "__builtin_expect")) {
        tok = token_skip(tok->next, "(");
        Node *node = assign(&tok, tok);
        tok = token_skip(tok, ",");
        assign(&tok, tok);
        *rest = token_skip(tok, ")");
        return node;
    }
    if (token_is(tok, "__builtin_constant_p")) {
        tok = token_skip(tok->next, "(");
        Node *node = assign(&tok, tok);
        *rest = token_skip(tok, ")");
        return new_num(is_const_expr(node), start);
    }
    if (token_is(tok, "__syscall")) {
        /* __syscall(number, a0, ..., a5): the Open400i system call. */
        Node *node = new_node(ND_SYSCALL, tok);
        tok = token_skip(tok->next, "(");
        Node head = {0};
        Node *cur = &head;
        int count = 0;
        while (!token_is(tok, ")")) {
            if (cur != &head) tok = token_skip(tok, ",");
            cur = cur->next = new_cast(assign(&tok, tok), ty_long);
            count++;
        }
        if (count < 1 || count > 7) error_at_token(start, "__syscall takes a number and up to 6 arguments");
        node->args = head.next;
        *rest = token_skip(tok, ")");
        return node;
    }
    if (tok->kind == TK_IDENT) {
        VarScope *sc = find_var(tok);
        *rest = tok->next;
        if (sc) {
            if (sc->var) {
                sc->var->is_used = 1;
                return new_var_node(sc->var, tok);
            }
            if (sc->enum_ty) return new_num(sc->enum_val, tok);
        }
        if (token_is(tok->next, "(")) {
            /* An implicit declaration: int name(). */
            warn_at_token(tok, "implicit declaration of a function");
            Type *ty = func_type(ty_int);
            ty->is_variadic = 1;
            char *name = token_text(tok);
            Scope *saved = scope;
            while (scope->next) scope = scope->next;
            Obj *fn = new_gvar(name, ty);
            scope = saved;
            fn->is_function = 1;
            fn->is_definition = 0;
            fn->is_static = 0;
            fn->is_used = 1;
            map_put2(&global_names, name, (int)strlen(name), fn);
            return new_var_node(fn, tok);
        }
        error_at_token(tok, "undefined variable");
    }
    if (tok->kind == TK_STR) {
        Obj *var = new_string_literal(tok->str, tok->ty);
        *rest = tok->next;
        return new_var_node(var, tok);
    }
    if (tok->kind == TK_NUM) {
        Node *node;
        if (is_flonum(tok->ty)) {
            node = new_node(ND_NUM, tok);
            node->fval = tok->fval;
        } else {
            node = new_num(tok->val, tok);
        }
        node->ty = tok->ty;
        *rest = tok->next;
        return node;
    }
    error_at_token(tok, "expected an expression");
    return NULL;
}

static Token *parse_typedef(Token *tok, Type *basety)
{
    int first = 1;
    while (!token_consume(&tok, tok, ";")) {
        if (!first) tok = token_skip(tok, ",");
        first = 0;
        Type *ty = declarator(&tok, tok, basety);
        if (!ty->name) error_at_token(ty->name_pos, "typedef name omitted");
        push_scope(get_ident(ty->name))->type_def = ty;
    }
    return tok;
}

static void create_param_lvars(Type *param)
{
    if (param) {
        create_param_lvars(param->next);
        if (!param->name) error_at_token(param->name_pos, "parameter name omitted");
        new_lvar(get_ident(param->name), param);
    }
}

static void resolve_goto_labels(void)
{
    for (Node *x = gotos; x; x = x->goto_next) {
        for (Node *y = labels; y; y = y->goto_next) {
            if (!strcmp(x->label, y->label)) {
                x->unique_label = y->unique_label;
                break;
            }
        }
        if (x->unique_label == NULL) error_at_token(x->tok->next, "use of undeclared label");
    }
    gotos = labels = NULL;
}

static Obj *find_func(char *name)
{
    Scope *sc = scope;
    while (sc->next) sc = sc->next;
    VarScope *sc2 = map_get2(&sc->vars, name, (int)strlen(name));
    if (sc2 && sc2->var && sc2->var->is_function) return sc2->var;
    return NULL;
}

/* K&R parameter declarations between ")" and "{". */
static Token *kr_params(Token *tok, Type *fn_ty)
{
    while (!token_is(tok, "{")) {
        Type *basety = declspec(&tok, tok, NULL);
        int first = 1;
        while (!token_consume(&tok, tok, ";")) {
            if (!first) tok = token_skip(tok, ",");
            first = 0;
            Type *ty = declarator(&tok, tok, basety);
            if (ty->kind == TY_ARRAY) {
                Token *name = ty->name;
                ty = pointer_to(ty->base);
                ty->name = name;
            }
            for (Type *p = fn_ty->params; p; p = p->next) {
                if (p->name && ty->name && p->name->len == ty->name->len &&
                    !strncmp(p->name->loc, ty->name->loc, (size_t)p->name->len)) {
                    Type *next = p->next;
                    Token *name = p->name;
                    *p = *copy_type(ty);
                    if (p->kind == TY_FLOAT) *p = *copy_type(ty_double);
                    p->next = next;
                    p->name = name;
                }
            }
        }
    }
    return tok;
}

static Token *function(Token *tok, Type *basety, VarAttr *attr)
{
    Type *ty = declarator(&tok, tok, basety);
    if (!ty->name) error_at_token(ty->name_pos, "function name omitted");
    char *name_str = get_ident(ty->name);
    Obj *fn = find_func(name_str);
    if (fn) {
        if (!fn->is_function) error_at_token(tok, "redeclared as a different kind of symbol");
        if (fn->is_definition && token_is(tok, "{")) error_at_token(tok, "redefinition of %s", name_str);
        if (!fn->is_definition) {
            fn->ty = ty;
            fn->is_static = attr->is_static || (fn->is_static && !attr->is_extern);
        }
        if (token_is(tok, "{") || (!token_is(tok, ";") && !token_is(tok, ","))) fn->ty = ty;
    } else {
        fn = new_gvar(name_str, ty);
        fn->is_function = 1;
        fn->is_definition = 0;
        fn->is_static = attr->is_static || (attr->is_inline && !attr->is_extern);
        fn->is_inline = attr->is_inline;
        map_put2(&global_names, name_str, (int)strlen(name_str), fn);
    }
    fn->tok = ty->name;
    if (token_consume(&tok, tok, ";")) return tok;
    if (token_is(tok, ",")) {
        /* int f(void), g(void); */
        while (token_consume(&tok, tok, ",")) {
            Type *ty2 = declarator(&tok, tok, basety);
            char *name2 = get_ident(ty2->name);
            if (!find_func(name2)) {
                Obj *f2 = new_gvar(name2, ty2);
                f2->is_function = ty2->kind == TY_FUNC;
                f2->is_definition = 0;
                f2->is_static = attr->is_static;
                map_put2(&global_names, name2, (int)strlen(name2), f2);
            }
        }
        return token_skip(tok, ";");
    }
    if (!token_is(tok, "{")) tok = kr_params(tok, ty);
    fn->ty = ty;
    fn->is_definition = 1;
    current_fn = fn;
    locals = NULL;
    enter_scope();
    create_param_lvars(ty->params);
    fn->params = locals;
    if (ty->is_variadic) fn->va_area = new_lvar("__va_area__", ty_long);
    tok = token_skip(tok, "{");
    /* __func__ */
    push_scope("__func__")->var = new_string_literal(fn->name, array_of(ty_char, (int)strlen(fn->name) + 1));
    push_scope("__FUNCTION__")->var = find_var(&(Token){TK_IDENT, NULL, "__func__", 8})->var;
    fn->body = compound_stmt(&tok, tok);
    fn->locals = locals;
    leave_scope();
    resolve_goto_labels();
    return tok;
}

static Token *global_variable(Token *tok, Type *basety, VarAttr *attr)
{
    int first = 1;
    while (!token_consume(&tok, tok, ";")) {
        if (!first) tok = token_skip(tok, ",");
        first = 0;
        Type *ty = declarator(&tok, tok, basety);
        if (!ty->name) error_at_token(ty->name_pos, "variable name omitted");
        char *name = get_ident(ty->name);
        if (ty->kind == TY_FUNC) {
            if (!find_func(name)) {
                Obj *fn = new_gvar(name, ty);
                fn->is_function = 1;
                fn->is_definition = 0;
                fn->is_static = attr->is_static;
                map_put2(&global_names, name, (int)strlen(name), fn);
            }
            continue;
        }
        Obj *var = map_get2(&global_names, name, (int)strlen(name));
        if (var && !var->is_function) {
            /* A redeclaration (extern int x; int x = 1;). */
            push_scope(name)->var = var;
            if (ty->kind == TY_ARRAY && ty->array_len >= 0) var->ty = ty;
            if (!attr->is_extern) {
                var->is_definition = 1;
                var->is_static = attr->is_static;
            }
        } else {
            var = new_gvar(name, ty);
            var->is_definition = !attr->is_extern;
            var->is_static = attr->is_static;
            map_put2(&global_names, name, (int)strlen(name), var);
        }
        if (attr->align) var->align = attr->align;
        if (token_is(tok, "=")) {
            if (var->init_data) error_at_token(tok, "redefinition of %s", name);
            gvar_initializer(&tok, tok->next, var);
            var->is_definition = 1;
        } else if (!attr->is_extern) {
            var->is_tentative = 1;
        }
    }
    return tok;
}

static int is_function(Token *tok)
{
    if (token_is(tok, ";")) return 0;
    Type dummy = {0};
    Type *ty = declarator(&tok, tok, &dummy);
    return ty->kind == TY_FUNC;
}

Obj *find_global(const char *name)
{
    /* An external definition from any unit, else any external declaration. */
    Obj *found = NULL;
    for (Obj *o = globals; o; o = o->next) {
        if (o->is_static || strcmp(o->name, name) != 0) continue;
        if (o->is_definition) return o;
        if (!found) found = o;
    }
    return found;
}

Obj *parse(Token *tok)
{
    scope = &global_scope_storage;
    while (tok->kind != TK_EOF) {
        if (token_is(tok, ";")) {
            tok = tok->next;
            continue;
        }
        if (token_is(tok, "_Static_assert")) {
            tok = token_skip(tok->next, "(");
            int64_t v = eval(conditional(&tok, tok));
            if (token_is(tok, ",")) tok = tok->next->next;
            tok = token_skip(tok, ")");
            tok = token_skip(tok, ";");
            if (!v) error_at_token(tok, "static assertion failed");
            continue;
        }
        VarAttr attr = {0};
        Type *basety = declspec(&tok, tok, &attr);
        if (attr.is_typedef) {
            tok = parse_typedef(tok, basety);
            continue;
        }
        if (is_function(tok)) {
            tok = function(tok, basety, &attr);
            continue;
        }
        tok = global_variable(tok, basety, &attr);
    }
    return globals;
}
