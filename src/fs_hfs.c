/* HFS+ / HFSX, classic HFS (and HFS+ inside an HFS wrapper). Catalog is loaded once; files with
 * more than 8 (HFS+) or 3 (HFS) extents need the extents-overflow file, which is not read. */
#include "dd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct hext {
    u32 start, count;
};
struct hent {
    u32 parent, id;
    int isdir;
    char *name;
    u64 size;
    int ne;
    struct hext e[8];
};
struct hfs {
    int plus;
    u32 bs;
    u64 base;
    struct hent *e;
    size_t n;
};

static i64 fork_read(struct hfs *h, dd_src *s, const struct hext *e, int ne, u64 lsize, u64 off, void *buf, size_t len)
{
    u8 *o = buf;
    size_t done = 0;
    if (off >= lsize) return 0;
    if (len > lsize - off) len = (size_t)(lsize - off);
    u64 pos = 0;
    for (int i = 0; i < ne && done < len; i++) {
        u64 end = pos + (u64)e[i].count * h->bs;
        if (off + done < end) {
            u64 in = off + done - pos;
            size_t k = len - done;
            if (k > end - pos - in) k = (size_t)(end - pos - in);
            i64 g = s->read(s, h->base + (u64)e[i].start * h->bs + in, o + done, k);
            if (g < 0) return done ? (i64)done : -1;
            done += g;
            if ((size_t)g < k) break;
        }
        pos = end;
    }
    return (i64)done;
}

static const u16 mac_roman[128] = {
    0xC4,   0xC5,   0xC7,   0xC9,   0xD1,   0xD6,   0xDC,   0xE1,   0xE0,   0xE2,   0xE4, 0xE3,   0xE5,
    0xE7,   0xE9,   0xE8,   0xEA,   0xEB,   0xED,   0xEC,   0xEE,   0xEF,   0xF1,   0xF3, 0xF2,   0xF4,
    0xF6,   0xF5,   0xFA,   0xF9,   0xFB,   0xFC,   0x2020, 0xB0,   0xA2,   0xA3,   0xA7, 0x2022, 0xB6,
    0xDF,   0xAE,   0xA9,   0x2122, 0xB4,   0xA8,   0x2260, 0xC6,   0xD8,   0x221E, 0xB1, 0x2264, 0x2265,
    0xA5,   0xB5,   0x2202, 0x2211, 0x220F, 0x3C0,  0x222B, 0xAA,   0xBA,   0x3A9,  0xE6, 0xF8,   0xBF,
    0xA1,   0xAC,   0x221A, 0x192,  0x2248, 0x2206, 0xAB,   0xBB,   0x2026, 0xA0,   0xC0, 0xC3,   0xD5,
    0x152,  0x153,  0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7,   0x25CA, 0xFF, 0x178,  0x2044,
    0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02, 0x2021, 0xB7,   0x201A, 0x201E, 0x2030, 0xC2, 0xCA,   0xC1,
    0xCB,   0xC8,   0xCD,   0xCE,   0xCF,   0xCC,   0xD3,   0xD4,   0xF8FF, 0xD2,   0xDA, 0xDB,   0xD9,
    0x131,  0x2C6,  0x2DC,  0xAF,   0x2D8,  0x2D9,  0x2DA,  0xB8,   0x2DD,  0x2DB,  0x2C7};

static void macroman(const u8 *p, int n, char *out, size_t cap)
{
    size_t o = 0;
    for (int i = 0; i < n && o + 4 < cap; i++) {
        unsigned c = p[i] < 0x80 ? p[i] : mac_roman[p[i] - 0x80];
        if (c < 0x80)
            out[o++] = c;
        else if (c < 0x800) {
            out[o++] = 0xC0 | c >> 6;
            out[o++] = 0x80 | (c & 63);
        } else {
            out[o++] = 0xE0 | c >> 12;
            out[o++] = 0x80 | (c >> 6 & 63);
            out[o++] = 0x80 | (c & 63);
        }
    }
    out[o] = 0;
}

