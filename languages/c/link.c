/*
 * occ: objects, libraries and the linker.
 *
 * Every translation unit becomes an object of atoms (gen.c). The linker
 * collects the program's objects, pulls in library members that define a
 * name still undefined (as often as needed), keeps only the atoms reachable
 * from _start, lays them out (text at 0x10000000, then data and bss from
 * the next page), applies the relocations and writes a big-endian ELF64
 * executable with two PT_LOAD segments.
 *
 * File formats (all numbers big-endian; a string is a u32 length and its
 * bytes):
 *
 *   object   "OCCOBJ01", u32 atoms, then per atom: name, u8 flags (1 local,
 *            2 common), u8 section (1 text, 2 data, 3 bss), u16 0, u32
 *            align, u64 size, the bytes (not for bss), u32 relocations,
 *            then per relocation: u8 kind (0 call, 1 lis/ori address, 2
 *            64-bit data address), u32 offset, name, i64 addend.
 *   library  "OCCLIB01", u32 members, then per member: name, u64 length,
 *            the member's object bytes.
 */
#include "occ.h"

#define TEXT_BASE 0x10000000ULL
#define FILE_TEXT_OFFSET 0x1000U

/* ---- a small name -> atom table (open addressing) ---- */
typedef struct {
    char **keys;
    Atom **values;
    int capacity, used;
} NameTable;

