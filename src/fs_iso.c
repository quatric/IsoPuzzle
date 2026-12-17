/* ISO 9660 with Joliet, Rock Ridge long names and El Torito boot images. */
#include "dd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct iso {
    int joliet;
    int nboot;
    struct {
        u64 lba, bytes;
    } boot[16];
};

static i64 iso_read(dd_vol *v, dd_node *n, u64 off, void *buf, size_t len)
{
    return v->src->read(v->src, n->a * 2048 + off, buf, len);
}

/* Rock Ridge NM entries in the system-use area; returns 1 if a name was found. */
static int rr_name(const u8 *r, char *out, size_t cap)
{
    int o = 33 + r[32];
    size_t n = 0;
    int found = 0;
    if (!(r[32] & 1)) o++;
    while (o + 4 <= r[0]) {
        int l = r[o + 2];
        if (l < 4 || o + l > r[0]) break;
        if (r[o] == 'N' && r[o + 1] == 'M' && l > 5) {
            size_t k = l - 5;
            if (n + k < cap) {
                memcpy(out + n, r + o + 5, k);
                n += k;
                found = 1;
            }
        }
        o += l;
    }
    out[n] = 0;
    return found;
}

static int iso_readdir(dd_vol *v, dd_node *d)
{
    struct iso *iso = v->p;
    u32 size = (u32)d->b;
    if (size > (1u << 28)) return -1;
    u8 *buf = malloc(size + 2048);
    if (!buf) return -1;
    for (u32 o = 0; o < size; o += 2048)
        if (!dd_pread(v->src, (d->a + o / 2048) * 2048, buf + o, 2048)) {
            size = o;
            break;
        } /* keep what is readable */
    for (u32 o = 0; o < size;) {
        u8 *r = buf + o;
        if (!r[0]) {
            o = (o | 2047) + 1;
            continue;
        }
        if (o + r[0] > size || r[0] < 34 || 33 + r[32] > r[0]) break;
        if (!(r[32] == 1 && r[33] <= 1)) {
            char nm[1024];
            if (iso->joliet)
                dd_utf16(r + 33, r[32] / 2, 1, nm, sizeof nm);
            else if (!rr_name(r, nm, sizeof nm)) {
                memcpy(nm, r + 33, r[32]);
                nm[r[32]] = 0;
                char *sc = strrchr(nm, ';');
                if (sc) *sc = 0;
                size_t l = strlen(nm);
                if (l > 1 && nm[l - 1] == '.') nm[l - 1] = 0;
            }
            dd_node *k = dd_add(d, nm, (r[25] & 2) != 0, le32(r + 10));
            if (k) {
                k->a = le32(r + 2);
                k->b = le32(r + 10);
            }
        }
        o += r[0];
    }
    free(buf);
    if (d == v->root)
        for (int i = 0; i < iso->nboot; i++) {
            char nm[40];
            snprintf(nm, sizeof nm, "[Boot Image %d].img", i + 1);
            dd_node *k = dd_add(d, nm, 0, iso->boot[i].bytes);
            if (k) {
                k->a = iso->boot[i].lba;
                k->b = iso->boot[i].bytes;
            }
        }
    return 0;
}

static void destroy(dd_vol *v)
{
    free(v->p);
}
static int iso_locate(dd_vol *v, dd_node *n, u64 *off)
{
    (void)v;
    *off = n->a * 2048;
    return 1;
}
static const dd_fsops iso_ops = {iso_readdir, iso_read, destroy, iso_locate};

static void boot_images(dd_src *s, u32 cat, struct iso *iso)
{
    u8 e[2048];
    if (!dd_pread(s, (u64)cat * 2048, e, 2048) || e[0] != 1) return;
    for (int i = 1; i < 64 && iso->nboot < 16; i++) {
        const u8 *x = e + i * 32;
        if (x[0] != 0x88 && x[0] != 0x00) continue;
        u32 lba = le32(x + 8), cnt = le16(x + 6);
        u64 bytes = x[1] == 1 ? 1228800 : x[1] == 2 ? 1474560 : x[1] == 3 ? 2949120 : (u64)(cnt ? cnt : 1) * 512;
        if (!lba || (u64)lba * 2048 >= s->size) continue;
        if ((u64)lba * 2048 + bytes > s->size) bytes = s->size - (u64)lba * 2048;
        iso->boot[iso->nboot].lba = lba;
        iso->boot[iso->nboot].bytes = bytes;
        iso->nboot++;
    }
}

static void label(const u8 *vd, int joliet, char *out)
{
    char t[128];
    if (joliet)
        dd_utf16(vd + 40, 16, 1, t, sizeof t);
    else {
        memcpy(t, vd + 40, 32);
        t[32] = 0;
    }
    for (int i = (int)strlen(t) - 1; i >= 0 && t[i] == ' '; i--)
        t[i] = 0;
    out[0] = 0;
    strcpy(out, t);
}

int fs_iso_probe(dd_ctx *c, dd_src *s, dd_node *under)
{
    u8 vd[2048];
    int n = 0;
    u8 prim[2048];
    int have_prim = 0;
    u32 cat = 0;
    for (u64 lba = 16;
         lba < 16 + 64 && dd_pread(s, lba * 2048, vd, 2048) && !memcmp(vd + 1, "CD001", 5) && vd[0] != 255; lba++) {
        if (vd[0] == 0 && !memcmp(vd + 7, "EL TORITO SPECIFICATION", 23)) cat = le32(vd + 71);
        int jol = vd[0] == 2 && vd[88] == '%' && vd[89] == '/' && (vd[90] == '@' || vd[90] == 'C' || vd[90] == 'E');
        if (vd[0] == 1 && !have_prim) {
            memcpy(prim, vd, 2048);
            have_prim = 1;
        }
        if (jol) {
            struct iso *iso = calloc(1, sizeof *iso);
            iso->joliet = 1;
            char lb[160], nm[200];
            label(vd, 1, lb);
            snprintf(nm, sizeof nm, "Joliet%s%s", lb[0] ? " - " : "", lb);
            dd_node *r = dd_add_volume(c, under, nm, &iso_ops, s, iso);
            if (r) {
                r->a = le32(vd + 158);
                r->b = le32(vd + 166);
                n++;
            }
        }
    }
    if (have_prim) {
        struct iso *iso = calloc(1, sizeof *iso);
        if (cat) boot_images(s, cat, iso);
        char lb[160], nm[200];
        label(prim, 0, lb);
        snprintf(nm, sizeof nm, "ISO 9660%s%s", lb[0] ? " - " : "", lb);
        dd_node *r = dd_add_volume(c, under, nm, &iso_ops, s, iso);
        if (r) {
            r->a = le32(prim + 158);
            r->b = le32(prim + 166);
            n++;
        }
    }
    return n;
}
