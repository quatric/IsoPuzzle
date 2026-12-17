/* FAT12 / FAT16 / FAT32 with long file names. Reads the whole FAT into memory. */
#include "dd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct fat {
    u32 bps, spc, type, root_ent, root_cluster, nclusters;
    u64 root_off, data_off;
    u8 *fat;
    size_t fatlen;
    const dd_node *cn;
    u64 cidx;
    u32 ccl; /* chain walk cache for sequential reads */
};

static u32 next_cl(struct fat *f, u32 c)
{
    if (f->type == 12) {
        size_t i = c + c / 2;
        if (i + 1 >= f->fatlen) return 0xFFFFFFFF;
        u32 v = f->fat[i] | f->fat[i + 1] << 8;
        v = c & 1 ? v >> 4 : v & 0xFFF;
        return v >= 0xFF8 ? 0xFFFFFFFF : v;
    }
    if (f->type == 16) {
        if ((size_t)c * 2 + 2 > f->fatlen) return 0xFFFFFFFF;
        u32 v = le16(f->fat + c * 2);
        return v >= 0xFFF8 ? 0xFFFFFFFF : v;
    }
    if ((size_t)c * 4 + 4 > f->fatlen) return 0xFFFFFFFF;
    u32 v = le32(f->fat + c * 4) & 0x0FFFFFFF;
    return v >= 0x0FFFFFF8 ? 0xFFFFFFFF : v;
}
static int valid_cl(struct fat *f, u32 c)
{
    return c >= 2 && c < f->nclusters + 2;
}
static u64 cl_off(struct fat *f, u32 c)
{
    return f->data_off + (u64)(c - 2) * f->spc * f->bps;
}

static i64 fat_read(dd_vol *v, dd_node *n, u64 off, void *buf, size_t len)
{
    struct fat *f = v->p;
    u32 csz = f->spc * f->bps;
    u8 *o = buf;
    size_t done = 0;
    u64 idx = off / csz;
    u32 cl = (u32)n->a;
    if (f->cn == n && f->cidx <= idx) {
        idx -= f->cidx;
        cl = f->ccl;
    } else {
        f->cidx = 0;
    }
    u64 base_idx = f->cidx;
    for (u64 i = 0; i < idx && valid_cl(f, cl); i++)
        cl = next_cl(f, cl);
    u64 cur = base_idx + idx;
    while (done < len && valid_cl(f, cl)) {
        f->cn = n;
        f->cidx = cur;
        f->ccl = cl;
        u64 in = (off + done) % csz;
        size_t k = csz - in;
        if (k > len - done) k = len - done;
        i64 g = v->src->read(v->src, cl_off(f, cl) + in, o + done, k);
        if (g < 0) return done ? (i64)done : -1;
        done += g;
        if ((size_t)g < k) break;
        if (in + k == csz) {
            cl = next_cl(f, cl);
            cur++;
        }
    }
    return (i64)done;
}

static void latin1(const u8 *p, int n, char *out)
{
    char *o = out;
    for (int i = 0; i < n; i++) {
        if (p[i] < 0x80)
            *o++ = p[i];
        else {
            *o++ = 0xC0 | p[i] >> 6;
            *o++ = 0x80 | (p[i] & 63);
        }
    }
    *o = 0;
}
static u8 sfn_sum(const u8 *s)
{
    u8 c = 0;
    for (int i = 0; i < 11; i++)
        c = ((c & 1) << 7) + (c >> 1) + s[i];
    return c;
}

