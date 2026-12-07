/* occ: C types for PPC64 ELFv2 big-endian (LP64, unsigned char). */
#include "occ.h"

static Type type_void = {TY_VOID, 1, 1, 0};
static Type type_bool = {TY_BOOL, 1, 1, 1};
static Type type_char = {TY_CHAR, 1, 1, 1};
static Type type_schar = {TY_CHAR, 1, 1, 0};
static Type type_uchar = {TY_CHAR, 1, 1, 1};
static Type type_short = {TY_SHORT, 2, 2, 0};
static Type type_ushort = {TY_SHORT, 2, 2, 1};
static Type type_int = {TY_INT, 4, 4, 0};
static Type type_uint = {TY_INT, 4, 4, 1};
static Type type_long = {TY_LONG, 8, 8, 0};
static Type type_ulong = {TY_LONG, 8, 8, 1};
static Type type_float = {TY_FLOAT, 4, 4, 0};
static Type type_double = {TY_DOUBLE, 8, 8, 0};

Type *ty_void = &type_void;
Type *ty_bool = &type_bool;
Type *ty_char = &type_char;
Type *ty_schar = &type_schar;
Type *ty_uchar = &type_uchar;
Type *ty_short = &type_short;
Type *ty_ushort = &type_ushort;
Type *ty_int = &type_int;
Type *ty_uint = &type_uint;
Type *ty_long = &type_long;
Type *ty_ulong = &type_ulong;
Type *ty_float = &type_float;
Type *ty_double = &type_double;

static Type *new_type(TypeKind kind, int size, int align)
{
    Type *ty = occ_alloc(sizeof(Type));
    ty->kind = kind;
    ty->size = size;
    ty->align = align;
    return ty;
}

int is_integer(Type *ty)
{
    TypeKind k = ty->kind;
    return k == TY_BOOL || k == TY_CHAR || k == TY_SHORT || k == TY_INT || k == TY_LONG || k == TY_ENUM;
}

int is_flonum(Type *ty)
{
    return ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE;
}

int is_numeric(Type *ty)
{
    return is_integer(ty) || is_flonum(ty);
}

int is_compatible(Type *a, Type *b)
{
    if (a == b) return 1;
    if (a->origin) return is_compatible(a->origin, b);
    if (b->origin) return is_compatible(a, b->origin);
    if (a->kind != b->kind) return 0;
    switch (a->kind) {
    case TY_CHAR:
    case TY_SHORT:
    case TY_INT:
    case TY_LONG:
        return a->is_unsigned == b->is_unsigned;
    case TY_FLOAT:
    case TY_DOUBLE:
        return 1;
    case TY_PTR:
        return is_compatible(a->base, b->base);
    case TY_FUNC: {
        if (!is_compatible(a->return_ty, b->return_ty)) return 0;
        if (a->is_variadic != b->is_variadic) return 0;
        Type *p1 = a->params, *p2 = b->params;
        for (; p1 && p2; p1 = p1->next, p2 = p2->next)
            if (!is_compatible(p1, p2)) return 0;
        return p1 == NULL && p2 == NULL;
    }
    case TY_ARRAY:
        if (!is_compatible(a->base, b->base)) return 0;
        return a->array_len < 0 || b->array_len < 0 || a->array_len == b->array_len;
    default:
        return 0;
    }
}

Type *copy_type(Type *ty)
{
    Type *copy = occ_alloc(sizeof(Type));
    *copy = *ty;
    copy->origin = ty;
    return copy;
}

Type *pointer_to(Type *base)
{
    Type *ty = new_type(TY_PTR, 8, 8);
    ty->base = base;
    ty->is_unsigned = 1;
    return ty;
}

Type *func_type(Type *return_ty)
{
    Type *ty = new_type(TY_FUNC, 1, 1);
    ty->return_ty = return_ty;
    return ty;
}

Type *array_of(Type *base, int length)
{
    Type *ty = new_type(TY_ARRAY, base->size * (length < 0 ? 0 : length), base->align);
    ty->base = base;
    ty->array_len = length;
    return ty;
}

Type *enum_type(void)
{
    return new_type(TY_ENUM, 4, 4);
}

Type *struct_type(void)
{
    return new_type(TY_STRUCT, 0, 1);
}

static Type *common_type(Type *a, Type *b)
{
    if (a->base) return pointer_to(a->base);
    if (a->kind == TY_FUNC) return pointer_to(a);
    if (b->kind == TY_FUNC) return pointer_to(b);
    if (a->kind == TY_DOUBLE || b->kind == TY_DOUBLE) return ty_double;
    if (a->kind == TY_FLOAT || b->kind == TY_FLOAT) return ty_float;
    if (a->size < 4) a = ty_int;
    if (b->size < 4) b = ty_int;
    if (a->kind == TY_ENUM) a = ty_int;
    if (b->kind == TY_ENUM) b = ty_int;
    if (a->size != b->size) return a->size < b->size ? b : a;
    if (b->is_unsigned) return b;
    return a;
}

