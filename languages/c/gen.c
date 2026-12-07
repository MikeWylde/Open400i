/*
 * occ: PPC64 code generator and ELF writer.
 *
 * A simple stack-machine scheme: every expression leaves its value in r3
 * (integers, pointers) or f1 (float, double); temporaries are pushed on the
 * machine stack 16 bytes at a time. r31 is the frame pointer, r1 the stack
 * pointer; r2 (the TOC) is never used because a program is one static
 * image at 0x10000000 and addresses are built with lis/ori.
 *
 * Calls follow ELFv2 for integer and floating arguments: r3-r10, f1-f13,
 * and a parameter save area (32-byte header + 8 bytes per argument, at
 * least 64) that every call provides. Structs travel by address (a
 * simplification: callers pass the address of the value, callees copy it,
 * and a struct result is written through a hidden first argument).
 *
 * Frame of a function (r31 = r1 after the prologue, S = frame size):
 *   r31+0     back chain        r31+16  (callee's LR save, unused)
 *   r31+32 .. locals            r31+S-8 saved r31
 *   r31+S     caller's frame (LR saved at r31+S+16, arguments at r31+S+32)
 */
#include "occ.h"

int occ_optimize;

#define TEXT_BASE 0x10000000ULL
#define FILE_TEXT_OFFSET 0x1000U

static uint32_t *code;
static int code_len, code_cap;
static char *ret_label; /* the current function's return label */
static Obj *current_fn;
static int label_counter;
static int depth; /* pushed temporaries, for checking */

/* ---- label map ---- */
typedef struct LabelEntry LabelEntry;
struct LabelEntry {
    LabelEntry *next;
    char *name;
    int index;
};
#define LABEL_BUCKETS 4096
static LabelEntry *label_table[LABEL_BUCKETS];

static unsigned label_hash(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h % LABEL_BUCKETS;
}

static void define_label(char *name)
{
    LabelEntry *e = occ_alloc(sizeof(LabelEntry));
    e->name = name;
    e->index = code_len;
    unsigned h = label_hash(name);
    e->next = label_table[h];
    label_table[h] = e;
}

static int find_label(char *name)
{
    for (LabelEntry *e = label_table[label_hash(name)]; e; e = e->next)
        if (strcmp(e->name, name) == 0) return e->index;
    return -1;
}

static char *new_label(void)
{
    return occ_format(".Lg%d", label_counter++);
}

/* ---- fixups ---- */
typedef enum { FX_BRANCH, FX_CALL, FX_ADDR } FixKind;
typedef struct Fixup Fixup;
struct Fixup {
    Fixup *next;
    FixKind kind;
    int index;
    char *label;     /* FX_BRANCH */
    Obj *obj;        /* FX_CALL, FX_ADDR */
    char *name;      /* FX_ADDR by name (data relocations) */
    int64_t addend;
};
static Fixup *fixups;

static void emit(uint32_t word)
{
    if (code_len == code_cap) {
        code_cap = code_cap ? code_cap * 2 : 4096;
        uint32_t *bigger = realloc(code, sizeof(uint32_t) * (size_t)code_cap);
        if (bigger == NULL) occ_fatal("out of memory");
        code = bigger;
    }
    code[code_len++] = word;
}

static void add_fixup(FixKind kind, char *label, Obj *obj, int64_t addend)
{
    Fixup *f = occ_alloc(sizeof(Fixup));
    f->kind = kind;
    f->index = code_len;
    f->label = label;
    f->obj = obj;
    f->addend = addend;
    f->next = fixups;
    fixups = f;
}

/* ---- instruction encodings ---- */
#define R0 0
#define SP 1
#define FP 31

static uint32_t d_form(int op, int rt, int ra, int imm)
{
    return ((uint32_t)op << 26) | ((uint32_t)rt << 21) | ((uint32_t)ra << 16) | ((uint32_t)imm & 0xffff);
}

static uint32_t ds_form(int op, int rt, int ra, int imm, int xo)
{
    return ((uint32_t)op << 26) | ((uint32_t)rt << 21) | ((uint32_t)ra << 16) | ((uint32_t)imm & 0xfffc) | (uint32_t)xo;
}

static uint32_t x_form(int op, int rt, int ra, int rb, int xo)
{
    return ((uint32_t)op << 26) | ((uint32_t)rt << 21) | ((uint32_t)ra << 16) | ((uint32_t)rb << 11) | ((uint32_t)xo << 1);
}

static uint32_t md_form(int rs, int ra, int sh, int m, int xo)
{
    uint32_t mfield = (uint32_t)(((m & 31) << 1) | ((m >> 5) & 1));
    return (30u << 26) | ((uint32_t)rs << 21) | ((uint32_t)ra << 16) | ((uint32_t)(sh & 31) << 11) |
           (mfield << 5) | ((uint32_t)xo << 2) | ((uint32_t)((sh >> 5) & 1) << 1);
}