static int cmp_parent(const void *a, const void *b)
{
    u32 x = ((const struct hent *)a)->parent, y = ((const struct hent *)b)->parent;
    return x < y ? -1 : x > y;
}

/* Walks the leaf nodes of the catalog B-tree into h->e. label receives the volume name (HFS+). */
static int load_catalog(struct hfs *h, const u8 *cat, size_t clen, char *label)
{
    if (clen < 512) return -1;
    u32 nsize = be16(cat + 14 + 18), node = be32(cat + 14 + 10);
    if (nsize < 512 || nsize > 32768) return -1;
    size_t cap = 0;
    for (u32 guard = 0; node && guard < (1u << 22); guard++) {
        u64 off = (u64)node * nsize;
        if (off + nsize > clen) break;
        const u8 *nd = cat + off;
        if (nd[8] != 0xFF) break;
        u32 next = be32(nd), nrec = be16(nd + 10);
        for (u32 i = 0; i < nrec; i++) {
            u32 ro = be16(nd + nsize - 2 * (i + 1));
            if (ro + 8 > nsize) continue;
            const u8 *r = nd + ro, *end = nd + nsize;
            u32 parent;
            char nm[1024];
            const u8 *data;
            if (h->plus) {
                u32 kl = be16(r);
                parent = be32(r + 2);
                u32 nl = be16(r + 6);
                if (r + 8 + 2 * nl > end || nl > 255) continue;
                dd_utf16(r + 8, nl, 1, nm, sizeof nm);
                data = r + ((2 + kl + 1) & ~1u);
            } else {
                u32 kl = r[0];
                parent = be32(r + 2);
                u32 nl = r[6];
                if (r + 7 + nl > end || nl > 31) continue;
                macroman(r + 7, nl, nm, sizeof nm);
                data = r + ((1 + kl + 1) & ~1u);
            }
            if (data + 10 > end) continue;
            int type = h->plus ? (int)be16(data) : data[0];
            if (type == 3 && h->plus && parent == 2 && !nm[0] &&
                data + 10 < end) { /* root folder thread: volume name */
                u32 nl = be16(data + 8);
                if (data + 10 + 2 * nl <= end && nl < 100) dd_utf16(data + 10, nl, 1, label, 160);
                continue;
            }
            if (type != 1 && type != 2) continue;
            if (!nm[0] || !strncmp(nm, ".HFS+ Private", 13)) continue; /* hidden metadata folders */
            if (h->n == cap) {
                cap = cap ? cap * 2 : 1024;
                h->e = realloc(h->e, cap * sizeof *h->e);
                if (!h->e) return -1;
            }
            struct hent *e = &h->e[h->n];
            memset(e, 0, sizeof *e);
            e->parent = parent;
            e->isdir = type == 1;
            e->name = strdup(nm);
            if (h->plus) {
                e->id = be32(data + 8);
                if (type == 2 && data + 168 <= end) {
                    e->size = be64(data + 88);
                    e->ne = 8;
                    for (int k = 0; k < 8; k++) {
                        e->e[k].start = be32(data + 104 + 8 * k);
                        e->e[k].count = be32(data + 108 + 8 * k);
                    }
                }
            } else if (type == 1)
                e->id = be32(data + 6);
            else if (data + 86 <= end) {
                e->id = be32(data + 20);
                e->size = be32(data + 26);
                e->ne = 3;
                for (int k = 0; k < 3; k++) {
                    e->e[k].start = be16(data + 74 + 4 * k);
                    e->e[k].count = be16(data + 76 + 4 * k);
                }
            }
            h->n++;
        }
        node = next;
    }
    if (h->n)
        qsort(h->e, h->n, sizeof *h->e,
              cmp_parent); /* stable enough: names within a parent keep B-tree order via qsort on parent only */
    return 0;
}