static Node *cast_node(Node *expr, Type *ty)
{
    add_type(expr);
    Node *node = occ_alloc(sizeof(Node));
    node->kind = ND_CAST;
    node->tok = expr->tok;
    node->lhs = expr;
    node->ty = copy_type(ty);
    return node;
}

static void usual_arith_conv(Node **lhs, Node **rhs)
{
    Type *ty = common_type((*lhs)->ty, (*rhs)->ty);
    *lhs = cast_node(*lhs, ty);
    *rhs = cast_node(*rhs, ty);
}

void add_type(Node *node)
{
    if (!node) return;
    int typed = node->ty != NULL;
    add_type(node->lhs);
    add_type(node->rhs);
    add_type(node->cond);
    add_type(node->then);
    add_type(node->els);
    add_type(node->init);
    add_type(node->inc);
    for (Node *n = node->body; n; n = n->next) add_type(n);
    for (Node *n = node->args; n; n = n->next) add_type(n);
    if (typed) return;

    switch (node->kind) {
    case ND_NUM:
        node->ty = ty_int;
        return;
    case ND_ADD:
    case ND_SUB:
    case ND_MUL:
    case ND_DIV:
    case ND_MOD:
    case ND_BITAND:
    case ND_BITOR:
    case ND_BITXOR:
        usual_arith_conv(&node->lhs, &node->rhs);
        node->ty = node->lhs->ty;
        return;
    case ND_NEG: {
        Type *ty = common_type(ty_int, node->lhs->ty);
        node->lhs = cast_node(node->lhs, ty);
        node->ty = ty;
        return;
    }
    case ND_ASSIGN:
        if (node->lhs->ty->kind == TY_ARRAY) error_at_token(node->lhs->tok, "not an lvalue");
        if (node->lhs->ty->kind != TY_STRUCT && node->lhs->ty->kind != TY_UNION)
            node->rhs = cast_node(node->rhs, node->lhs->ty);
        node->ty = node->lhs->ty;
        return;
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
        usual_arith_conv(&node->lhs, &node->rhs);
        node->ty = ty_int;
        return;
    case ND_FUNCALL:
        node->ty = node->func_ty->return_ty;
        return;
    case ND_NOT:
    case ND_LOGOR:
    case ND_LOGAND:
        node->ty = ty_int;
        return;
    case ND_BITNOT:
    case ND_SHL:
    case ND_SHR: {
        Type *ty = node->lhs->ty;
        if (ty->size < 4 || ty->kind == TY_ENUM || ty->kind == TY_BOOL) {
            node->lhs = cast_node(node->lhs, ty_int);
            ty = ty_int;
        }
        node->ty = ty;
        return;
    }
    case ND_VAR:
        node->ty = node->var->ty;
        return;
    case ND_COND:
        if (node->then->ty->kind == TY_VOID || node->els->ty->kind == TY_VOID) {
            node->ty = ty_void;
        } else if ((node->then->ty->kind == TY_STRUCT || node->then->ty->kind == TY_UNION)) {
            node->ty = node->then->ty;
        } else if (node->then->ty->base && is_integer(node->els->ty)) {
            node->ty = pointer_to(node->then->ty->base);
            node->els = cast_node(node->els, node->ty);
        } else if (node->els->ty->base && is_integer(node->then->ty)) {
            node->ty = pointer_to(node->els->ty->base);
            node->then = cast_node(node->then, node->ty);
        } else {
            usual_arith_conv(&node->then, &node->els);
            node->ty = node->then->ty;
        }
        return;
    case ND_COMMA:
        node->ty = node->rhs->ty;
        return;
    case ND_MEMBER:
        node->ty = node->member->ty;
        return;
    case ND_ADDR: {
        Type *ty = node->lhs->ty;
        if (ty->kind == TY_ARRAY)
            node->ty = pointer_to(ty->base);
        else
            node->ty = pointer_to(ty);
        return;
    }
    case ND_DEREF:
        if (!node->lhs->ty->base) error_at_token(node->tok, "invalid pointer dereference");
        if (node->lhs->ty->base->kind == TY_VOID) error_at_token(node->tok, "dereferencing a void pointer");
        node->ty = node->lhs->ty->base;
        return;
    case ND_STMT_EXPR:
        if (node->body) {
            Node *stmt = node->body;
            while (stmt->next) stmt = stmt->next;
            if (stmt->kind == ND_EXPR_STMT) {
                node->ty = stmt->lhs->ty;
                return;
            }
        }
        node->ty = ty_void;
        return;
    case ND_LABEL_VAL:
        node->ty = pointer_to(ty_void);
        return;
    case ND_SYSCALL:
        node->ty = ty_long;
        return;
    default:
        return;
    }
}
