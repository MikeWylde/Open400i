/*
 * rpghost.h: record files on a development machine, for rpgc and rpgrt.c
 * built with a host C compiler (make check-rpg-model). Not used on Open400i.
 *
 * LIB/FILE is the text file LIB.FILE.pf in $RPG_HOST_FILES (or the current
 * folder). Its first line describes the file, one word each:
 *
 *   NAME:TYPE:LENGTH   a field, in record order (TYPE A, S, L, T or Z);
 *                      S:7.2 is 7 digits, 2 of them decimal places
 *   6                  a key: the leading 6 bytes (the older form)
 *   key=CUST,AMOUNT-   a key: these fields in this order; '-' descending;
 *                      S key fields then sort by value
 *   unique=no          equal keys are allowed (unique is the default)
 *   over=LIB/FILE      a logical file: no fields and no records of its own,
 *                      the named physical file's with this file's key
 *
 * The other lines are the slots: '1' (live) or '0' (deleted), then the
 * record. This file is Open400i's own code (MIT License).
 */
#ifndef RPGHOST_H
#define RPGHOST_H

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RPG_HOST_FIELDS 16
#define RPG_HOST_PARTS 8

typedef struct {
    char path[512];   /* the physical file's text file */
    char header[512]; /* its first line, without the newline */
    char over[64];    /* a logical file: its physical file's name */
    int rcdlen, keylen, nfields, nparts, unique, logical, modern;
    char fname[RPG_HOST_FIELDS][11]; /* blank-padded */
    char ftype[RPG_HOST_FIELDS];
    int flen[RPG_HOST_FIELDS], foff[RPG_HOST_FIELDS];
    int fplaces[RPG_HOST_FIELDS];
    int part_field[RPG_HOST_PARTS], part_desc[RPG_HOST_PARTS];
} RpgHostFile;

static void rpg_host_path(const char *name, char *out, size_t size)
{
    const char *dir = getenv("RPG_HOST_FILES");
    snprintf(out, size, "%s/", dir ? dir : ".");
    size_t at = strlen(out);
    for (const char *p = name; *p && at + 4 < size; ++p) out[at++] = *p == '/' ? '.' : *p;
    strcpy(out + at, ".pf");
}

static int rpg_host_first_line(const char *path, char *line, size_t size)
{
    FILE *f = fopen(path, "r");
    if (!f) return -2;
    int ok = fgets(line, (int)size, f) != 0;
    fclose(f);
    if (!ok) return -74;
    line[strcspn(line, "\r\n")] = 0;
    return 0;
}

static int rpg_host_same_name(const char *padded, const char *name, size_t length)
{
    if (length > 10) return 0;
    for (size_t i = 0; i < 10; ++i) {
        char want = i < length ? (char)toupper((unsigned char)name[i]) : ' ';
        if ((char)toupper((unsigned char)padded[i]) != want) return 0;
    }
    return 1;
}

/* Reads LIB/FILE's description; 0, -2 (no such file) or -74 (not one). */
static int rpg_host_open(const char *name, RpgHostFile *h)
{
    char line[512], keyspec[256] = "", over[64] = "";
    memset(h, 0, sizeof(*h));
    h->unique = 1;
    rpg_host_path(name, h->path, sizeof(h->path));
    int r = rpg_host_first_line(h->path, line, sizeof(line));
    if (r) return r;
    char work[512];
    strcpy(work, line);
    int oldkey = 0;
    for (char *tok = strtok(work, " "); tok; tok = strtok(0, " ")) {
        if (strncmp(tok, "key=", 4) == 0) snprintf(keyspec, sizeof(keyspec), "%s", tok + 4);
        else if (strcmp(tok, "unique=no") == 0) h->unique = 0;
        else if (strncmp(tok, "over=", 5) == 0) snprintf(over, sizeof(over), "%s", tok + 5);
        else if (isdigit((unsigned char)tok[0])) oldkey = atoi(tok);
    }
    if (over[0]) {
        h->logical = 1;
        strcpy(h->over, over);
        rpg_host_path(over, h->path, sizeof(h->path));
        r = rpg_host_first_line(h->path, line, sizeof(line));
        if (r) return -74;
    }
    strcpy(h->header, line);
    strcpy(work, line);
    for (char *tok = strtok(work, " "); tok; tok = strtok(0, " ")) {
        char *c1 = strchr(tok, ':');
        char *c2 = c1 ? strchr(c1 + 1, ':') : 0;
        if (!c2) continue;
        if (h->nfields == RPG_HOST_FIELDS) return -74;
        int i = h->nfields++;
        memset(h->fname[i], ' ', 10);
        memcpy(h->fname[i], tok, (size_t)(c1 - tok) > 10 ? 10 : (size_t)(c1 - tok));
        h->ftype[i] = c1[1];
        h->flen[i] = atoi(c2 + 1);
        const char *point = strchr(c2 + 1, '.');
        h->fplaces[i] = point ? atoi(point + 1) : 0;
        h->foff[i] = h->rcdlen;
        h->rcdlen += h->flen[i];
    }
    if (keyspec[0]) {
        h->modern = 1;
        for (char *p = keyspec; *p;) {
            size_t n = strcspn(p, ",");
            int desc = n > 0 && p[n - 1] == '-';
            int found = -1;
            for (int i = 0; i < h->nfields; ++i)
                if (rpg_host_same_name(h->fname[i], p, n - (size_t)desc)) found = i;
            if (found < 0 || h->nparts == RPG_HOST_PARTS) return -74;
            h->part_field[h->nparts] = found;
            h->part_desc[h->nparts++] = desc;
            h->keylen += h->flen[found];
            p += n;
            if (*p == ',') ++p;
        }
    } else if (oldkey > 0) {
        h->keylen = oldkey;
        for (int i = 0; i < h->nfields && h->foff[i] < oldkey && h->nparts < RPG_HOST_PARTS; ++i)
            h->part_field[h->nparts++] = i;
    }
    if (h->nparts == 0) h->unique = 0;
    return 0;
}

/* The RECORD_DESCRIBE layout (docs/mi-abi-v1.md, call 20). */
static int rpg_host_describe(const RpgHostFile *h, int slots, unsigned char *out, int capacity)
{
    if (capacity < 8 + 16 * h->nfields) return -75;
    out[0] = (unsigned char)(h->rcdlen >> 8);
    out[1] = (unsigned char)h->rcdlen;
    out[2] = (unsigned char)(h->keylen >> 8);
    out[3] = (unsigned char)h->keylen;
    out[4] = (unsigned char)((h->unique ? 1 : 0) | (h->logical ? 2 : 0) | (h->modern ? 4 : 0));
    out[5] = (unsigned char)h->nfields;
    out[6] = (unsigned char)(slots >> 8);
    out[7] = (unsigned char)slots;
    for (int i = 0; i < h->nfields; ++i) {
        unsigned char *e = out + 8 + 16 * i;
        memcpy(e, h->fname[i], 10);
        e[10] = (unsigned char)h->ftype[i];
        e[11] = (unsigned char)h->flen[i];
        e[12] = (unsigned char)(h->foff[i] >> 8);
        e[13] = (unsigned char)h->foff[i];
        e[14] = (unsigned char)h->fplaces[i];
        e[15] = 0;
        if (h->modern)
            for (int k = 0; k < h->nparts; ++k)
                if (h->part_field[k] == i) e[15] = (unsigned char)((k + 1) | (h->part_desc[k] ? 0x80 : 0));
    }
    return h->nfields;
}

#endif