static unsigned name_hash(const char *s)
{
    unsigned h = 2166136261u;
    for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static Atom **table_slot(NameTable *t, const char *name, int create)
{
    if (create && (t->used + 1) * 2 >= t->capacity) {
        NameTable bigger = {0};
        bigger.capacity = t->capacity ? t->capacity * 2 : 64;
        bigger.keys = occ_alloc(sizeof(char *) * (size_t)bigger.capacity);
        bigger.values = occ_alloc(sizeof(Atom *) * (size_t)bigger.capacity);
        for (int i = 0; i < t->capacity; i++)
            if (t->keys[i]) *table_slot(&bigger, t->keys[i], 1) = t->values[i];
        *t = bigger;
    }
    if (t->capacity == 0) return NULL;
    unsigned i = name_hash(name) & (unsigned)(t->capacity - 1);
    for (;;) {
        if (!t->keys[i]) {
            if (!create) return NULL;
            t->keys[i] = (char *)name;
            t->used++;
            return &t->values[i];
        }
        if (strcmp(t->keys[i], name) == 0) return &t->values[i];
        i = (i + 1) & (unsigned)(t->capacity - 1);
    }
}

static Atom *table_get(NameTable *t, const char *name)
{
    Atom **slot = table_slot(t, name, 0);
    return slot ? *slot : NULL;
}

/* ---- writing ---- */
static void put8(Buffer *b, unsigned v) { buffer_byte(b, (int)(v & 0xff)); }
static void put16(Buffer *b, uint32_t v) { put8(b, v >> 8); put8(b, v); }
static void put32(Buffer *b, uint32_t v) { put16(b, v >> 16); put16(b, v & 0xffff); }
static void put64(Buffer *b, uint64_t v) { put32(b, (uint32_t)(v >> 32)); put32(b, (uint32_t)v); }
static void put_string(Buffer *b, const char *s)
{
    size_t n = strlen(s);
    put32(b, (uint32_t)n);
    buffer_put(b, s, n);
}

static void write_file(const char *path, Buffer *b)
{
    FILE *f = fopen(path, "wb");
    if (!f) occ_fatal("cannot write %s", path);
    if (b->length && fwrite(b->data, 1, b->length, f) != b->length) occ_fatal("cannot write %s", path);
    if (fclose(f) != 0) occ_fatal("cannot write %s", path);
}

static void object_bytes(ObjFile *file, Buffer *b)
{
    buffer_put(b, "OCCOBJ01", 8);
    put32(b, (uint32_t)file->natoms);
    for (int i = 0; i < file->natoms; i++) {
        Atom *a = file->atoms[i];
        put_string(b, a->name);
        put8(b, (unsigned)(a->is_local ? 1 : 0) | (a->is_common ? 2u : 0u));
        put8(b, (unsigned)a->section);
        put16(b, 0);
        put32(b, (uint32_t)a->align);
        put64(b, a->size);
        if (a->section != SEC_BSS) buffer_put(b, a->bytes, (size_t)a->size);
        put32(b, (uint32_t)a->nrels);
        for (int k = 0; k < a->nrels; k++) {
            put8(b, (unsigned)a->rels[k].kind);
            put32(b, a->rels[k].offset);
            put_string(b, a->rels[k].sym);
            put64(b, (uint64_t)a->rels[k].addend);
        }
    }
}

void write_object(ObjFile *file, const char *path)
{
    Buffer b = {0};
    object_bytes(file, &b);
    write_file(path, &b);
}

/* ---- reading ---- */
typedef struct {
    const unsigned char *p, *end;
    const char *what;
} Reader;

static void need(Reader *r, size_t n)
{
    if ((size_t)(r->end - r->p) < n) occ_fatal("%s: truncated or damaged", r->what);
}
static unsigned get8(Reader *r) { need(r, 1); return *r->p++; }
static uint32_t get32(Reader *r)
{
    need(r, 4);
    uint32_t v = ((uint32_t)r->p[0] << 24) | ((uint32_t)r->p[1] << 16) | ((uint32_t)r->p[2] << 8) | r->p[3];
    r->p += 4;
    return v;
}
static uint64_t get64(Reader *r) { uint64_t hi = get32(r); return (hi << 32) | get32(r); }
/* Names are kept once each: objects repeat the same few thousand names. */
static char **interned;
static size_t interned_capacity, interned_count;

static char *intern(const char *text, size_t n)
{
    if ((interned_count + 1) * 2 >= interned_capacity) {
        size_t capacity = interned_capacity ? interned_capacity * 2 : 4096;
        char **bigger = occ_alloc(sizeof(char *) * capacity);
        for (size_t i = 0; i < interned_capacity; i++) {
            char *s = interned[i];
            if (!s) continue;
            size_t h = name_hash(s) & (capacity - 1);
            while (bigger[h]) h = (h + 1) & (capacity - 1);
            bigger[h] = s;
        }
        free(interned);
        interned = bigger;
        interned_capacity = capacity;
    }
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)text[i]) * 16777619u;
    size_t slot = h & (interned_capacity - 1);
    while (interned[slot]) {
        if (strncmp(interned[slot], text, n) == 0 && interned[slot][n] == 0) return interned[slot];
        slot = (slot + 1) & (interned_capacity - 1);
    }
    interned_count++;
    return interned[slot] = occ_strndup(text, n);
}

ObjFile *persist_object(ObjFile *unit)
{
    ObjFile *file = occ_alloc(sizeof(ObjFile));
    file->name = occ_strndup(unit->name, strlen(unit->name));
    file->natoms = file->cap = unit->natoms;
    file->atoms = occ_alloc(sizeof(Atom *) * (size_t)(unit->natoms + 1));
    for (int i = 0; i < unit->natoms; i++) {
        Atom *from = unit->atoms[i];
        Atom *a = occ_alloc(sizeof(Atom));
        a->name = intern(from->name, strlen(from->name));
        a->section = from->section;
        a->is_local = from->is_local;
        a->is_common = from->is_common;
        a->align = from->align;
        a->size = from->size;
        if (from->bytes) {
            a->bytes = occ_alloc((size_t)from->size + 1);
            memcpy(a->bytes, from->bytes, (size_t)from->size);
        }
        a->nrels = a->rels_cap = from->nrels;
        a->rels = occ_alloc(sizeof(Rel) * (size_t)(from->nrels + 1));
        for (int k = 0; k < from->nrels; k++) {
            a->rels[k].kind = from->rels[k].kind;
            a->rels[k].offset = from->rels[k].offset;
            a->rels[k].sym = intern(from->rels[k].sym, strlen(from->rels[k].sym));
            a->rels[k].addend = from->rels[k].addend;
        }
        a->file = file;
        file->atoms[i] = a;
    }
    return file;
}