static void addi(int rt, int ra, int imm) { emit(d_form(14, rt, ra, imm)); }
static void addis(int rt, int ra, int imm) { emit(d_form(15, rt, ra, imm)); }
static void li(int rt, int imm) { addi(rt, 0, imm); }
static void ori(int ra, int rs, int imm) { emit(d_form(24, rs, ra, imm)); }
static void oris(int ra, int rs, int imm) { emit(d_form(25, rs, ra, imm)); }
static void mr(int ra, int rs) { emit(x_form(31, rs, ra, rs, 444)); }
static void add_(int rt, int ra, int rb) { emit(x_form(31, rt, ra, rb, 266)); }
static void subf(int rt, int ra, int rb) { emit(x_form(31, rt, ra, rb, 40)); } /* rt = rb - ra */
static void mulld(int rt, int ra, int rb) { emit(x_form(31, rt, ra, rb, 233)); }
static void divd(int rt, int ra, int rb) { emit(x_form(31, rt, ra, rb, 489)); }
static void divdu(int rt, int ra, int rb) { emit(x_form(31, rt, ra, rb, 457)); }
static void neg(int rt, int ra) { emit(x_form(31, rt, ra, 0, 104)); }
static void and_(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 28)); }
static void or_(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 444)); }
static void xor_(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 316)); }
static void nor_(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 124)); }
static void andc(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 60)); }
static void sld(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 27)); }
static void srd(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 539)); }
static void srad(int ra, int rs, int rb) { emit(x_form(31, rs, ra, rb, 794)); }
static void extsb(int ra, int rs) { emit(x_form(31, rs, ra, 0, 954)); }
static void extsh(int ra, int rs) { emit(x_form(31, rs, ra, 0, 922)); }
static void extsw(int ra, int rs) { emit(x_form(31, rs, ra, 0, 986)); }
static void rldicl(int ra, int rs, int sh, int mb) { emit(md_form(rs, ra, sh, mb, 0)); }
static void rldicr(int ra, int rs, int sh, int me) { emit(md_form(rs, ra, sh, me, 1)); }
static void clrldi(int ra, int rs, int n) { rldicl(ra, rs, 0, n); }
static void sldi(int ra, int rs, int n) { rldicr(ra, rs, n, 63 - n); }
static void srdi(int ra, int rs, int n) { if (n) rldicl(ra, rs, 64 - n, n); else mr(ra, rs); }
static void sradi(int ra, int rs, int n)
{
    /* XS form: opcode 31, xo 413 (9 bits), sh split. */
    emit((31u << 26) | ((uint32_t)rs << 21) | ((uint32_t)ra << 16) | ((uint32_t)(n & 31) << 11) |
         (413u << 2) | ((uint32_t)((n >> 5) & 1) << 1));
}
static void cmpd(int ra, int rb) { emit((31u << 26) | (1u << 21) | ((uint32_t)ra << 16) | ((uint32_t)rb << 11)); }
static void cmpld(int ra, int rb) { emit((31u << 26) | (1u << 21) | ((uint32_t)ra << 16) | ((uint32_t)rb << 11) | (32u << 1)); }
static void cmpdi(int ra, int imm) { emit((11u << 26) | (1u << 21) | ((uint32_t)ra << 16) | ((uint32_t)imm & 0xffff)); }
static void isel(int rt, int ra, int rb, int bc) { emit((31u << 26) | ((uint32_t)rt << 21) | ((uint32_t)ra << 16) | ((uint32_t)rb << 11) | ((uint32_t)bc << 6) | (15u << 1)); }
static void ld(int rt, int ra, int off) { emit(ds_form(58, rt, ra, off, 0)); }
static void lwa(int rt, int ra, int off) { emit(ds_form(58, rt, ra, off, 2)); }
static void std_(int rs, int ra, int off) { emit(ds_form(62, rs, ra, off, 0)); }
static void stdu(int rs, int ra, int off) { emit(ds_form(62, rs, ra, off, 1)); }
static void lbz(int rt, int ra, int off) { emit(d_form(34, rt, ra, off)); }
static void lhz(int rt, int ra, int off) { emit(d_form(40, rt, ra, off)); }
static void lha(int rt, int ra, int off) { emit(d_form(42, rt, ra, off)); }
static void lwz(int rt, int ra, int off) { emit(d_form(32, rt, ra, off)); }
static void stb(int rs, int ra, int off) { emit(d_form(38, rs, ra, off)); }
static void sth(int rs, int ra, int off) { emit(d_form(44, rs, ra, off)); }
static void stw(int rs, int ra, int off) { emit(d_form(36, rs, ra, off)); }
static void lbzu(int rt, int ra, int off) { emit(d_form(35, rt, ra, off)); }
static void stbu(int rs, int ra, int off) { emit(d_form(39, rs, ra, off)); }
static void lfd(int ft, int ra, int off) { emit(d_form(50, ft, ra, off)); }
static void stfd(int fs, int ra, int off) { emit(d_form(54, fs, ra, off)); }
static void lfs(int ft, int ra, int off) { emit(d_form(48, ft, ra, off)); }
static void stfs(int fs, int ra, int off) { emit(d_form(52, fs, ra, off)); }
static void fp_arith(int single, int ft, int fa, int fb, int xo) { emit(((single ? 59u : 63u) << 26) | ((uint32_t)ft << 21) | ((uint32_t)fa << 16) | ((uint32_t)fb << 11) | ((uint32_t)xo << 1)); }
static void fmul(int single, int ft, int fa, int fc) { emit(((single ? 59u : 63u) << 26) | ((uint32_t)ft << 21) | ((uint32_t)fa << 16) | ((uint32_t)fc << 6) | (25u << 1)); }
static void fp_x(int ft, int fb, int xo) { emit((63u << 26) | ((uint32_t)ft << 21) | ((uint32_t)fb << 11) | ((uint32_t)xo << 1)); }
static void fcmpu(int fa, int fb) { emit((63u << 26) | ((uint32_t)fa << 16) | ((uint32_t)fb << 11)); }
static void mflr(int rt) { emit(0x7c0802a6u | ((uint32_t)rt << 21)); }
static void mtlr(int rs) { emit(0x7c0803a6u | ((uint32_t)rs << 21)); }
static void mtctr(int rs) { emit(0x7c0903a6u | ((uint32_t)rs << 21)); }
static void blr(void) { emit(0x4e800020u); }
static void bctrl(void) { emit(0x4e800421u); }
static void sc(void) { emit(0x44000002u); }

static void branch(char *label)
{
    add_fixup(FX_BRANCH, label, NULL, 0);
    emit(18u << 26);
}

/* Branches when CR0 bit `bit` equals `value`: an inverted short bc over an
 * unconditional b, so the target may be anywhere in the program. */
static void branch_cond(int bit, int value, char *label)
{
    int bo = value ? 4 : 12; /* skip the b when the condition fails */
    emit((16u << 26) | ((uint32_t)bo << 21) | ((uint32_t)bit << 16) | 8u);
    branch(label);
}

static void branch_if_zero(int reg, char *label)
{
    cmpdi(reg, 0);
    branch_cond(2, 1, label);
}

static void load_imm(int reg, int64_t value)
{
    if (value >= -32768 && value <= 32767) {
        li(reg, (int)value);
        return;
    }
    if (value >= INT32_MIN && value <= INT32_MAX) {
        addis(reg, 0, (int)(value >> 16) & 0xffff);
        if (value & 0xffff) ori(reg, reg, (int)(value & 0xffff));
        return;
    }
    uint64_t v = (uint64_t)value;
    addis(reg, 0, (int)((v >> 48) & 0xffff));
    ori(reg, reg, (int)((v >> 32) & 0xffff));
    sldi(reg, reg, 32);
    if ((v >> 16) & 0xffff) oris(reg, reg, (int)((v >> 16) & 0xffff));
    if (v & 0xffff) ori(reg, reg, (int)(v & 0xffff));
}

