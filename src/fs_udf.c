/* UDF 1.02-2.60 on a single plain/sparable partition (virtual-partition VAT discs are skipped). */
#include "dd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct udf {
    u32 bs;
    u64 part; /* partition start in bytes */
};
struct ext {
    u64 off;
    u32 len;
    int type;
};
struct ufile {
    u64 size;
    int n;
    u32 elen;
    struct ext *e;
    u8 *embed;
    int dir;
};

static void put_ext(struct ext **e, int *n, int *cap, u64 off, u32 raw)
{
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *e = realloc(*e, *cap * sizeof **e);
    }
    (*e)[*n].off = off;
    (*e)[*n].len = raw & 0x3FFFFFFF;
    (*e)[*n].type = raw >> 30;
    (*n)++;
}

/* Reads the ICB at partition block `lbn`. Returns an owned ufile (extents + embedded data in one block). */
static struct ufile *icb_load(struct udf *u, dd_src *s, u32 lbn)
{
    u8 *b = malloc(u->bs);
    if (!b) return NULL;
    if (!dd_pread(s, u->part + (u64)lbn * u->bs, b, u->bs)) {
        free(b);
        return NULL;
    }
    u32 tag = le16(b);
    if (tag != 261 && tag != 266) {
        free(b);
        return NULL;
    }
    int ext = tag == 266, atype = le16(b + 34) & 7;
    u64 size = le64(b + 56);
    u32 lea = le32(b + (ext ? 208 : 168)), lad = le32(b + (ext ? 212 : 172));
    u32 hdr = ext ? 216 : 176;
    struct ufile *f = NULL;
    struct ext *e = NULL;
    int n = 0, cap = 0;
    u8 *emb = NULL;
    if (hdr + (u64)lea + lad > u->bs) lad = lea > u->bs - hdr ? 0 : u->bs - hdr - lea;
    const u8 *ad = b + hdr + lea;
    int dir = b[27] == 4;
    if (atype == 3) {
        emb = malloc(lad ? lad : 1);
        if (emb) memcpy(emb, ad, lad);
    } else {
        int sz = atype == 0 ? 8 : 16;
        u8 *cont = NULL;
        for (int guard = 0; guard < 4096; guard++) {
            u32 off = 0, lenad = lad;
            const u8 *p = ad;
            u32 next_raw = 0, next_pos = 0;
            int have_next = 0;
            for (; off + sz <= lenad; off += sz) {
                u32 raw = le32(p + off), pos = le32(p + off + 4);
                if ((raw >> 30) == 3) {
                    next_raw = raw;
                    next_pos = pos;
                    have_next = 1;
                    break;
                }
                if (raw & 0x3FFFFFFF) put_ext(&e, &n, &cap, u->part + (u64)pos * u->bs, raw);
            }
            if (!have_next) break;
            free(cont);
            u32 cl = next_raw & 0x3FFFFFFF;
            if (cl < 24 || cl > (1u << 20)) break;
            cont = malloc(cl);
            if (!cont || !dd_pread(s, u->part + (u64)next_pos * u->bs, cont, cl)) break;
            lad = le32(cont + 20);
            if (lad > cl - 24) lad = cl - 24;
            ad = cont + 24;
        }
        free(cont);
    }
    f = calloc(1, sizeof *f);
    if (f) {
        f->size = size;
        f->n = n;
        f->e = e;
        f->embed = emb;
        f->elen = emb ? lad : 0;
        f->dir = dir;
        e = NULL;
        emb = NULL;
    }
    free(e);
    free(emb);
    free(b);
    return f;
}
static void ufree(struct ufile *f)
{
    if (f) {
        free(f->e);
        free(f->embed);
        free(f);
    }
}

static i64 ufile_read(struct udf *u, dd_src *s, struct ufile *f, u64 off, void *buf, size_t len)
{
    u8 *o = buf;
    size_t done = 0;
    if (off >= f->size) return 0;
    if (len > f->size - off) len = (size_t)(f->size - off);
    if (f->embed) {
        if (off >= f->elen) return 0;
        size_t k = len < f->elen - off ? len : f->elen - off;
        memcpy(o, f->embed + off, k);
        return (i64)k;
    }
    u64 pos = 0;
    for (int i = 0; i < f->n && done < len; i++) {
        u64 end = pos + f->e[i].len;
        if (off + done < end) {
            u64 in = off + done - pos;
            size_t k = len - done;
            if (k > f->e[i].len - in) k = (size_t)(f->e[i].len - in);
            if (f->e[i].type == 0) {
                i64 g = s->read(s, f->e[i].off + in, o + done, k);
                if (g < 0) return done ? (i64)done : -1;
                done += g;
                if ((size_t)g < k) break;
            } else {
                memset(o + done, 0, k);
                done += k;
            }
        }
        pos = end;
    }
    (void)u;
    return (i64)done;
}

static i64 udf_read(dd_vol *v, dd_node *n, u64 off, void *buf, size_t len)
{
    struct ufile *f = n->x;
    if (!f) {
        f = icb_load(v->p, v->src, (u32)n->a);
        n->x = f;
    }
    return f ? ufile_read(v->p, v->src, f, off, buf, len) : -1;
}