static char *get_string(Reader *r)
{
    uint32_t n = get32(r);
    need(r, n);
    char *s = intern((const char *)r->p, n);
    r->p += n;
    return s;
}

static ObjFile *parse_object(const unsigned char *data, size_t length, const char *name)
{
    Reader r = {data, data + length, name};
    need(&r, 8);
    if (memcmp(r.p, "OCCOBJ01", 8) != 0) occ_fatal("%s: not an occ object", name);
    r.p += 8;
    ObjFile *file = occ_alloc(sizeof(ObjFile));
    file->name = occ_strndup(name, strlen(name));
    file->natoms = file->cap = (int)get32(&r);
    file->atoms = occ_alloc(sizeof(Atom *) * (size_t)(file->cap + 1));
    for (int i = 0; i < file->natoms; i++) {
        Atom *a = occ_alloc(sizeof(Atom));
        a->file = file;
        a->name = get_string(&r);
        unsigned flags = get8(&r);
        a->is_local = (flags & 1) != 0;
        a->is_common = (flags & 2) != 0;
        a->section = (int)get8(&r);
        get8(&r);
        get8(&r);
        a->align = (int)get32(&r);
        a->size = get64(&r);
        if (a->section < SEC_TEXT || a->section > SEC_BSS || a->align < 1) occ_fatal("%s: damaged", name);
        if (a->section != SEC_BSS) {
            /* The bytes stay in the object's buffer (it lives as long as occ). */
            need(&r, (size_t)a->size);
            a->bytes = (unsigned char *)r.p;
            r.p += a->size;
        }
        a->nrels = a->rels_cap = (int)get32(&r);
        a->rels = occ_alloc(sizeof(Rel) * (size_t)(a->nrels + 1));
        for (int k = 0; k < a->nrels; k++) {
            a->rels[k].kind = (int)get8(&r);
            a->rels[k].offset = get32(&r);
            a->rels[k].sym = get_string(&r);
            a->rels[k].addend = (int64_t)get64(&r);
        }
        file->atoms[i] = a;
    }
    return file;
}

/* ---- libraries ---- */
void write_library(const char *path, char **inputs, int count)
{
    Buffer b = {0};
    buffer_put(&b, "OCCLIB01", 8);
    put32(&b, (uint32_t)count);
    for (int i = 0; i < count; i++) {
        size_t length = 0;
        unsigned char *data = read_binary_file(inputs[i], &length);
        if (!data) occ_fatal("cannot open %s", inputs[i]);
        if (length < 8 || memcmp(data, "OCCOBJ01", 8) != 0) occ_fatal("%s: not an occ object", inputs[i]);
        put_string(&b, inputs[i]);
        put64(&b, length);
        buffer_put(&b, data, length);
    }
    write_file(path, &b);
}

typedef struct LibMember LibMember;
struct LibMember {
    LibMember *next;
    char *name;
    const unsigned char *data;
    size_t length;
    char **defines;      /* external names it defines (not commons) */
    int ndefines;
    int loaded;
};
static LibMember *members;

/* ---- the program being linked ---- */
static ObjFile *files, **files_tail = &files;
static NameTable globals;

static void index_file(ObjFile *file)
{
    NameTable *t = occ_alloc(sizeof(NameTable));
    for (int i = 0; i < file->natoms; i++) *table_slot(t, file->atoms[i]->name, 1) = file->atoms[i];
    file->index = t;
}