/* The address of a global or function (fixed up once the layout is known). */
static void load_symbol(int reg, Obj *obj, int64_t addend)
{
    obj->is_used = 1;
    add_fixup(FX_ADDR, NULL, obj, addend);
    addis(reg, 0, 0);
    ori(reg, reg, 0);
}

/* reg = r31 + offset */
static void frame_address(int reg, int offset)
{
    if (offset >= -32768 && offset <= 32767) {
        addi(reg, FP, offset);
        return;
    }
    load_imm(reg, offset);
    add_(reg, reg, FP);
}

static void push(void)
{
    stdu(3, SP, -16);
    depth++;
}

static void pop(int reg)
{
    ld(reg, SP, 0);
    addi(SP, SP, 16);
    depth--;
}

static void pushf(void)
{
    addi(SP, SP, -16);
    stfd(1, SP, 0);
    depth++;
}

static void popf(int reg)
{
    lfd(reg, SP, 0);
    addi(SP, SP, 16);
    depth--;
}

/* ---- values ---- */
static void gen_expr(Node *node);
static void gen_stmt(Node *node);

static int is_struct(Type *ty)
{
    return ty->kind == TY_STRUCT || ty->kind == TY_UNION;
}

/* Keeps r3 within its type: sign or zero extension after an operation. */
static void normalize(Type *ty)
{
    if (is_flonum(ty) || ty->kind == TY_PTR || ty->kind == TY_ARRAY || ty->kind == TY_FUNC || is_struct(ty))
        return;
    if (ty->kind == TY_BOOL) {
        clrldi(3, 3, 56);
        return;
    }
    switch (ty->size) {
    case 1: if (ty->is_unsigned) clrldi(3, 3, 56); else extsb(3, 3); break;
    case 2: if (ty->is_unsigned) clrldi(3, 3, 48); else extsh(3, 3); break;
    case 4: if (ty->is_unsigned) clrldi(3, 3, 32); else extsw(3, 3); break;
    default: break;
    }
}

/* r3 (an address) -> the value. */
static void load(Type *ty)
{
    switch (ty->kind) {
    case TY_ARRAY:
    case TY_STRUCT:
    case TY_UNION:
    case TY_FUNC:
        return; /* the address is the value */
    case TY_FLOAT: lfs(1, 3, 0); return;
    case TY_DOUBLE: lfd(1, 3, 0); return;
    default: break;
    }
    switch (ty->size) {
    case 1: lbz(3, 3, 0); if (!ty->is_unsigned && ty->kind != TY_BOOL) extsb(3, 3); break;
    case 2: if (ty->is_unsigned) lhz(3, 3, 0); else lha(3, 3, 0); break;
    case 4: if (ty->is_unsigned) lwz(3, 3, 0); else lwa(3, 3, 0); break;
    default: ld(3, 3, 0); break;
    }
}

/* Copies `size` bytes from (src) to (dst); uses r5, r6 and CTR. */
static void copy_bytes(int dst, int src, int size)
{
    if (size <= 0) return;
    if (size <= 16) {
        for (int i = 0; i < size; i++) {
            lbz(5, src, i);
            stb(5, dst, i);
        }
        return;
    }
    load_imm(5, size);
    mtctr(5);
    addi(src, src, -1);
    addi(dst, dst, -1);
    int loop = code_len;
    lbzu(5, src, 1);
    stbu(5, dst, 1);
    int disp = (loop - code_len) * 4;
    emit((16u << 26) | (16u << 21) | ((uint32_t)disp & 0xfffc)); /* bdnz loop */
}

/* Stores r3 / f1 at the address on top of the stack (popped). */
static void store(Type *ty)
{
    pop(4);
    if (is_struct(ty)) {
        mr(6, 3);
        mr(7, 4);
        copy_bytes(7, 6, ty->size);
        mr(3, 4); /* the value of a struct assignment is the destination */
        return;
    }
    switch (ty->kind) {
    case TY_FLOAT: stfs(1, 4, 0); return;
    case TY_DOUBLE: stfd(1, 4, 0); return;
    default: break;
    }
    switch (ty->size) {
    case 1: stb(3, 4, 0); break;
    case 2: sth(3, 4, 0); break;
    case 4: stw(3, 4, 0); break;
    default: std_(3, 4, 0); break;
    }
}

static void gen_addr(Node *node)
{
    switch (node->kind) {
    case ND_VAR:
        if (node->var->is_local)
            frame_address(3, node->var->offset);
        else
            load_symbol(3, node->var, 0);
        return;
    case ND_DEREF:
        gen_expr(node->lhs);
        return;
    case ND_COMMA:
        gen_expr(node->lhs);
        gen_addr(node->rhs);
        return;
    case ND_MEMBER:
        gen_addr(node->lhs);
        if (node->member->offset) {
            load_imm(4, node->member->offset);
            add_(3, 3, 4);
        }
        return;
    case ND_FUNCALL:
        if (node->ret_buffer) {
            gen_expr(node);
            return;
        }
        break;
    case ND_ASSIGN:
    case ND_COND:
    case ND_STMT_EXPR:
        if (is_struct(node->ty)) {
            gen_expr(node);
            return;
        }
        break;
    default:
        break;
    }
    error_at_token(node->tok, "not an lvalue");
}

/* ---- casts ---- */
static void int_to_float(Type *from, Type *to)
{
    std_(3, SP, -8);
    lfd(1, SP, -8);
    if (from->is_unsigned && from->size == 8)
        fp_x(1, 1, 974); /* fcfidu */
    else
        fp_x(1, 1, 846); /* fcfid */
    if (to->kind == TY_FLOAT) fp_x(1, 1, 12); /* frsp */
}

static void float_to_int(Type *to)
{
    if (to->is_unsigned && to->size == 8)
        fp_x(0, 1, 943); /* fctiduz */
    else
        fp_x(0, 1, 815); /* fctidz */
    stfd(0, SP, -8);
    ld(3, SP, -8);
    normalize(to);
}