static int hfs_readdir(dd_vol *v, dd_node *d)
{
    struct hfs *h = v->p;
    size_t lo = 0, hi = h->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (h->e[m].parent < d->a)
            lo = m + 1;
        else
            hi = m;
    }
    for (size_t i = lo; i < h->n && h->e[i].parent == d->a; i++) {
        struct hent *e = &h->e[i];
        if (e->id == 2 && e->isdir) continue;
        dd_node *k = dd_add(d, e->name, e->isdir, e->isdir ? 0 : e->size);
        if (k) k->a = e->isdir ? e->id : i;
    }
    return 0;
}
static i64 hfs_read(dd_vol *v, dd_node *n, u64 off, void *buf, size_t len)
{
    struct hfs *h = v->p;
    struct hent *e = &h->e[n->a];
    return fork_read(h, v->src, e->e, e->ne, e->size, off, buf, len);
}
static void hfs_destroy(dd_vol *v)
{
    struct hfs *h = v->p;
    for (size_t i = 0; i < h->n; i++)
        free(h->e[i].name);
    free(h->e);
    free(h);
}
static const dd_fsops hfs_ops = {hfs_readdir, hfs_read, hfs_destroy, NULL};

static int mount(dd_ctx *c, dd_src *s, dd_node *under, int plus, u32 bs, u64 base, const struct hext *ce, int nce,
                 u64 clen, const char *deflabel)
{
    struct hfs *h = calloc(1, sizeof *h);
    if (!h) return 0;
    h->plus = plus;
    h->bs = bs;
    h->base = base;
    if (clen > (256u << 20)) {
        free(h);
        return 0;
    }
    u8 *cat = malloc((size_t)clen + 1);
    char label[200] = "";
    if (!cat || fork_read(h, s, ce, nce, clen, 0, cat, (size_t)clen) != (i64)clen ||
        load_catalog(h, cat, (size_t)clen, label) || !h->n) {
        free(cat);
        hfs_destroy(&(dd_vol){.p = h});
        return 0;
    }
    free(cat);
    char nm[260];
    const char *l = label[0] ? label : deflabel;
    snprintf(nm, sizeof nm, "%s%s%s", plus ? "HFS+" : "HFS", l[0] ? " - " : "", l);
    dd_node *r = dd_add_volume(c, under, nm, &hfs_ops, s, h);
    if (!r) return 0;
    r->a = 2;
    return 1;
}

int fs_hfs_probe(dd_ctx *c, dd_src *s, dd_node *under, int depth)
{
    u8 b[512];
    if (!dd_pread(s, 1024, b, 512)) return 0;
    u16 sig = be16(b);
    if (sig == 0x482B || sig == 0x4858) {
        u32 bs = be32(b + 40);
        if (!bs || (bs & 511)) return 0;
        struct hext ce[8];
        for (int k = 0; k < 8; k++) {
            ce[k].start = be32(b + 272 + 16 + 8 * k);
            ce[k].count = be32(b + 272 + 20 + 8 * k);
        }
        return mount(c, s, under, 1, bs, 0, ce, 8, be64(b + 272), "");
    }
    if (sig == 0x4244) {
        u32 bs = be32(b + 20);
        u64 base = (u64)be16(b + 28) * 512;
        if (!bs || (bs & 511)) return 0;
        if (be16(b + 124) == 0x482B && depth < 3) { /* HFS+ volume embedded in an HFS wrapper */
            u64 off = base + (u64)be16(b + 126) * bs, len = (u64)be16(b + 128) * bs;
            if (off >= s->size) return 0;
            if (len > s->size - off) len = s->size - off;
            return fs_hfs_probe(c, dd_window(c, s, off, len), under, depth + 1);
        }
        struct hext ce[3];
        char vn[40];
        for (int k = 0; k < 3; k++) {
            ce[k].start = be16(b + 150 + 4 * k);
            ce[k].count = be16(b + 152 + 4 * k);
        }
        macroman(b + 37, b[36] < 27 ? b[36] : 27, vn, sizeof vn);
        return mount(c, s, under, 0, bs, base, ce, 3, be32(b + 146), vn);
    }
    return 0;
}