static void define_global(Atom *a)
{
    Atom **slot = table_slot(&globals, a->name, 1);
    Atom *old = *slot;
    if (!old) {
        *slot = a;
        return;
    }
    if (old->section == SEC_TEXT || a->section == SEC_TEXT) {
        if (old->section == SEC_TEXT && a->section == SEC_TEXT)
            occ_fatal("'%s' is defined in %s and in %s", a->name, old->file->name, a->file->name);
        occ_fatal("'%s' is a function in one file and a variable in another", a->name);
    }
    if (old->is_common && a->is_common) {
        if (a->size > old->size) old->size = a->size;
        if (a->align > old->align) old->align = a->align;
        a->replaced = 1;
    } else if (old->is_common) {
        old->replaced = 1;
        *slot = a;
    } else if (a->is_common) {
        a->replaced = 1;
    } else {
        occ_fatal("'%s' is defined in %s and in %s", a->name, old->file->name, a->file->name);
    }
}

void link_add_unit(ObjFile *file)
{
    index_file(file);
    for (int i = 0; i < file->natoms; i++)
        if (!file->atoms[i]->is_local) define_global(file->atoms[i]);
    *files_tail = file;
    files_tail = &file->next;
}

static void add_library(const unsigned char *data, size_t length, const char *name)
{
    Reader r = {data, data + length, name};
    r.p += 8;
    uint32_t count = get32(&r);
    for (uint32_t i = 0; i < count; i++) {
        LibMember *m = occ_alloc(sizeof(LibMember));
        m->name = occ_format("%s(%s)", name, get_string(&r));
        m->length = (size_t)get64(&r);
        need(&r, m->length);
        m->data = r.p;
        r.p += m->length;
        /* The member's external, non-common definitions. */
        Reader mr = {m->data, m->data + m->length, m->name};
        need(&mr, 8);
        mr.p += 8;
        uint32_t atoms = get32(&mr);
        m->defines = occ_alloc(sizeof(char *) * (size_t)(atoms + 1));
        for (uint32_t k = 0; k < atoms; k++) {
            char *atom_name = get_string(&mr);
            unsigned flags = get8(&mr);
            unsigned section = get8(&mr);
            get8(&mr);
            get8(&mr);
            get32(&mr);
            uint64_t size = get64(&mr);
            if (section != SEC_BSS) {
                need(&mr, (size_t)size);
                mr.p += size;
            }
            uint32_t rels = get32(&mr);
            for (uint32_t j = 0; j < rels; j++) {
                get8(&mr);
                get32(&mr);
                uint32_t n = get32(&mr);
                need(&mr, n);
                mr.p += n;
                get64(&mr);
            }
            if (!(flags & 3)) m->defines[m->ndefines++] = atom_name;
        }
        LibMember **tail = &members;
        while (*tail) tail = &(*tail)->next;
        *tail = m;
    }
}

void link_add_path(const char *path)
{
    size_t length = 0;
    unsigned char *data = read_binary_file(path, &length);
    if (!data) occ_fatal("cannot open %s", path);
    if (length >= 8 && memcmp(data, "OCCOBJ01", 8) == 0) {
        link_add_unit(parse_object(data, length, path));
        return;
    }
    if (length >= 8 && memcmp(data, "OCCLIB01", 8) == 0) {
        add_library(data, length, path);
        return;
    }
    occ_fatal("%s: not an occ object or library", path);
}

/* The atom `name` means inside `file`: its own atoms first, then the program's. */
int occ_trace_members;

static Atom *resolve(ObjFile *file, const char *name)
{
    Atom *a = table_get((NameTable *)file->index, name);
    if (a && !a->replaced) return a;
    return table_get(&globals, name);
}