static void gen_cast(Type *from, Type *to)
{
    if (to->kind == TY_VOID) return;
    if (to->kind == TY_BOOL) {
        if (is_flonum(from)) {
            li(3, 0);
            std_(3, SP, -8);
            lfd(0, SP, -8);
            fcmpu(1, 0);
            li(4, 1);
            li(5, 0);
            isel(3, 5, 4, 2);
            return;
        }
        cmpdi(3, 0);
        li(4, 1);
        li(5, 0);
        isel(3, 5, 4, 2);
        return;
    }
    if (is_flonum(from) && is_flonum(to)) {
        if (from->kind == TY_DOUBLE && to->kind == TY_FLOAT) fp_x(1, 1, 12);
        return;
    }
    if (is_flonum(to)) {
        int_to_float(from, to);
        return;
    }
    if (is_flonum(from)) {
        float_to_int(to);
        return;
    }
    if (is_struct(to)) return;
    normalize(to);
}

/* ---- calls ---- */
static int arg_is_float(Node *arg)
{
    return is_flonum(arg->ty);
}

static void gen_funcall(Node *node)
{
    Type *fty = node->func_ty;
    int nargs = 0;
    for (Node *a = node->args; a; a = a->next) nargs++;
    int hidden = node->ret_buffer ? 1 : 0;
    int slots = nargs + hidden;
    /* Evaluate arguments left to right; push each. */
    for (Node *a = node->args; a; a = a->next) {
        gen_expr(a);
        if (arg_is_float(a)) pushf(); else push();
    }
    int direct = node->lhs->kind == ND_VAR && node->lhs->var->ty->kind == TY_FUNC;
    if (!direct) {
        gen_expr(node->lhs);
        push();
    }
    int frame = 32 + 8 * (slots > 8 ? slots : 8);
    frame = (frame + 15) & ~15;
    /* r11 = the pushed values; argument i is at r11 + 16 * (pushed after it). */
    mr(11, SP);
    if (frame <= 32767) {
        stdu(SP, SP, -frame);
    } else {
        load_imm(0, -frame);
        emit(x_form(31, SP, SP, 0, 181)); /* stdux r1,r1,r0 */
    }
    int base = direct ? 0 : 16; /* the function pointer was pushed last */
    int fpr = 1;
    int i = 0;
    int variadic_tail = 0;
    Type *param = fty->params;
    for (Node *a = node->args; a; a = a->next, i++) {
        int slot = i + hidden;
        int from = base + 16 * (nargs - 1 - i);
        int in_varargs = (param == NULL);
        if (in_varargs) variadic_tail = 1;
        if (arg_is_float(a)) {
            int single = a->ty->kind == TY_FLOAT && !in_varargs;
            if (fpr <= 13) {
                lfd(fpr, 11, from);
                if (single) fp_x(fpr, fpr, 12);
                fpr++;
            }
            if (slot < 8 && (in_varargs || fty->is_variadic)) {
                ld(3 + slot, 11, from);
            } else if (slot >= 8) {
                lfd(0, 11, from);
                if (single) stfs(0, SP, 32 + 8 * slot + 4); else stfd(0, SP, 32 + 8 * slot);
            }
        } else {
            if (slot < 8) {
                ld(3 + slot, 11, from);
            } else {
                ld(0, 11, from);
                std_(0, SP, 32 + 8 * slot);
            }
        }
        if (param) param = param->next;
    }
    (void)variadic_tail;
    if (hidden) frame_address(3, node->ret_buffer->offset);
    if (direct) {
        node->lhs->var->is_used = 1;
        add_fixup(FX_CALL, NULL, node->lhs->var, 0);
        emit((18u << 26) | 1u);
    } else {
        ld(12, 11, 0);
        mtctr(12);
        bctrl();
    }
    if (frame <= 32767) {
        addi(SP, SP, frame);
    } else {
        load_imm(0, frame);
        add_(SP, SP, 0);
    }
    int popped = 16 * nargs + (direct ? 0 : 16);
    if (popped) addi(SP, SP, popped);
    depth -= nargs + (direct ? 0 : 1);
    Type *rt = node->ty;
    if (!is_flonum(rt) && !is_struct(rt) && rt->kind != TY_VOID) normalize(rt);
    if (rt->kind == TY_FLOAT) fp_x(1, 1, 12);
}

/* ---- expressions ---- */
static void gen_bitfield_load(Member *mem)
{
    /* r3 = address of the unit */
    int unit = mem->ty->size * 8;
    switch (mem->ty->size) {
    case 1: lbz(3, 3, 0); break;
    case 2: lhz(3, 3, 0); break;
    case 4: lwz(3, 3, 0); break;
    default: ld(3, 3, 0); break;
    }
    int shift = unit - mem->bit_offset - mem->bit_width;
    srdi(3, 3, shift);
    if (mem->ty->is_unsigned) {
        clrldi(3, 3, 64 - mem->bit_width);
    } else {
        sldi(3, 3, 64 - mem->bit_width);
        sradi(3, 3, 64 - mem->bit_width);
    }
}

static void gen_bitfield_store(Member *mem)
{
    /* r3 = new value, top of stack = address of the unit */
    pop(4);
    int unit = mem->ty->size * 8;
    int shift = unit - mem->bit_offset - mem->bit_width;
    switch (mem->ty->size) {
    case 1: lbz(5, 4, 0); break;
    case 2: lhz(5, 4, 0); break;
    case 4: lwz(5, 4, 0); break;
    default: ld(5, 4, 0); break;
    }
    uint64_t mask = mem->bit_width >= 64 ? ~0ULL : ((1ULL << mem->bit_width) - 1);
    load_imm(6, (int64_t)(mask << shift));
    andc(5, 5, 6);
    clrldi(7, 3, 64 - mem->bit_width);
    sldi(7, 7, shift);
    or_(5, 5, 7);
    switch (mem->ty->size) {
    case 1: stb(5, 4, 0); break;
    case 2: sth(5, 4, 0); break;
    case 4: stw(5, 4, 0); break;
    default: std_(5, 4, 0); break;
    }
    /* The expression's value: the stored field, normalized. */
    if (mem->ty->is_unsigned) {
        clrldi(3, 3, 64 - mem->bit_width);
    } else {
        sldi(3, 3, 64 - mem->bit_width);
        sradi(3, 3, 64 - mem->bit_width);
    }
}