static void udf_name(const u8 *p, int l, char *out, size_t cap)
{
    if (!l) {
        out[0] = 0;
        return;
    }
    if (p[0] == 16)
        dd_utf16(p + 1, (l - 1) / 2, 1, out, cap);
    else {
        size_t o = 0;
        for (int i = 1; i < l && o + 3 < cap; i++) {
            if (p[i] < 0x80)
                out[o++] = p[i];
            else {
                out[o++] = 0xC0 | p[i] >> 6;
                out[o++] = 0x80 | (p[i] & 63);
            }
        }
        out[o] = 0;
    }
}

static int udf_readdir(dd_vol *v, dd_node *d)
{
    struct udf *u = v->p;
    struct ufile *f = icb_load(u, v->src, (u32)d->a);
    if (!f || f->size > (64u << 20)) {
        ufree(f);
        return -1;
    }
    u8 *buf = malloc((size_t)f->size + 64);
    if (!buf) {
        ufree(f);
        return -1;
    }
    i64 g = ufile_read(u, v->src, f, 0, buf, (size_t)f->size);
    size_t total = g > 0 ? (size_t)g : 0;
    for (size_t p = 0; p + 38 <= total;) {
        if (le16(buf + p) != 257) {
            p += 4;
            continue;
        } /* resync on damaged directories */
        u8 fl = buf[p + 18];
        int lfi = buf[p + 19];
        u32 liu = le16(buf + p + 36);
        size_t len = (38 + liu + lfi + 3) & ~(size_t)3;
        if (p + len > total) break;
        if (!(fl & 12) && lfi) {
            char nm[1024];
            udf_name(buf + p + 38 + liu, lfi, nm, sizeof nm);
            u32 lbn = le32(buf + p + 24);
            struct ufile *ch = icb_load(u, v->src, lbn);
            dd_node *k = dd_add(d, nm, (fl & 2) != 0, (fl & 2) ? 0 : ch ? ch->size : 0);
            if (k) k->a = lbn;
            ufree(ch);
        }
        p += len;
    }
    free(buf);
    ufree(f);
    return 0;
}

static void destroy(dd_vol *v)
{
    free(v->p);
}
static int udf_locate(dd_vol *v, dd_node *n, u64 *off)
{
    struct ufile *f = n->x;
    if (!f) {
        f = icb_load(v->p, v->src, (u32)n->a);
        n->x = f;
    }
    if (!f || f->embed || f->n < 1 || f->e[0].type != 0) return 0;
    for (int i = 1; i < f->n; i++)
        if (f->e[i].off != f->e[i - 1].off + f->e[i - 1].len) return 0; /* fragmented */
    *off = f->e[0].off;
    return 1;
}
static const dd_fsops udf_ops = {udf_readdir, udf_read, destroy, udf_locate};

int fs_udf_probe(dd_ctx *c, dd_src *s, dd_node *under)
{
    u8 b[2048];
    int nsr = 0;
    for (int i = 16; i < 40 && dd_pread(s, (u64)i * 2048, b, 8); i++)
        if (!memcmp(b + 1, "NSR02", 5) || !memcmp(b + 1, "NSR03", 5)) {
            nsr = 1;
            break;
        }
    if (!nsr) return 0;
    static const u32 sizes[] = {2048, 512, 4096, 1024};
    for (int k = 0; k < 4; k++) {
        u32 bs = sizes[k];
        u8 *blk = malloc(bs > 2048 ? bs : 2048);
        if (!blk) return 0;
        u64 avdp[2] = {256ULL * bs, s->size > 256ULL * bs ? s->size - 256ULL * bs : 0};
        for (int a = 0; a < 2; a++) {
            if (!avdp[a] || !dd_pread(s, avdp[a], blk, bs) || le16(blk) != 2) continue;
            u32 vlen = le32(blk + 16);
            u64 vloc = (u64)le32(blk + 20) * bs;
            u64 pstart = 0;
            int have_p = 0, virt = 0;
            u32 lbs = 0;
            u32 fsd = 0;
            char lab[160] = "";
            for (u32 o = 0; o < vlen && o < 64 * bs; o += bs) {
                if (!dd_pread(s, vloc + o, blk, bs)) break;
                u32 tag = le16(blk);
                if (tag == 8) break;
                if (tag == 5 && !have_p) {
                    pstart = (u64)le32(blk + 188) * bs;
                    have_p = 1;
                }
                if (tag == 6) {
                    lbs = le32(blk + 212);
                    fsd = le32(blk + 252);
                    udf_name(blk + 84, blk[84 + 127] < 127 ? blk[84 + 127] : 0, lab, sizeof lab);
                    u32 nmaps = le32(blk + 268);
                    const u8 *m = blk + 440;
                    for (u32 i = 0; i < nmaps && m + 6 < blk + bs; i++) {
                        if (m[0] == 2 && !memcmp(m + 5, "*UDF Virtual", 12)) virt = 1;
                        m += m[1] ? m[1] : 6;
                    }
                }
            }
            if (!have_p || lbs != bs || virt) continue;
            u8 *fb = malloc(bs);
            if (!fb) continue;
            int ok = dd_pread(s, pstart + (u64)fsd * bs, fb, bs) && le16(fb) == 256;
            u32 root = le32(fb + 404);
            free(fb);
            if (!ok) continue;
            struct udf *u = calloc(1, sizeof *u);
            u->bs = bs;
            u->part = pstart;
            char nm[200];
            snprintf(nm, sizeof nm, "UDF%s%s", lab[0] ? " - " : "", lab);
            dd_node *r = dd_add_volume(c, under, nm, &udf_ops, s, u);
            if (r) {
                r->a = root;
                free(blk);
                return 1;
            }
        }
        free(blk);
    }
    return 0;
}