/* Loads library members that define names still undefined, until none does. */
static void load_needed_members(void)
{
    for (;;) {
        int loaded = 0;
        NameTable undefined = {0};
        for (ObjFile *f = files; f; f = f->next)
            for (int i = 0; i < f->natoms; i++) {
                Atom *a = f->atoms[i];
                for (int k = 0; k < a->nrels; k++)
                    if (!resolve(f, a->rels[k].sym)) *table_slot(&undefined, a->rels[k].sym, 1) = a;
            }
        if (!table_get(&globals, "main")) *table_slot(&undefined, "main", 1) = NULL;
        if (undefined.used == 0) return;
        for (LibMember *m = members; m; m = m->next) {
            if (m->loaded) continue;
            for (int i = 0; i < m->ndefines; i++)
                if (table_slot(&undefined, m->defines[i], 0) && !table_get(&globals, m->defines[i])) {
                    m->loaded = 1;
                    if (occ_trace_members) printf("occ: member %s\n", m->name);
                    link_add_unit(parse_object(m->data, m->length, m->name));
                    loaded = 1;
                    break;
                }
        }
        if (!loaded) return;
    }
}

static NameTable undefined_names;
static int undefined_count;

static void mark_live(Atom *root)
{
    int cap = 1024, n = 0;
    Atom **stack = occ_alloc(sizeof(Atom *) * (size_t)cap);
    root->live = 1;
    stack[n++] = root;
    while (n > 0) {
        Atom *a = stack[--n];
        for (int k = 0; k < a->nrels; k++) {
            Atom *t = resolve(a->file, a->rels[k].sym);
            if (!t) {
                /* Report each missing name once, then stop after the walk. */
                if (!table_slot(&undefined_names, a->rels[k].sym, 0)) {
                    *table_slot(&undefined_names, a->rels[k].sym, 1) = root;
                    fprintf(stderr, "occ: undefined symbol '%s' (used by %s in %s)\n",
                            a->rels[k].sym, a->name, a->file->name);
                    undefined_count++;
                }
                continue;
            }
            if (t->live) continue;
            t->live = 1;
            if (n == cap) {
                Atom **bigger = occ_alloc(sizeof(Atom *) * (size_t)cap * 2);
                memcpy(bigger, stack, sizeof(Atom *) * (size_t)cap);
                stack = bigger;
                cap *= 2;
            }
            stack[n++] = t;
        }
    }
}

static void put_be(unsigned char *p, uint64_t value, int bytes)
{
    for (int k = bytes - 1; k >= 0; k--) {
        p[k] = (unsigned char)(value & 0xff);
        value >>= 8;
    }
}