static void gen_float_const(Type *ty, double value)
{
    if (ty->kind == TY_FLOAT) {
        float f = (float)value;
        uint32_t bits;
        memcpy(&bits, &f, 4);
        load_imm(3, (int64_t)bits);
        stw(3, SP, -8);
        lfs(1, SP, -8);
        return;
    }
    uint64_t bits;
    memcpy(&bits, &value, 8);
    load_imm(3, (int64_t)bits);
    std_(3, SP, -8);
    lfd(1, SP, -8);
}

static void gen_compare_result(int bit, int when_set)
{
    li(4, 1);
    li(5, 0);
    if (when_set) isel(3, 4, 5, bit); else isel(3, 5, 4, bit);
}

static void gen_expr(Node *node)
{
    switch (node->kind) {
    case ND_NULL_EXPR:
        return;
    case ND_NUM:
        if (is_flonum(node->ty)) {
            gen_float_const(node->ty, node->fval);
            return;
        }
        load_imm(3, node->val);
        return;
    case ND_NEG:
        gen_expr(node->lhs);
        if (is_flonum(node->ty)) {
            fp_x(1, 1, 40); /* fneg */
            return;
        }
        neg(3, 3);
        normalize(node->ty);
        return;
    case ND_VAR:
    case ND_MEMBER:
        gen_addr(node);
        if (node->kind == ND_MEMBER && node->member->is_bitfield) {
            gen_bitfield_load(node->member);
            return;
        }
        load(node->ty);
        return;
    case ND_DEREF:
        gen_expr(node->lhs);
        load(node->ty);
        return;
    case ND_ADDR:
        gen_addr(node->lhs);
        return;
    case ND_ASSIGN:
        gen_addr(node->lhs);
        push();
        gen_expr(node->rhs);
        if (node->lhs->kind == ND_MEMBER && node->lhs->member->is_bitfield) {
            gen_bitfield_store(node->lhs->member);
            return;
        }
        store(node->ty);
        return;
    case ND_STMT_EXPR:
        for (Node *n = node->body; n; n = n->next) gen_stmt(n);
        return;
    case ND_COMMA:
        gen_expr(node->lhs);
        gen_expr(node->rhs);
        return;
    case ND_CAST:
        gen_expr(node->lhs);
        gen_cast(node->lhs->ty, node->ty);
        return;
    case ND_MEMZERO: {
        frame_address(3, node->var->offset);
        int size = node->var->ty->size;
        li(4, 0);
        if (size <= 64) {
            for (int i = 0; i < size; i++) stb(4, 3, i);
        } else {
            load_imm(5, size);
            mtctr(5);
            addi(3, 3, -1);
            int loop = code_len;
            stbu(4, 3, 1);
            int disp = (loop - code_len) * 4;
            emit((16u << 26) | (16u << 21) | ((uint32_t)disp & 0xfffc));
        }
        return;
    }
    case ND_COND: {
        char *else_label = new_label();
        char *end_label = new_label();
        gen_expr(node->cond);
        if (is_flonum(node->cond->ty)) gen_cast(node->cond->ty, ty_bool);
        branch_if_zero(3, else_label);
        gen_expr(node->then);
        branch(end_label);
        define_label(else_label);
        gen_expr(node->els);
        define_label(end_label);
        return;
    }
    case ND_NOT:
        gen_expr(node->lhs);
        if (is_flonum(node->lhs->ty)) gen_cast(node->lhs->ty, ty_bool);
        cmpdi(3, 0);
        gen_compare_result(2, 1);
        return;
    case ND_BITNOT:
        gen_expr(node->lhs);
        nor_(3, 3, 3);
        normalize(node->ty);
        return;
    case ND_LOGAND: {
        char *false_label = new_label();
        char *end_label = new_label();
        gen_expr(node->lhs);
        if (is_flonum(node->lhs->ty)) gen_cast(node->lhs->ty, ty_bool);
        branch_if_zero(3, false_label);
        gen_expr(node->rhs);
        if (is_flonum(node->rhs->ty)) gen_cast(node->rhs->ty, ty_bool);
        branch_if_zero(3, false_label);
        li(3, 1);
        branch(end_label);
        define_label(false_label);
        li(3, 0);
        define_label(end_label);
        return;
    }
    case ND_LOGOR: {
        char *true_label = new_label();
        char *end_label = new_label();
        gen_expr(node->lhs);
        if (is_flonum(node->lhs->ty)) gen_cast(node->lhs->ty, ty_bool);
        cmpdi(3, 0);
        branch_cond(2, 0, true_label);
        gen_expr(node->rhs);
        if (is_flonum(node->rhs->ty)) gen_cast(node->rhs->ty, ty_bool);
        cmpdi(3, 0);
        branch_cond(2, 0, true_label);
        li(3, 0);
        branch(end_label);
        define_label(true_label);
        li(3, 1);
        define_label(end_label);
        return;
    }
    case ND_FUNCALL:
        gen_funcall(node);
        return;
    case ND_VA_START: {
        /* ap = the caller's parameter save area after the named arguments */
        gen_addr(node->lhs);
        int named = 0;
        for (Type *p = current_fn->ty->params; p; p = p->next) named++;
        if (is_struct(current_fn->ty->return_ty)) named++;
        load_imm(4, current_fn->stack_size + 32 + 8 * named);
        add_(4, 4, FP);
        std_(4, 3, 0);
        return;
    }
    case ND_VA_ARG: {
        /* r3 = address of the next argument of the type; ap advances. */
        gen_addr(node->lhs);
        mr(4, 3);
        ld(3, 4, 0);
        int size = node->ty->base->size;
        int slot = (size + 7) & ~7;
        if (is_struct(node->ty->base)) {
            /* Structs were passed by address. */
            addi(5, 3, 8);
            std_(5, 4, 0);
            ld(3, 3, 0);
            return;
        }
        addi(5, 3, slot);
        std_(5, 4, 0);
        if (size < 8) addi(3, 3, 8 - size);
        return;
    }
    case ND_SYSCALL: {
        int count = 0;
        for (Node *a = node->args; a; a = a->next) {
            gen_expr(a);
            push();
            count++;
        }
        /* Pop in reverse: the last argument is on top. */
        for (int i = count - 1; i >= 0; i--) pop(i == 0 ? 0 : 2 + i);
        sc();
        return;
    }
    default:
        break;
    }

    /* Binary operators. */
    if (is_flonum(node->lhs->ty)) {
        gen_expr(node->rhs);
        pushf();
        gen_expr(node->lhs);
        popf(2);
        int single = node->lhs->ty->kind == TY_FLOAT;
        switch (node->kind) {
        case ND_ADD: fp_arith(single, 1, 1, 2, 21); return;
        case ND_SUB: fp_arith(single, 1, 1, 2, 20); return;
        case ND_MUL: fmul(single, 1, 1, 2); return;
        case ND_DIV: fp_arith(single, 1, 1, 2, 18); return;
        case ND_EQ: fcmpu(1, 2); gen_compare_result(2, 1); return;
        case ND_NE: fcmpu(1, 2); gen_compare_result(2, 0); return;
        case ND_LT: fcmpu(1, 2); gen_compare_result(0, 1); return;
        case ND_LE:
            /* lhs <= rhs: LT or EQ (NaN gives false) */
            fcmpu(1, 2);
            emit(0x4c000382u | (0u << 21) | (0u << 16) | (2u << 11)); /* cror 0,0,2 */
            gen_compare_result(0, 1);
            return;
        default: error_at_token(node->tok, "invalid floating-point operation");
        }
    }
    gen_expr(node->rhs);
    push();
    gen_expr(node->lhs);
    pop(4);
    /* r3 = lhs, r4 = rhs */
    int is_unsigned = node->lhs->ty->is_unsigned;
    switch (node->kind) {
    case ND_ADD: add_(3, 3, 4); break;
    case ND_SUB: subf(3, 4, 3); break;
    case ND_MUL: mulld(3, 3, 4); break;
    case ND_DIV: if (is_unsigned) divdu(3, 3, 4); else divd(3, 3, 4); break;
    case ND_MOD:
        if (is_unsigned) divdu(5, 3, 4); else divd(5, 3, 4);
        mulld(5, 5, 4);
        subf(3, 5, 3);
        break;
    case ND_BITAND: and_(3, 3, 4); break;
    case ND_BITOR: or_(3, 3, 4); break;
    case ND_BITXOR: xor_(3, 3, 4); break;
    case ND_SHL: sld(3, 3, 4); break;
    case ND_SHR: if (node->lhs->ty->is_unsigned) srd(3, 3, 4); else srad(3, 3, 4); break;
    case ND_EQ: cmpd(3, 4); gen_compare_result(2, 1); return;
    case ND_NE: cmpd(3, 4); gen_compare_result(2, 0); return;
    case ND_LT:
        if (is_unsigned) cmpld(3, 4); else cmpd(3, 4);
        gen_compare_result(0, 1);
        return;
    case ND_LE:
        if (is_unsigned) cmpld(3, 4); else cmpd(3, 4);
        gen_compare_result(1, 0);
        return;
    default:
        error_at_token(node->tok, "invalid expression");
    }
    normalize(node->ty);
}