static int fat_readdir(dd_vol *v, dd_node *d)
{
    struct fat *f = v->p;
    u8 *buf = NULL;
    size_t len = 0;
    if (d->a == 0 && f->type != 32) {
        len = (size_t)f->root_ent * 32;
        buf = malloc(len + 1);
        if (!buf || !dd_pread(v->src, f->root_off, buf, len)) {
            free(buf);
            return -1;
        }
    } else {
        u32 cl = (u32)(d->a ? d->a : f->root_cluster), csz = f->spc * f->bps;
        size_t cap = 0;
        for (u32 guard = 0; valid_cl(f, cl) && guard < (1u << 16); guard++) {
            if (len + csz > cap) {
                cap = cap ? cap * 2 : csz * 8;
                buf = realloc(buf, cap);
                if (!buf) return -1;
            }
            if (!dd_pread(v->src, cl_off(f, cl), buf + len, csz)) break;
            len += csz;
            cl = next_cl(f, cl);
        }
        if (!buf) return -1;
    }
    u16 lfn[20 * 13 + 1];
    int nlfn = 0;
    u8 lsum = 0, lseq = 0;
    for (size_t p = 0; p + 32 <= len; p += 32) {
        const u8 *e = buf + p;
        if (!e[0]) break;
        if (e[0] == 0xE5) {
            nlfn = 0;
            continue;
        }
        if (e[11] == 0x0F) {
            int seq = e[0] & 0x1F;
            if (e[0] & 0x40) {
                nlfn = 0;
                memset(lfn, 0, sizeof lfn);
                lsum = e[13];
                lseq = (u8)seq;
            }
            if (seq < 1 || seq > 20 || lsum != e[13]) {
                nlfn = 0;
                continue;
            }
            static const int pos[13] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
            for (int i = 0; i < 13; i++)
                lfn[(seq - 1) * 13 + i] = le16(e + pos[i]);
            nlfn = lseq;
            continue;
        }
        if (e[11] & 0x08) {
            nlfn = 0;
            continue;
        } /* volume label */
        char nm[1024];
        if (nlfn && sfn_sum(e) == lsum) {
            u8 tmp[20 * 13 * 2];
            int cnt = 0;
            while (cnt < nlfn * 13 && lfn[cnt] && lfn[cnt] != 0xFFFF) {
                tmp[cnt * 2] = lfn[cnt] >> 8;
                tmp[cnt * 2 + 1] = (u8)lfn[cnt];
                cnt++;
            }
            dd_utf16(tmp, cnt, 1, nm, sizeof nm);
        } else {
            u8 base[8], ext[3];
            memcpy(base, e, 8);
            memcpy(ext, e + 8, 3);
            if (base[0] == 0x05) base[0] = 0xE5;
            int bl = 8, el = 3;
            while (bl && base[bl - 1] == ' ')
                bl--;
            while (el && ext[el - 1] == ' ')
                el--;
            if (e[12] & 0x08)
                for (int i = 0; i < bl; i++)
                    if (base[i] >= 'A' && base[i] <= 'Z') base[i] += 32;
            if (e[12] & 0x10)
                for (int i = 0; i < el; i++)
                    if (ext[i] >= 'A' && ext[i] <= 'Z') ext[i] += 32;
            char b8[40], e3[16];
            latin1(base, bl, b8);
            latin1(ext, el, e3);
            snprintf(nm, sizeof nm, "%s%s%s", b8, el ? "." : "", e3);
        }
        nlfn = 0;
        if (!strcmp(nm, ".") || !strcmp(nm, "..")) continue;
        int dir = (e[11] & 0x10) != 0;
        dd_node *k = dd_add(d, nm, dir, dir ? 0 : le32(e + 28));
        if (k) k->a = le16(e + 26) | (f->type == 32 ? (u32)le16(e + 20) << 16 : 0);
    }
    free(buf);
    return 0;
}
static void fat_destroy(dd_vol *v)
{
    struct fat *f = v->p;
    free(f->fat);
    free(f);
}
static const dd_fsops fat_ops = {fat_readdir, fat_read, fat_destroy, NULL};

int fs_fat_probe(dd_ctx *c, dd_src *s, dd_node *under)
{
    u8 b[512];
    if (!dd_pread(s, 0, b, 512) || b[510] != 0x55 || b[511] != 0xAA) return 0;
    if (!memcmp(b + 3, "NTFS", 4) || !memcmp(b + 3, "EXFAT", 5) || (b[0] != 0xEB && b[0] != 0xE9)) return 0;
    u32 bps = le16(b + 11), spc = b[13], res = le16(b + 14), nfat = b[16], rent = le16(b + 17);
    u32 total = le16(b + 19) ? le16(b + 19) : le32(b + 32), fsz = le16(b + 22) ? le16(b + 22) : le32(b + 36);
    if ((bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) || !spc || (spc & (spc - 1)) || spc > 128) return 0;
    if (!res || nfat < 1 || nfat > 4 || !fsz || !total) return 0;
    u32 rootsec = (rent * 32 + bps - 1) / bps;
    u64 data = (u64)res + (u64)nfat * fsz + rootsec;
    if (data >= total) return 0;
    u32 ncl = (u32)((total - data) / spc);
    struct fat *f = calloc(1, sizeof *f);
    if (!f) return 0;
    f->bps = bps;
    f->spc = spc;
    f->root_ent = rent;
    f->nclusters = ncl;
    f->type = ncl < 4085 ? 12 : ncl < 65525 ? 16 : 32;
    if ((f->type == 32) != (rent == 0)) {
        free(f);
        return 0;
    }
    f->root_off = ((u64)res + (u64)nfat * fsz) * bps;
    f->data_off = data * bps;
    f->root_cluster = f->type == 32 ? le32(b + 44) : 0;
    f->fatlen = (size_t)fsz * bps;
    if (f->fatlen > (128u << 20)) {
        free(f);
        return 0;
    }
    f->fat = malloc(f->fatlen);
    if (!f->fat || !dd_pread(s, (u64)res * bps, f->fat, f->fatlen)) {
        free(f->fat);
        free(f);
        return 0;
    }
    char lab[16];
    memcpy(lab, b + (f->type == 32 ? 71 : 43), 11);
    lab[11] = 0;
    for (int i = 10; i >= 0 && lab[i] == ' '; i--)
        lab[i] = 0;
    char nm[64];
    snprintf(nm, sizeof nm, "FAT%u%s%s", f->type, lab[0] ? " - " : "", lab);
    dd_node *r = dd_add_volume(c, under, nm, &fat_ops, s, f);
    if (!r) return 0;
    r->a = 0; /* root: fixed region (FAT12/16) or root_cluster (FAT32) */
    return 1;
}