void link_program(const char *output_path)
{
    load_needed_members();
    if (!table_get(&globals, "main")) occ_fatal("no main function");
    Atom *entry = table_get(&globals, "__occ_entry");
    Atom *exit_fn = table_get(&globals, "exit");
    ObjFile *start = generate_start(entry && entry->section == SEC_TEXT,
                                    exit_fn && exit_fn->section == SEC_TEXT);
    link_add_unit(start);
    mark_live(start->atoms[0]);
    if (undefined_count) occ_fatal("%d undefined symbol%s", undefined_count, undefined_count == 1 ? "" : "s");

    /* Layout: _start first, then text in file order, data, bss. */
    uint64_t text_size = 0;
    start->atoms[0]->address = TEXT_BASE;
    text_size = start->atoms[0]->size;
    for (ObjFile *f = files; f; f = f->next)
        for (int i = 0; i < f->natoms; i++) {
            Atom *a = f->atoms[i];
            if (!a->live || a->section != SEC_TEXT || a == start->atoms[0]) continue;
            text_size = (text_size + 3) & ~3ULL;
            a->address = TEXT_BASE + text_size;
            text_size += a->size;
        }
    uint64_t data_base = (TEXT_BASE + text_size + 4095) & ~4095ULL;
    uint64_t data_size = 0;
    for (ObjFile *f = files; f; f = f->next)
        for (int i = 0; i < f->natoms; i++) {
            Atom *a = f->atoms[i];
            if (!a->live || a->section != SEC_DATA) continue;
            data_size = (data_size + (uint64_t)a->align - 1) / (uint64_t)a->align * (uint64_t)a->align;
            a->address = data_base + data_size;
            data_size += a->size;
        }
    data_size = (data_size + 15) & ~15ULL;
    uint64_t bss_size = 0;
    for (ObjFile *f = files; f; f = f->next)
        for (int i = 0; i < f->natoms; i++) {
            Atom *a = f->atoms[i];
            if (!a->live || a->section != SEC_BSS) continue;
            bss_size = (bss_size + (uint64_t)a->align - 1) / (uint64_t)a->align * (uint64_t)a->align;
            a->address = data_base + data_size + bss_size;
            bss_size += a->size;
        }

    unsigned char *text = occ_alloc((size_t)text_size + 4);
    unsigned char *data = occ_alloc((size_t)data_size + 1);
    for (ObjFile *f = files; f; f = f->next)
        for (int i = 0; i < f->natoms; i++) {
            Atom *a = f->atoms[i];
            if (!a->live || a->section == SEC_BSS) continue;
            unsigned char *at = a->section == SEC_TEXT ? text + (a->address - TEXT_BASE)
                                                       : data + (a->address - data_base);
            memcpy(at, a->bytes, (size_t)a->size);
            for (int k = 0; k < a->nrels; k++) {
                Rel *r = &a->rels[k];
                Atom *t = resolve(f, r->sym);
                uint64_t value = t->address + (uint64_t)r->addend;
                unsigned char *p = at + r->offset;
                if (r->kind == REL_DATA64) {
                    put_be(p, value, 8);
                } else if (r->kind == REL_CALL) {
                    int64_t disp = (int64_t)t->address - (int64_t)(a->address + r->offset);
                    if (disp < -(1 << 25) || disp >= (1 << 25)) occ_fatal("call to %s out of range", r->sym);
                    uint32_t word = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
                    word |= (uint32_t)disp & 0x03fffffc;
                    put_be(p, word, 4);
                } else {
                    if (value >> 31) occ_fatal("address of %s out of range", r->sym);
                    p[2] = (unsigned char)(value >> 24);
                    p[3] = (unsigned char)(value >> 16);
                    p[6] = (unsigned char)(value >> 8);
                    p[7] = (unsigned char)value;
                }
            }
        }

    /* ELF64 big-endian executable: two PT_LOAD segments. */
    Buffer out = {0};
    uint64_t data_offset = (FILE_TEXT_OFFSET + text_size + 4095) & ~4095ULL;
    static const unsigned char ident[16] = {0x7f, 'E', 'L', 'F', 2, 2, 1, 0};
    buffer_put(&out, ident, 16);
    put16(&out, 2);      /* ET_EXEC */
    put16(&out, 21);     /* EM_PPC64 */
    put32(&out, 1);
    put64(&out, TEXT_BASE);
    put64(&out, 64);     /* program headers */
    put64(&out, 0);
    put32(&out, 2);      /* ELFv2 */
    put16(&out, 64);
    put16(&out, 56);
    put16(&out, 2);
    put16(&out, 64);
    put16(&out, 0);
    put16(&out, 0);
    put32(&out, 1);      /* text */
    put32(&out, 5);
    put64(&out, FILE_TEXT_OFFSET);
    put64(&out, TEXT_BASE);
    put64(&out, TEXT_BASE);
    put64(&out, text_size);
    put64(&out, text_size);
    put64(&out, 4096);
    put32(&out, 1);      /* data + bss */
    put32(&out, 6);
    put64(&out, data_offset);
    put64(&out, data_base);
    put64(&out, data_base);
    put64(&out, data_size);
    put64(&out, data_size + bss_size);
    put64(&out, 4096);
    while (out.length < FILE_TEXT_OFFSET) buffer_byte(&out, 0);
    buffer_put(&out, text, (size_t)text_size);
    while (out.length < data_offset) buffer_byte(&out, 0);
    if (data_size) buffer_put(&out, data, (size_t)data_size);
    write_file(output_path, &out);
}