/* ---- statements ---- */
static void gen_stmt(Node *node)
{
    switch (node->kind) {
    case ND_IF: {
        char *else_label = new_label();
        char *end_label = new_label();
        gen_expr(node->cond);
        if (is_flonum(node->cond->ty)) gen_cast(node->cond->ty, ty_bool);
        branch_if_zero(3, else_label);
        gen_stmt(node->then);
        branch(end_label);
        define_label(else_label);
        if (node->els) gen_stmt(node->els);
        define_label(end_label);
        return;
    }
    case ND_FOR: {
        char *begin = new_label();
        if (node->init) gen_stmt(node->init);
        define_label(begin);
        if (node->cond) {
            gen_expr(node->cond);
            if (is_flonum(node->cond->ty)) gen_cast(node->cond->ty, ty_bool);
            branch_if_zero(3, node->brk_label);
        }
        gen_stmt(node->then);
        define_label(node->cont_label);
        if (node->inc) gen_expr(node->inc);
        branch(begin);
        define_label(node->brk_label);
        return;
    }
    case ND_DO: {
        char *begin = new_label();
        define_label(begin);
        gen_stmt(node->then);
        define_label(node->cont_label);
        gen_expr(node->cond);
        if (is_flonum(node->cond->ty)) gen_cast(node->cond->ty, ty_bool);
        cmpdi(3, 0);
        branch_cond(2, 0, begin);
        define_label(node->brk_label);
        return;
    }
    case ND_SWITCH: {
        gen_expr(node->cond);
        Type *ty = node->cond->ty;
        for (Node *n = node->case_next; n; n = n->case_next) {
            int64_t begin = n->begin, end = n->end;
            if (ty->size == 4) {
                begin = ty->is_unsigned ? (int64_t)(uint32_t)begin : (int64_t)(int32_t)begin;
                end = ty->is_unsigned ? (int64_t)(uint32_t)end : (int64_t)(int32_t)end;
            }
            if (begin == end) {
                load_imm(4, begin);
                cmpd(3, 4);
                branch_cond(2, 1, n->label);
                continue;
            }
            load_imm(4, begin);
            subf(5, 4, 3);
            load_imm(6, end - begin);
            cmpld(5, 6);
            branch_cond(1, 0, n->label); /* not greater: in range */
        }
        if (node->default_case) branch(node->default_case->label);
        else branch(node->brk_label);
        gen_stmt(node->then);
        define_label(node->brk_label);
        return;
    }
    case ND_CASE:
        define_label(node->label);
        gen_stmt(node->lhs);
        return;
    case ND_BLOCK:
        for (Node *n = node->body; n; n = n->next) gen_stmt(n);
        return;
    case ND_GOTO:
        branch(node->unique_label);
        return;
    case ND_LABEL:
        define_label(node->unique_label);
        gen_stmt(node->lhs);
        return;
    case ND_RETURN:
        if (node->lhs) {
            gen_expr(node->lhs);
            if (is_struct(node->lhs->ty)) {
                /* Copy into the caller's buffer; return its address. */
                mr(6, 3);
                ld(7, FP, current_fn->stack_size - 16);
                mr(8, 7);
                copy_bytes(7, 6, node->lhs->ty->size);
                mr(3, 8);
            }
        }
        branch(ret_label);
        return;
    case ND_EXPR_STMT:
        gen_expr(node->lhs);
        return;
    default:
        break;
    }
    error_at_token(node->tok, "invalid statement");
}

static int align_to(int n, int align)
{
    return (n + align - 1) / align * align;
}

static void assign_lvar_offsets(Obj *prog)
{
    for (Obj *fn = prog; fn; fn = fn->next) {
        if (!fn->is_function || !fn->is_definition) continue;
        int offset = 32;
        for (Obj *var = fn->locals; var; var = var->next) {
            int align = var->align < 1 ? 1 : var->align;
            offset = align_to(offset, align);
            var->offset = offset;
            offset += var->ty->size > 0 ? var->ty->size : 0;
        }
        /* r31+S-16: hidden struct-result pointer; r31+S-8: saved r31 */
        fn->stack_size = align_to(offset + 16, 16);
    }
}

static void gen_function(Obj *fn)
{
    current_fn = fn;
    ret_label = occ_format(".Lret.%s.%d", fn->name, fn->unit);
    define_label(occ_format("%s.%d", fn->name, fn->unit));
    fn->address = (uint64_t)code_len * 4; /* relative to the text base for now */
    fn->address_known = 1;
    int S = fn->stack_size;
    mflr(0);
    std_(0, SP, 16);
    std_(FP, SP, -8);
    if (S <= 32767) {
        stdu(SP, SP, -S);
    } else {
        load_imm(0, -S);
        emit(x_form(31, SP, SP, 0, 181));
    }
    mr(FP, SP);
    /* Incoming arguments. */
    int slot = 0;
    int fpr = 1;
    if (is_struct(fn->ty->return_ty)) {
        load_imm(12, S - 16);
        add_(12, 12, FP);
        std_(3, 12, 0);
        slot = 1;
    }
    /* Save r3-r10 into the caller's parameter save area (every call makes
     * one of at least 8 slots): parameters are then read from memory, so
     * copying a struct parameter cannot clobber a later register argument,
     * and variadic functions find all their arguments in one array. */
    load_imm(12, S + 32);
    add_(12, 12, FP);
    for (int i = 0; i < 8; i++) std_(3 + i, 12, 8 * i);
    /* fn->params lists the parameters in declaration order. */
    Obj *params[256];
    int n = 0;
    for (Obj *p = fn->params; p && n < 256; p = p->next) params[n++] = p;
    for (int k = 0; k < n; k++, slot++) {
        Obj *var = params[k];
        Type *ty = var->ty;
        frame_address(12, var->offset);
        if (is_flonum(ty)) {
            if (fpr <= 13) {
                if (ty->kind == TY_FLOAT) stfs(fpr, 12, 0); else stfd(fpr, 12, 0);
                fpr++;
            } else {
                load_imm(11, S + 32 + 8 * slot);
                add_(11, 11, FP);
                if (ty->kind == TY_FLOAT) { lfs(0, 11, 4); stfs(0, 12, 0); }
                else { lfd(0, 11, 0); stfd(0, 12, 0); }
            }
            continue;
        }
        int reg = 0;
        load_imm(11, S + 32 + 8 * slot);
        add_(11, 11, FP);
        ld(0, 11, 0);
        if (is_struct(ty)) {
            mr(6, reg);
            mr(7, 12);
            copy_bytes(7, 6, ty->size);
            continue;
        }
        switch (ty->size) {
        case 1: stb(reg, 12, 0); break;
        case 2: sth(reg, 12, 0); break;
        case 4: stw(reg, 12, 0); break;
        default: std_(reg, 12, 0); break;
        }
    }
    gen_stmt(fn->body);
    if (depth != 0) occ_fatal("internal error: stack depth %d in %s", depth, fn->name);
    /* main returns 0 when it falls off the end */
    if (strcmp(fn->name, "main") == 0) li(3, 0);
    define_label(ret_label);
    if (S <= 32767) {
        addi(SP, FP, S);
    } else {
        load_imm(0, S);
        add_(SP, FP, 0);
    }
    ld(0, SP, 16);
    mtlr(0);
    ld(FP, SP, -8);
    blr();
}

/* ---- one translation unit to an object (link.c lays out programs) ---- */
static Atom *new_atom(ObjFile *file, char *name, int section)
{
    Atom *a = occ_alloc(sizeof(Atom));
    a->name = name;
    a->section = section;
    a->align = 1;
    a->file = file;
    if (file->natoms == file->cap) {
        file->cap = file->cap ? file->cap * 2 : 64;
        Atom **bigger = occ_alloc(sizeof(Atom *) * (size_t)file->cap);
        if (file->natoms) memcpy(bigger, file->atoms, sizeof(Atom *) * (size_t)file->natoms);
        file->atoms = bigger;
    }
    file->atoms[file->natoms++] = a;
    return a;
}

static void add_rel(Atom *a, int kind, uint32_t offset, char *sym, int64_t addend)
{
    if (a->nrels == a->rels_cap) {
        a->rels_cap = a->rels_cap ? a->rels_cap * 2 : 8;
        Rel *bigger = occ_alloc(sizeof(Rel) * (size_t)a->rels_cap);
        if (a->nrels) memcpy(bigger, a->rels, sizeof(Rel) * (size_t)a->nrels);
        a->rels = bigger;
    }
    Rel *r = &a->rels[a->nrels++];
    r->kind = kind;
    r->offset = offset;
    r->sym = sym;
    r->addend = addend;
}

static void reset_codegen(void)
{
    code_len = 0;
    fixups = NULL;
    depth = 0;
    memset(label_table, 0, sizeof(label_table));
}

/* Words code[from..to) as big-endian bytes. */
static unsigned char *code_bytes(int from, int to)
{
    unsigned char *bytes = occ_alloc((size_t)(to - from) * 4 + 1);
    for (int i = from; i < to; i++) {
        bytes[(i - from) * 4] = (unsigned char)(code[i] >> 24);
        bytes[(i - from) * 4 + 1] = (unsigned char)(code[i] >> 16);
        bytes[(i - from) * 4 + 2] = (unsigned char)(code[i] >> 8);
        bytes[(i - from) * 4 + 3] = (unsigned char)code[i];
    }
    return bytes;
}

/*
 * Compiles the functions and variables of one translation unit into an
 * object: one atom per function or variable, with relocations naming
 * their targets. Branches inside a function are resolved here.
 */
ObjFile *generate_unit(Obj *prog, const char *unit_name)
{
    reset_codegen();
    assign_lvar_offsets(prog);
    ObjFile *file = occ_alloc(sizeof(ObjFile));
    file->name = occ_strndup(unit_name, strlen(unit_name));

    int count = 0;
    for (Obj *o = prog; o; o = o->next) count++;
    Obj **fns = occ_alloc(sizeof(Obj *) * (size_t)(count + 1));
    int *starts = occ_alloc(sizeof(int) * (size_t)(count + 2));
    int nf = 0;
    for (Obj *o = prog; o; o = o->next)
        if (o->is_function && o->is_definition) fns[nf++] = o;
    /* Source order (the list is reversed). */
    for (int i = 0; i < nf / 2; i++) {
        Obj *t = fns[i];
        fns[i] = fns[nf - 1 - i];
        fns[nf - 1 - i] = t;
    }
    for (int i = 0; i < nf; i++) {
        starts[i] = code_len;
        gen_function(fns[i]);
    }
    starts[nf] = code_len;
    for (Fixup *f = fixups; f; f = f->next) {
        if (f->kind != FX_BRANCH) continue;
        int target = find_label(f->label);
        if (target < 0) occ_fatal("internal error: missing label %s", f->label);
        code[f->index] |= (uint32_t)((target - f->index) * 4) & 0x03fffffc;
    }
    Atom **text_atoms = occ_alloc(sizeof(Atom *) * (size_t)(nf + 1));
    for (int i = 0; i < nf; i++) {
        Atom *a = new_atom(file, fns[i]->name, SEC_TEXT);
        a->is_local = fns[i]->is_static;
        a->align = 4;
        a->size = (uint64_t)(starts[i + 1] - starts[i]) * 4;
        a->bytes = code_bytes(starts[i], starts[i + 1]);
        text_atoms[i] = a;
    }
    /* Calls and addresses: find each fixup's function (they are in order). */
    for (Fixup *f = fixups; f; f = f->next) {
        if (f->kind == FX_BRANCH) continue;
        int lo = 0, hi = nf - 1;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (starts[mid] <= f->index) lo = mid; else hi = mid - 1;
        }
        add_rel(text_atoms[lo], f->kind == FX_CALL ? REL_CALL : REL_ADDR,
                (uint32_t)(f->index - starts[lo]) * 4, f->obj->name, f->addend);
    }
    /* Variables, in source order. */
    Obj **vars = occ_alloc(sizeof(Obj *) * (size_t)(count + 1));
    int nv = 0;
    for (Obj *o = prog; o; o = o->next)
        if (!o->is_function && (o->is_definition || o->is_tentative)) vars[nv++] = o;
    for (int i = nv - 1; i >= 0; i--) {
        Obj *v = vars[i];
        int align = v->align < 1 ? 1 : v->align;
        if (v->ty->kind == TY_ARRAY && v->ty->size >= 16 && align < 16) align = 16;
        uint64_t size = (uint64_t)(v->ty->size > 0 ? v->ty->size : 0);
        Atom *a = new_atom(file, v->name, v->init_data ? SEC_DATA : SEC_BSS);
        a->is_local = v->is_static;
        a->is_common = !v->init_data && !v->is_static;
        a->align = align;
        a->size = size;
        if (v->init_data) {
            a->bytes = occ_alloc((size_t)size + 1);
            memcpy(a->bytes, v->init_data, (size_t)size);
            for (Reloc *r = v->rel; r; r = r->next)
                add_rel(a, REL_DATA64, (uint32_t)r->offset, *r->label, r->addend);
        }
    }
    return file;
}

/*
 * The program entry: align the stack, make a first frame, then call the C
 * library's __occ_entry (argv, main, exit) when there is one, else main
 * and exit, and end with the EXIT system call.
 */
ObjFile *generate_start(int use_entry, int use_exit)
{
    reset_codegen();
    ObjFile *file = occ_alloc(sizeof(ObjFile));
    file->name = "<start>";
    rldicr(SP, SP, 0, 59);
    li(0, 0);
    stdu(0, SP, -128);
    int call_entry = code_len;
    if (use_entry) emit((18u << 26) | 1u);
    int call_main = code_len;
    emit((18u << 26) | 1u);
    int call_exit = code_len;
    if (use_exit) emit((18u << 26) | 1u);
    li(0, 2); /* OPEN400I_SYS_EXIT */
    sc();
    emit(18u << 26); /* b . */
    Atom *a = new_atom(file, "_start", SEC_TEXT);
    a->align = 4;
    a->size = (uint64_t)code_len * 4;
    a->bytes = code_bytes(0, code_len);
    if (use_entry) add_rel(a, REL_CALL, (uint32_t)call_entry * 4, "__occ_entry", 0);
    add_rel(a, REL_CALL, (uint32_t)call_main * 4, "main", 0);
    if (use_exit) add_rel(a, REL_CALL, (uint32_t)call_exit * 4, "exit", 0);

    /* setjmp and longjmp. Generated code keeps nothing in registers across
     * a call except the stack pointer (r1) and the frame pointer (r31), so
     * the link register and those two are the whole state. jmp_buf holds
     * them at offsets 0, 8 and 16. The linker drops both when unused. */
    static const uint32_t setjmp_code[] = {
        0x7C0802A6u, /* mflr r0 */
        0xF8030000u, /* std r0,0(r3) */
        0xF8230008u, /* std r1,8(r3) */
        0xFBE30010u, /* std r31,16(r3) */
        0x38600000u, /* li r3,0 */
        0x4E800020u, /* blr */
    };
    static const uint32_t longjmp_code[] = {
        0xE8030000u, /* ld r0,0(r3) */
        0x7C0803A6u, /* mtlr r0 */
        0xE8230008u, /* ld r1,8(r3) */
        0xEBE30010u, /* ld r31,16(r3) */
        0x7C832378u, /* mr r3,r4 */
        0x2C230000u, /* cmpdi r3,0 */
        0x40820008u, /* bne +8 */
        0x38600001u, /* li r3,1 */
        0x4E800020u, /* blr */
    };
    static const char *const names[] = {"setjmp", "_setjmp", "longjmp", "_longjmp"};
    for (int i = 0; i < 4; i++) {
        const uint32_t *words = i < 2 ? setjmp_code : longjmp_code;
        int count = i < 2 ? 6 : 9;
        int at = code_len;
        for (int k = 0; k < count; k++) emit(words[k]);
        Atom *b = new_atom(file, (char *)names[i], SEC_TEXT);
        b->align = 4;
        b->size = (uint64_t)count * 4;
        b->bytes = code_bytes(at, code_len);
    }
    return file;
}
