/* Disc Tools engine; see dvdtools.h. */
#include "dvdtools.h"
#include "leadin.h"
#include "mds.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

static void say(dt_job *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void say(dt_job *j, const char *fmt, ...)
{
    char t[1400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (j->log) j->log(j->ctx, t);
}
static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return !*a && !*b;
}
static int prefix_ieq(const char *s, const char *p)
{
    for (; *p; s++, p++)
        if (tolower((unsigned char)*s) != tolower((unsigned char)*p)) return 0;
    return 1;
}
static char *strtok_r_(char *s, char **save)
{ /* strtok_r is not in the Win98-era C runtime */
    char *e;
    if (s) *save = s;
    s = *save;
    if (!s) return NULL;
    while (*s == ' ')
        s++;
    if (!*s) {
        *save = NULL;
        return NULL;
    }
    for (e = s; *e && *e != ' '; e++)
        ;
    if (*e) *e++ = 0;
    *save = *e ? e : NULL;
    return s;
}
static dd_node *child_named(dd_node *dir, const char *name)
{
    dd_expand(dir);
    for (dd_node *k = dir->child; k; k = k->next)
        if (ieq(k->name, name)) return k;
    return NULL;
}
/* the first volume of the disc (a DVD usually has a UDF and an ISO 9660 view of the same files) */
static dd_node *first_volume(dd_ctx *c)
{
    for (dd_node *k = c->root.child; k; k = k->next)
        if (k->isdir) return k;
    return NULL;
}
static dd_node *video_ts(dd_ctx *c)
{
    for (dd_node *v = c->root.child; v; v = v->next) {
        dd_node *d = child_named(v, "VIDEO_TS");
        if (d && d->isdir) return d;
    }
    return NULL;
}
static unsigned char *load(dd_node *f, size_t *n)
{
    if (!f || f->isdir || f->size == 0 || f->size > (8u << 20)) return NULL;
    unsigned char *b = malloc((size_t)f->size);
    if (!b) return NULL;
    if (dd_read(f, 0, b, (size_t)f->size) != (i64)f->size) {
        free(b);
        return NULL;
    }
    *n = (size_t)f->size;
    return b;
}

/* ---- DVD-Video IFO parsing ---- */
static int in(size_t n, size_t off, size_t len)
{
    return off <= n && len <= n - off;
}
static int bcd(unsigned char b)
{
    return (b >> 4) * 10 + (b & 15);
}
/* playing time of title ttn in a VTS IFO: its first program chain's time; -1 if the table is not there */
static int vts_secs(const unsigned char *v, size_t n, int ttn)
{
    if (n < 0xD0 || memcmp(v, "DVDVIDEO-VTS", 12)) return -1;
    size_t ptt = (size_t)be32(v + 0xC8) * 2048, pgcit = (size_t)be32(v + 0xCC) * 2048;
    if (!ptt || !pgcit || !in(n, ptt, 8) || !in(n, pgcit, 8)) return -1;
    int nt = be16(v + ptt);
    if (ttn < 1 || ttn > nt || !in(n, ptt + 8 + 4 * (size_t)(ttn - 1), 4)) return -1;
    size_t e = ptt + be32(v + ptt + 8 + 4 * (size_t)(ttn - 1));
    if (!in(n, e, 4)) return -1;
    int pgcn = be16(v + e), np = be16(v + pgcit);
    if (pgcn < 1 || pgcn > np || !in(n, pgcit + 8 + 8 * (size_t)(pgcn - 1), 8)) return -1;
    size_t pgc = pgcit + be32(v + pgcit + 8 + 8 * (size_t)(pgcn - 1) + 4);
    if (!in(n, pgc, 12)) return -1;
    return bcd(v[pgc + 4]) * 3600 + bcd(v[pgc + 5]) * 60 + bcd(v[pgc + 6]);
}
int dt_parse_titles(const unsigned char *vmg, size_t n, const unsigned char *(*vts)(void *, int, size_t *), void *ud,
                    dt_title *out, int max)
{
    if (n < 0xC8 || memcmp(vmg, "DVDVIDEO-VMG", 12)) return -1;
    size_t t = (size_t)be32(vmg + 0xC4) * 2048;
    if (!t || !in(n, t, 8)) return -1;
    int cnt = be16(vmg + t), k = 0;
    for (int i = 0; i < cnt && k < max; i++) {
        size_t e = t + 8 + 12 * (size_t)i;
        if (!in(n, e, 12)) break;
        dt_title *o = &out[k++];
        o->angles = vmg[e + 1];
        o->chapters = be16(vmg + e + 2);
        o->vts = vmg[e + 6];
        o->ttn = vmg[e + 7];
        o->secs = -1;
        size_t vn = 0;
        const unsigned char *v = vts ? vts(ud, o->vts, &vn) : NULL;
        if (v) o->secs = vts_secs(v, vn, o->ttn);
    }
    return k;
}
struct vtsctx {
    dd_node *dir;
    unsigned char *buf;
    int cached;
    size_t n;
};
static const unsigned char *vts_loader(void *ud, int nr, size_t *n)
{
    struct vtsctx *c = ud;
    char name[32];
    if (c->cached != nr) {
        free(c->buf);
        c->buf = NULL;
        c->cached = nr;
        c->n = 0;
        snprintf(name, sizeof name, "VTS_%02d_0.IFO", nr);
        c->buf = load(child_named(c->dir, name), &c->n);
    }
    *n = c->n;
    return c->buf;
}
static u64 vts_vob_bytes(dd_node *dir, int vts)
{
    char pre[16];
    u64 t = 0;
    snprintf(pre, sizeof pre, "VTS_%02d_", vts);
    dd_expand(dir);
    for (dd_node *k = dir->child; k; k = k->next) {
        size_t l = strlen(k->name);
        if (!k->isdir && prefix_ieq(k->name, pre) && l > 4 && ieq(k->name + l - 4, ".VOB") && k->name[7] != '0')
            t += k->size;
    }
    return t;
}

/* ---- CSS: libdvdcss, loaded at run time. It is not part of IsoPuzzle (as in VLC and HandBrake); when it is
 * installed, scrambled VOB files are read through it and come out descrambled. ---- */
#ifdef _WIN32
#define DL_OPEN(n)   LoadLibraryA(n)
#define DL_SYM(h, n) ((void *)GetProcAddress((HMODULE)(h), n))
#define DL_CLOSE(h)  FreeLibrary((HMODULE)(h))
#else
#include <dlfcn.h>
#define DL_OPEN(n)   dlopen(n, RTLD_NOW)
#define DL_SYM(h, n) dlsym(h, n)
#define DL_CLOSE(h)  dlclose(h)
#endif
enum { CSS_READ_DECRYPT = 1, CSS_SEEK_KEY = 2 };
static struct {
    void *lib;
    void *(*open)(const char *);
    int (*close)(void *);
    int (*seek)(void *, int, int);
    int (*read)(void *, void *, int, int);
    const char *(*error)(void *);
    void *h;
    dd_node *cur;
} css;
static int css_load(void)
{
    static const char *const names[] = {
#if defined(_WIN32)
        "libdvdcss-2.dll", "libdvdcss.dll",
#elif defined(__APPLE__)
        "libdvdcss.2.dylib",
        "/opt/homebrew/lib/libdvdcss.2.dylib",
        "/usr/local/lib/libdvdcss.2.dylib",
        "/opt/local/lib/libdvdcss.2.dylib",
        "libdvdcss.dylib",
#else
        "libdvdcss.so.2", "libdvdcss.so",
#endif
        NULL};
    if (css.lib) return 1;
    for (int i = 0; names[i] && !css.lib; i++)
        css.lib = DL_OPEN(names[i]);
    if (!css.lib) return 0;
    *(void **)&css.open = DL_SYM(css.lib, "dvdcss_open");
    *(void **)&css.close = DL_SYM(css.lib, "dvdcss_close");
    *(void **)&css.seek = DL_SYM(css.lib, "dvdcss_seek");
    *(void **)&css.read = DL_SYM(css.lib, "dvdcss_read");
    *(void **)&css.error = DL_SYM(css.lib, "dvdcss_error");
    if (!css.open || !css.close || !css.seek || !css.read) {
        DL_CLOSE(css.lib);
        css.lib = NULL;
        return 0;
    }
    return 1;
}
static int is_vob(dd_node *n)
{
    size_t l = strlen(n->name);
    return !n->isdir && l > 4 && ieq(n->name + l - 4, ".VOB");
}
static i64 css_read(dd_node *n, u64 off, void *buf, size_t len)
{
    u64 abs;
    if (!css.h || !is_vob(n) || off % 2048 || len < 2048 || !dd_locate(n, &abs) || abs % 2048) return -2;
    if (css.cur != n) { /* a new file: get its title key before reading it */
        if (css.seek(css.h, (int)(abs / 2048), CSS_SEEK_KEY) < 0) return -2;
        css.cur = n;
    }
    if (css.seek(css.h, (int)((abs + off) / 2048), 0) < 0) return -2;
    int g = css.read(css.h, buf, (int)(len / 2048), CSS_READ_DECRYPT);
    return g < 0 ? -1 : (i64)g * 2048;
}
static void css_begin(dt_job *j)
{
    if (!j->decrypt) return;
    if (!css_load()) {
        say(j,
            "libdvdcss was not found: files are copied as stored, so an encrypted DVD stays encrypted. Install it (macOS: brew install libdvdcss; Linux: your libdvdcss2 package; Windows: put libdvdcss-2.dll next to IsoPuzzle.exe).");
        return;
    }
    css.h = css.open(j->src);
    if (!css.h) {
        say(j, "libdvdcss cannot open %s; files are copied as stored.", j->src);
        return;
    }
    css.cur = NULL;
    say(j, "Descrambling VOB files with libdvdcss.");
}

/* ---- protection by bad sectors (Sony ARccOS, Disney X-Project): the disc has unreadable or booby-trapped sectors
 * inside the VOB files that no navigation data points at, so a player never plays them but a drive that is asked
 * to read them stalls or fails. The IFO's cell address table lists the sectors that are used: with Skip on,
 * anything outside those cells is not read, and is written as zeros so every sector keeps its address. ---- */
struct cells {
    dd_node *n;
    int cnt;
    u32 (*r)[2];
    u32 *dead;
    int fails;
}; /* dead[i]: from this sector on, cell i is given up */ /* cnt 0: no table, read everything; r: used ranges, in
                                                             sectors of the file */
static struct cells ccache[64];
static int ncc, skip_on;
static u64 skipped;
static int dead_cells;
static void cells_free(void)
{
    for (int i = 0; i < ncc; i++) {
        free(ccache[i].r);
        free(ccache[i].dead);
    }
    ncc = 0;
}
static struct cells *cells_for(dd_node *n)
{
    char ifo[24];
    int vts = 0, k = -1;
    size_t adt_off, len = 0;
    u64 set_off = 0;
    for (int i = 0; i < ncc; i++)
        if (ccache[i].n == n) return &ccache[i];
    if (ncc == 64) cells_free();
    struct cells *c = &ccache[ncc++];
    c->n = n;
    c->cnt = 0;
    c->r = NULL;
    c->dead = NULL;
    c->fails = 0;
    dd_node *dir = n->parent;
    if (!dir) return c;
    if (ieq(n->name, "VIDEO_TS.VOB")) {
        snprintf(ifo, sizeof ifo, "VIDEO_TS.IFO");
        adt_off = 0xD8;
    } else {
        char up[64];
        size_t i = 0;
        for (; n->name[i] && i < sizeof up - 1; i++)
            up[i] = (char)toupper((unsigned char)n->name[i]);
        up[i] = 0;
        if (sscanf(up, "VTS_%d_%d.VOB", &vts, &k) != 2 || vts < 1 || k < 0) return c;
        snprintf(ifo, sizeof ifo, "VTS_%02d_0.IFO", vts);
        adt_off = k == 0 ? 0xD8 : 0xE0; /* menu cells, or title cells */
        for (int q = 1; q < k; q++) {
            char nm[32];
            snprintf(nm, sizeof nm, "VTS_%02d_%d.VOB", vts, q);
            dd_node *f = child_named(dir, nm);
            if (f) set_off += f->size;
        }
    }
    unsigned char *b = load(child_named(dir, ifo), &len);
    if (!b) return c;
    if (len > adt_off + 4) {
        size_t p = (size_t)be32(b + adt_off) * 2048;
        if (p && in(len, p, 8)) {
            u32 lastb = be32(b + p + 4);
            size_t cnt = lastb >= 7 ? (lastb + 1 - 7) / 12 : 0;
            if (cnt && in(len, p + 8, cnt * 12)) {
                u32 fs0 = (u32)(set_off / 2048), fs1 = fs0 + (u32)(n->size / 2048);
                c->r = malloc(cnt * sizeof *c->r);
                for (size_t i = 0; c->r && i < cnt; i++) {
                    u32 a = be32(b + p + 8 + 12 * i + 4), z = be32(b + p + 8 + 12 * i + 8);
                    if (a < fs0) a = fs0;
                    if (z >= fs1) z = fs1 - 1;
                    if (a <= z && z < fs1) {
                        c->r[c->cnt][0] = a - fs0;
                        c->r[c->cnt][1] = z - fs0;
                        c->cnt++;
                    }
                }
                if (!c->cnt) {
                    free(c->r);
                    c->r = NULL;
                } else {
                    c->dead = malloc(c->cnt * sizeof *c->dead);
                    for (int i = 0; c->dead && i < c->cnt; i++)
                        c->dead[i] = 0xFFFFFFFFu;
                }
            }
        }
    }
    free(b);
    return c;
}
/* the cell holding a sector, or -1 */
static int cell_of(const struct cells *c, u64 sec)
{
    for (int i = 0; i < c->cnt; i++)
        if (sec >= c->r[i][0] && sec <= c->r[i][1]) return i;
    return -1;
}
static int used(const struct cells *c, u64 sec)
{
    int k = cell_of(c, sec);
    return k >= 0 && (!c->dead || sec < c->dead[k]);
}
/* ---- IFO stream processing (DVD Decrypter's settings): region code and user-operation prohibitions ---- */
static int opt_rce, opt_uop;
static void zap_pgc(unsigned char *b, size_t n, size_t pgc)
{
    if (in(n, pgc, 12)) memset(b + pgc + 8, 0, 4);
} /* PGC offset 8: prohibited user ops */
static void zap_pgcit(unsigned char *b, size_t n, size_t t)
{ /* a table of PGCs: u16 count, 8-byte entries, offsets relative to the table */
    if (!t || !in(n, t, 8)) return;
    int cnt = be16(b + t);
    for (int i = 0; i < cnt; i++) {
        size_t e = t + 8 + 8 * (size_t)i;
        if (!in(n, e, 8)) break;
        zap_pgc(b, n, t + be32(b + e + 4));
    }
}
static void zap_ut(unsigned char *b, size_t n, size_t t)
{ /* menu PGCI_UT: language units, each a PGCIT */
    if (!t || !in(n, t, 8)) return;
    int cnt = be16(b + t);
    for (int i = 0; i < cnt; i++) {
        size_t e = t + 8 + 8 * (size_t)i;
        if (!in(n, e, 8)) break;
        zap_pgcit(b, n, t + be32(b + e + 4));
    }
}
static void ifo_patch(unsigned char *b, size_t n)
{
    if (n >= 0xD0 && !memcmp(b, "DVDVIDEO-VMG", 12)) {
        if (opt_rce) b[0x23] = 0; /* VMG category, byte 1: prohibited regions */
        if (opt_uop) {
            size_t fp = be32(b + 0x84), tt = (size_t)be32(b + 0xC4) * 2048;
            if (fp) zap_pgc(b, n, fp);
            zap_ut(b, n, (size_t)be32(b + 0xC8) * 2048);
            if (tt && in(n, tt, 8)) {
                int cnt = be16(b + tt);
                for (int i = 0; i < cnt && in(n, tt + 8 + 12 * (size_t)i, 12); i++)
                    b[tt + 8 + 12 * (size_t)i] &= (unsigned char)~3;
            } /* title type: UOP 0 and 1 */
        }
    } else if (n >= 0xD4 && !memcmp(b, "DVDVIDEO-VTS", 12) && opt_uop) {
        zap_ut(b, n, (size_t)be32(b + 0xD0) * 2048);
        zap_pgcit(b, n, (size_t)be32(b + 0xCC) * 2048);
    }
}
/* navigation packs: a pack header, then the PCI packet (private stream 2, substream 0) whose vobu_uop_ctl is at sector
 * offset 0x35 */
static void nav_strip(unsigned char *p, size_t bytes)
{
    for (size_t o = 0; o + 2048 <= bytes; o += 2048) {
        unsigned char *s = p + o;
        if (s[0] == 0 && s[1] == 0 && s[2] == 1 && s[3] == 0xBA && s[0x26] == 0 && s[0x27] == 0 && s[0x28] == 1 &&
            s[0x29] == 0xBF && s[0x2C] == 0)
            memset(s + 0x35, 0, 4);
    }
}
static int is_ifo(dd_node *n)
{
    size_t l = strlen(n->name);
    return !n->isdir && l > 4 && (ieq(n->name + l - 4, ".IFO") || ieq(n->name + l - 4, ".BUP"));
}
static struct {
    dd_node *n;
    unsigned char *b;
    size_t len;
} ifoc;
static i64 ifo_serve(dd_node *n, u64 off, void *buf, size_t len)
{
    if (ifoc.n != n) {
        free(ifoc.b);
        ifoc.b = NULL;
        ifoc.n = n;
        ifoc.len = 0;
        ifoc.b = load(n, &ifoc.len);
        if (ifoc.b) ifo_patch(ifoc.b, ifoc.len);
    }
    if (!ifoc.b) return -2;
    if (off >= ifoc.len) return 0;
    size_t m = ifoc.len - (size_t)off < len ? ifoc.len - (size_t)off : len;
    memcpy(buf, ifoc.b + off, m);
    return (i64)m;
}
static i64 vob_read(dd_node *n, u64 off, void *buf, size_t len)
{
    if (!is_vob(n)) return -2;
    struct cells *c = skip_on ? cells_for(n) : NULL;
    if (!c || c->cnt <= 0 || off % 2048 || len % 2048) return css_read(n, off, buf, len);
    size_t ns = len / 2048, i = 0;
    u64 s0 = off / 2048;
    while (i < ns) {
        int al = used(c, s0 + i);
        size_t j = i + 1;
        i64 r;
        while (j < ns && used(c, s0 + j) == al)
            j++;
        if (!al) {
            memset((unsigned char *)buf + i * 2048, 0, (j - i) * 2048);
            skipped += j - i;
        } else {
            r = css_read(n, off + i * 2048, (unsigned char *)buf + i * 2048, (j - i) * 2048);
            if (r == -2) r = dd_read(n, off + i * 2048, (unsigned char *)buf + i * 2048, (j - i) * 2048);
            if (r == (i64)((j - i) * 2048))
                c->fails = 0;
            else {
                /* A cell the navigation commands skip is full of sectors the drive cannot read (X-Project). One
                 * sector at a time (the caller retries that way), 16 failures in a row give up the rest of the cell. */
                int k = cell_of(c, s0 + i);
                if (j - i == 1 && k >= 0 && c->dead && ++c->fails >= 16) {
                    c->dead[k] = (u32)(s0 + i + 1);
                    c->fails = 0;
                    dead_cells++;
                }
                return r < 0 ? -1 : (i64)(i * 2048) + r;
            }
        }
        i = j;
    }
    return (i64)len;
}
static i64 vob_hook(dd_node *n, u64 off, void *buf, size_t len)
{
    if ((opt_rce || opt_uop) && is_ifo(n)) return ifo_serve(n, off, buf, len);
    i64 r = vob_read(n, off, buf, len);
    if (r == -2 && opt_uop && is_vob(n)) r = dd_read(n, off, buf, len);
    if (r > 0 && opt_uop && is_vob(n)) nav_strip(buf, (size_t)r);
    return r;
}
static void hooks_begin(dt_job *j)
{
    css.h = NULL;
    skip_on = j->skipbad;
    skipped = 0;
    dead_cells = 0;
    opt_rce = (j->op == DT_RIP || j->op == DT_COPY) ? j->rce : 0;
    opt_uop = (j->op == DT_RIP || j->op == DT_COPY) ? j->uop : 0;
    free(ifoc.b);
    ifoc.b = NULL;
    ifoc.n = NULL;
    css_begin(j);
    if (opt_rce) say(j, "Removing the region code from VIDEO_TS.IFO.");
    if (opt_uop) say(j, "Removing user-operation prohibitions (program chains, titles, navigation packs).");
    if (css.h || skip_on || opt_rce || opt_uop) dd_read_hook = vob_hook;
}
static void hooks_end(dt_job *j)
{
    dd_read_hook = NULL;
    opt_rce = opt_uop = 0;
    free(ifoc.b);
    ifoc.b = NULL;
    ifoc.n = NULL;
    if (css.h) {
        css.close(css.h);
        css.h = NULL;
    }
    cells_free();
    if (skip_on && dead_cells)
        say(j,
            "Gave up on the rest of %d cell(s) after repeated read errors (a cell full of bad sectors, as X-Project discs have): zeros in the copy.",
            dead_cells);
    if (skip_on && skipped)
        say(j,
            "Left out %llu sector(s) that no cell of the IFO uses (unused space or a bad-sector protection such as ARccOS or X-Project); they are zeros in the copy.",
            (unsigned long long)skipped);
}
/* any sector of the first VOB whose PES header carries the scrambling-control bits */
static int vob_scrambled(dd_ctx *c)
{
    dd_node *dir = video_ts(c);
    if (!dir) return 0;
    dd_expand(dir);
    for (dd_node *k = dir->child; k; k = k->next) {
        if (!is_vob(k) || k->size < 2048) continue;
        static unsigned char b[2048];
        for (u64 s = 0; s < 256 && (s + 1) * 2048 <= k->size; s++) {
            if (dd_read(k, s * 2048, b, 2048) != 2048) break;
            if (!b[0] && !b[1] && b[2] == 1 && b[3] == 0xBA && (b[0x14] & 0x30)) return 1;
        }
        if (strstr(k->name, "_1.VOB") || strstr(k->name, "_1.vob")) return 0; /* the main VOB of a set had none */
    }
    return 0;
}

/* ---- progress for the copy jobs: dd_extract restarts at zero for each file, the job's bar does not ---- */
struct pg {
    dt_job *j;
    u64 base, total;
};
static int pg_cb(void *ud, u64 done, u64 total, const char *what)
{
    struct pg *p = ud;
    (void)total;
    p->j->done = p->base + done;
    p->j->total = p->total;
    snprintf(p->j->what, sizeof p->j->what, "%s", what ? what : "");
    return p->j->cancel;
}
static u64 node_bytes(dd_node *n)
{
    if (!n->isdir) return n->size;
    dd_expand(n);
    u64 t = 0;
    for (dd_node *k = n->child; k; k = k->next)
        t += node_bytes(k);
    return t;
}
static int copy_nodes(dt_job *j, dd_node **nodes, int cnt, const char *dir)
{
    struct pg p = {j, 0, 0};
    int bad = 0;
    for (int i = 0; i < cnt; i++)
        p.total += node_bytes(nodes[i]);
    dd_split_limit = j->split ? 4294967296ULL - 2048 : 0;
    hooks_begin(j);
    for (int i = 0; i < cnt; i++) {
        int r = dd_extract(nodes[i], dir, pg_cb, &p);
        if (r < 0) {
            dd_split_limit = 0;
            hooks_end(j);
            return -1;
        }
        bad += r;
        p.base += node_bytes(nodes[i]);
    }
    dd_split_limit = 0;
    hooks_end(j);
    return bad;
}

/* ---- the jobs ---- */
static dd_ctx *open_src(dt_job *j)
{
    char err[256];
    dd_ctx *c;
    if (!j->src[0]) {
        say(j, "Choose a source: a drive, a device or an image file.");
        return NULL;
    }
    c = dd_open(j->src, err, sizeof err);
    if (!c) say(j, "Cannot open %s: %s", j->src, err);
    return c;
}
static void leadin_say(void *ctx, const char *line)
{
    say((dt_job *)ctx, "%s", line);
}
static void do_info(dt_job *j)
{
    dd_ctx *c = open_src(j);
    char h[32];
    if (!c) {
        j->result = -1;
        return;
    }
    u64 size = c->top ? c->top->size : 0;
    const char *media = !size                    ? "unknown"
                        : size <= 900000000ULL   ? "CD"
                        : size <= 4700000000ULL  ? "DVD, single layer (DVD-5 size)"
                        : size <= 8540000000ULL  ? "DVD, dual layer (DVD-9 size)"
                        : size <= 25025314816ULL ? "larger than a DVD (BD-25 size)"
                                                 : "larger than a DVD";
    say(j, "Source:   %s", j->src);
    say(j, "Size:     %s (%llu sectors of 2048 bytes)", size ? dd_human(size, h) : "unknown",
        (unsigned long long)(size / 2048));
    say(j, "Media:    %s", media);
    say(j, "Layout:   %s", c->info);
    for (dd_node *v = c->root.child; v; v = v->next)
        say(j, "Volume:   %s", v->name);
    dd_node *vol = first_volume(c);
    if (vol) {
        const char *kind = NULL;
        if (video_ts(c))
            kind = "DVD-Video (VIDEO_TS)";
        else if (child_named(vol, "BDMV"))
            kind = "Blu-ray video (BDMV)";
        else if (child_named(vol, "MPEGAV"))
            kind = "Video CD / Super Video CD (MPEGAV)";
        else if (child_named(vol, "AUDIO_TS"))
            kind = "DVD-Audio (AUDIO_TS)";
        say(j, "Content:  %s", kind ? kind : "data disc");
        if (kind && video_ts(c)) {
            int sc = vob_scrambled(c);
            say(j, "Protection: %s%s", sc ? "CSS-scrambled" : "none found",
                sc ? (css_load() ? " (libdvdcss is installed)" : " (libdvdcss is not installed)") : "");
        }
    }
    (void)leadin_info(j->src, size, leadin_say,
                      j); /* drives only: the CD table of contents or the DVD physical format */
    dd_close(c);
}
static int main_title(const dt_title *t, int cnt)
{ /* 1-based: the longest, the first of equals */
    int best = 0, bs = -1;
    for (int i = 0; i < cnt; i++)
        if (t[i].secs > bs) {
            bs = t[i].secs;
            best = i + 1;
        }
    return best;
}
static void do_titles(dt_job *j)
{
    dd_ctx *c = open_src(j);
    dt_title t[100];
    struct vtsctx v = {NULL, NULL, -1, 0};
    if (!c) {
        j->result = -1;
        return;
    }
    dd_node *dir = video_ts(c);
    size_t n = 0;
    unsigned char *vmg = dir ? load(child_named(dir, "VIDEO_TS.IFO"), &n) : NULL;
    if (!vmg) {
        say(j, "No DVD-Video structure (VIDEO_TS/VIDEO_TS.IFO) on this disc.");
        j->result = -1;
        dd_close(c);
        return;
    }
    v.dir = dir;
    int cnt = dt_parse_titles(vmg, n, vts_loader, &v, t, 100);
    if (cnt < 0) {
        say(j, "VIDEO_TS.IFO is damaged or not a DVD-Video table.");
        j->result = -1;
    } else {
        say(j, "%d title%s:", cnt, cnt == 1 ? "" : "s");
        for (int i = 0; i < cnt; i++) {
            char len[16] = "--:--:--", sz[32];
            if (t[i].secs >= 0)
                snprintf(len, sizeof len, "%02d:%02d:%02d", t[i].secs / 3600, t[i].secs / 60 % 60, t[i].secs % 60);
            say(j, "  Title %2d  set %02d  %3d chapter%s  %d angle%s  %s  %s%s", i + 1, t[i].vts, t[i].chapters,
                t[i].chapters == 1 ? " " : "s", t[i].angles, t[i].angles == 1 ? " " : "s", len,
                dd_human(vts_vob_bytes(dir, t[i].vts), sz), i + 1 == main_title(t, cnt) ? "  <- longest" : "");
        }
        if (cnt >= 30)
            say(j,
                "%d titles is far more than a normal disc has: the extra ones are probably decoys (Disney X-Project lists about 99). Rip Title with title 0 picks the longest, %d.",
                cnt, main_title(t, cnt));
        say(j, "Rip Title copies a title's whole set (the IFO, BUP and VOB files) with the menus' VIDEO_TS files.");
    }
    free(vmg);
    free(v.buf);
    dd_close(c);
}
static void do_rip(dt_job *j)
{
    dd_ctx *c = open_src(j);
    dt_title t[100];
    if (!c) {
        j->result = -1;
        return;
    }
    dd_node *dir = video_ts(c);
    size_t n = 0;
    unsigned char *vmg = dir ? load(child_named(dir, "VIDEO_TS.IFO"), &n) : NULL;
    if (!vmg) {
        say(j, "No DVD-Video structure on this disc.");
        j->result = -1;
        dd_close(c);
        return;
    }
    int cnt = dt_parse_titles(vmg, n, NULL, NULL, t, 100);
    if (j->title == 0 && cnt > 0) {
        j->title = main_title(t, cnt);
        say(j, "Title 0: using the longest title, %d.", j->title);
    }
    if (j->title < 1 || j->title > cnt) {
        say(j, "Title %d does not exist (the disc has %d). Use List Titles.", j->title, cnt);
        j->result = -1;
    } else if (!j->dir[0]) {
        say(j, "Choose an output folder.");
        j->result = -1;
    } else {
        char out[1100], pre[16];
        dd_node *list[400];
        int k = 0;
        int vts = t[j->title - 1].vts;
        snprintf(out, sizeof out, "%s/VIDEO_TS", j->dir);
        snprintf(pre, sizeof pre, "VTS_%02d_", vts);
        dd_expand(dir);
        for (dd_node *f = dir->child; f && k < 400; f = f->next)
            if (!f->isdir && (prefix_ieq(f->name, "VIDEO_TS.") || prefix_ieq(f->name, pre))) list[k++] = f;
        say(j, "Copying title %d (set %02d, %d files) to %s", j->title, vts, k, out);
        int r = copy_nodes(j, list, k, out);
        j->result = r;
        say(j,
            r < 0   ? "Cancelled or failed."
            : r > 0 ? "Done; %d file(s) had unreadable parts, zero-filled."
                    : "Done.",
            r);
    }
    free(vmg);
    dd_close(c);
}
static void do_copy(dt_job *j)
{
    dd_ctx *c = open_src(j);
    if (!c) {
        j->result = -1;
        return;
    }
    dd_node *vol = first_volume(c);
    if (!vol || !j->dir[0]) {
        say(j, !vol ? "No readable file system on this disc." : "Choose an output folder.");
        j->result = -1;
        dd_close(c);
        return;
    }
    dd_expand(vol);
    dd_node *list[4096];
    int k = 0;
    for (dd_node *f = vol->child; f && k < 4096; f = f->next)
        list[k++] = f;
    say(j, "Copying %s to %s%s", vol->name, j->dir, j->split ? " (splitting files over 4 GB)" : "");
    int r = copy_nodes(j, list, k, j->dir);
    j->result = r;
    say(j, r < 0 ? "Cancelled or failed." : r > 0 ? "Done; %d file(s) had unreadable parts, zero-filled." : "Done.", r);
    dd_close(c);
}

static unsigned crc_table[256];
static unsigned crc32_update(unsigned crc, const unsigned char *p, size_t n)
{
    if (!crc_table[1])
        for (unsigned i = 0; i < 256; i++) {
            unsigned c = i;
            for (int k = 0; k < 8; k++)
                c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    crc = ~crc;
    while (n--)
        crc = crc_table[(crc ^ *p++) & 255] ^ (crc >> 8);
    return ~crc;
}
static void do_verify(dt_job *j)
{
    dd_ctx *c = open_src(j);
    FILE *img = NULL;
    if (!c) {
        j->result = -1;
        return;
    }
    dd_src *s = c->top;
    if (!s || !s->size) {
        say(j, "The size of this source is unknown, so it cannot be verified.");
        j->result = -1;
        dd_close(c);
        return;
    }
    if (j->image[0] && !(img = fopen(j->image, "rb"))) {
        say(j, "Cannot open the image %s", j->image);
        j->result = -1;
        dd_close(c);
        return;
    }
    enum { N = 64 };
    static unsigned char buf[N * 2048], cmp[N * 2048];
    u64 sectors = s->size / 2048, bad = 0, diff = 0, pos = 0;
    unsigned crc = 0;
    j->total = s->size;
    j->done = 0;
    snprintf(j->what, sizeof j->what, "Verifying");
    while (pos < s->size && !j->cancel) {
        size_t want = s->size - pos < sizeof buf ? (size_t)(s->size - pos) : sizeof buf;
        if (!dd_pread(s, pos, buf, want)) { /* find the sectors that cannot be read, zero-fill them */
            for (size_t p = 0; p < want; p += 2048) {
                size_t w = want - p < 2048 ? want - p : 2048;
                if (!dd_pread(s, pos + p, buf + p, w)) {
                    memset(buf + p, 0, w);
                    bad++;
                }
            }
        }
        crc = crc32_update(crc, buf, want);
        if (img) {
            size_t g = fread(cmp, 1, want, img);
            if (g != want) {
                diff += (want - g + 2047) / 2048;
                memset(cmp + g, 0, want - g);
            }
            for (size_t p = 0; p < g; p += 2048) {
                size_t w = g - p < 2048 ? g - p : 2048;
                if (memcmp(buf + p, cmp + p, w)) diff++;
            }
        }
        pos += want;
        j->done = pos;
    }
    if (j->cancel) {
        say(j, "Cancelled.");
        j->result = -1;
    } else {
        say(j, "Read %llu sectors: %llu unreadable.", (unsigned long long)sectors, (unsigned long long)bad);
        say(j, "CRC-32 of the data: %08X", crc);
        if (img) {
            long extra = 0;
            if (fgetc(img) != EOF) extra = 1;
            say(j, "Compared with %s: %llu sector(s) differ%s.", j->image, (unsigned long long)diff,
                extra ? ", and the image is longer than the disc" : "");
            j->result = diff || extra ? 1 : bad ? 1 : 0;
        } else
            j->result = bad ? 1 : 0;
        say(j, j->result ? (bad ? "Verify found problems." : "The image does not match.") : "Verify passed.");
    }
    if (img) fclose(img);
    dd_close(c);
}

/* ---- settings: DVD Decrypter's options as a space separated line (defaults: mds retries=3 copies=1) ---- */
static void parse_opts(dt_job *j)
{
    char t[256], *p, *save = NULL;
    j->mds = 1;
    j->retries = 3;
    j->verify = 0;
    j->rce = j->uop = 0;
    j->copies = 1;
    j->simulate = 0;
    j->speed = 0;
    j->eject = j->beep = 0;
    snprintf(t, sizeof t, "%s", j->opts);
    for (p = t; *p; p++)
        if (*p == ',' || *p == ';' || *p == '\t') *p = ' ';
    for (p = strtok_r_(t, &save); p; p = strtok_r_(NULL, &save)) {
        if (ieq(p, "mds"))
            j->mds = 1;
        else if (ieq(p, "nomds"))
            j->mds = 0;
        else if (prefix_ieq(p, "retries=")) {
            j->retries = atoi(p + 8);
            if (j->retries < 0) j->retries = 0;
            if (j->retries > 20) j->retries = 20;
        } else if (ieq(p, "verify"))
            j->verify = 1;
        else if (ieq(p, "rce"))
            j->rce = 1;
        else if (ieq(p, "uop"))
            j->uop = 1;
        else if (prefix_ieq(p, "copies=")) {
            j->copies = atoi(p + 7);
            if (j->copies < 1) j->copies = 1;
            if (j->copies > 99) j->copies = 99;
        } else if (ieq(p, "simulate"))
            j->simulate = 1;
        else if (prefix_ieq(p, "speed=")) {
            j->speed = atoi(p + 6);
            if (j->speed < 0) j->speed = 0;
            if (j->speed > 100) j->speed = 100;
        } else if (ieq(p, "eject"))
            j->eject = 1;
        else if (ieq(p, "beep"))
            j->beep = 1;
        else
            say(j,
                "Unknown option \"%s\" ignored (mds nomds retries=N verify rce uop copies=N simulate speed=N eject beep).",
                p);
    }
}

/* ---- Read: the whole disc to an .iso (and its .mds), sector by sector ---- */
static unsigned crc32_update(unsigned crc, const unsigned char *p, size_t n);
struct ext {
    u64 start, end;
    dd_node *n;
};
static int ext_cmp(const void *a, const void *b)
{
    u64 x = ((const struct ext *)a)->start, y = ((const struct ext *)b)->start;
    return x < y ? -1 : x > y;
}
static int collect_vobs(dd_ctx *c, struct ext *e, int max)
{
    dd_node *dir = video_ts(c);
    int k = 0;
    u64 abs;
    if (!dir) return 0;
    dd_expand(dir);
    for (dd_node *f = dir->child; f && k < max; f = f->next)
        if (is_vob(f) && f->size >= 2048 && dd_locate(f, &abs) && abs % 2048 == 0) {
            e[k].start = abs;
            e[k].end = abs + (f->size & ~2047ULL);
            e[k].n = f;
            k++;
        }
    qsort(e, (size_t)k, sizeof *e, ext_cmp);
    return k;
}
static void part_name(char *out, size_t cap, const char *base, int part, int split)
{
    if (split)
        snprintf(out, cap, "%s.%03d", base, part + 1);
    else
        snprintf(out, cap, "%s", base);
}
static void do_read(dt_job *j)
{
    dd_ctx *c = open_src(j);
    struct ext ex[256];
    int nex, ei = 0, part = 0;
    char out[1100], pn[1200];
    FILE *o = NULL;
    enum { N = 64 };
    static unsigned char buf[N * 2048];
    u64 pos, size, bad = 0, written_part = 0, limit = j->split ? 4294967296ULL - 2048 : 0;
    unsigned crc = 0;
    if (!c) {
        j->result = -1;
        return;
    }
    if (!c->top || !c->top->size) {
        say(j, "The size of this source is unknown, so it cannot be read to an image.");
        j->result = -1;
        dd_close(c);
        return;
    }
    size = c->top->size & ~2047ULL;
    if (j->image[0])
        snprintf(out, sizeof out, "%s", j->image);
    else {
        dd_node *vol = first_volume(c);
        char lab[128];
        size_t k = 0;
        for (const char *s = vol ? vol->name : "disc"; *s && k < sizeof lab - 5; s++)
            lab[k++] = (isalnum((unsigned char)*s) || *s == '-' || *s == '_') ? *s : '_';
        lab[k] = 0;
        if (!k) strcpy(lab, "disc");
        if (!j->dir[0]) {
            say(j, "Choose an output folder or an image file name.");
            j->result = -1;
            dd_close(c);
            return;
        }
        snprintf(out, sizeof out, "%s/%s.iso", j->dir, lab);
    }
    hooks_begin(j);
    nex = (css.h || skip_on) ? collect_vobs(c, ex, 256) : 0;
    say(j, "Reading %llu sectors to %s%s", (unsigned long long)(size / 2048), out,
        j->split ? " (split into parts)" : "");
    part_name(pn, sizeof pn, out, 0, j->split);
    o = fopen(pn, "wb");
    if (!o) {
        say(j, "Cannot create %s", pn);
        j->result = -1;
        hooks_end(j);
        dd_close(c);
        return;
    }
    j->total = size;
    snprintf(j->what, sizeof j->what, "Reading");
    for (pos = 0; pos < size && !j->cancel;) {
        u64 want = size - pos < sizeof buf ? size - pos : sizeof buf;
        dd_node *vn = NULL;
        u64 vabs = 0;
        while (ei < nex && ex[ei].end <= pos)
            ei++;
        if (ei < nex) {
            if (pos >= ex[ei].start) {
                vn = ex[ei].n;
                vabs = ex[ei].start;
                if (ex[ei].end - pos < want) want = ex[ei].end - pos;
            } else if (ex[ei].start - pos < want)
                want = ex[ei].start - pos;
        }
        if (limit && limit - written_part < want) want = limit - written_part;
        want &= ~2047ULL;
        if (!want) want = 2048;
        int ok;
        if (vn) {
            i64 g = vob_hook(vn, pos - vabs, buf, (size_t)want);
            if (g == -2) g = dd_read(vn, pos - vabs, buf, (size_t)want);
            ok = g == (i64)want;
        } else
            ok = dd_pread(c->top, pos, buf, (size_t)want);
        if (!ok) { /* one sector at a time, with retries; what stays unreadable becomes zeros */
            for (u64 p = 0; p < want; p += 2048) {
                int got = 0;
                for (int t = 0; t <= j->retries && !got && !j->cancel; t++) {
                    if (vn) {
                        i64 g = vob_hook(vn, pos + p - vabs, buf + p, 2048);
                        if (g == -2) g = dd_read(vn, pos + p - vabs, buf + p, 2048);
                        got = g == 2048;
                    } else
                        got = dd_pread(c->top, pos + p, buf + p, 2048);
                }
                if (!got) {
                    memset(buf + p, 0, 2048);
                    bad++;
                }
            }
        }
        crc = crc32_update(crc, buf, (size_t)want);
        if (fwrite(buf, 1, (size_t)want, o) != (size_t)want) {
            say(j, "Write error: the disk is full or read-only.");
            j->result = -1;
            break;
        }
        pos += want;
        written_part += want;
        j->done = pos;
        if (limit && written_part >= limit && pos < size) {
            fclose(o);
            part++;
            written_part = 0;
            part_name(pn, sizeof pn, out, part, 1);
            if (!(o = fopen(pn, "wb"))) {
                say(j, "Cannot create %s", pn);
                j->result = -1;
                break;
            }
        }
    }
    if (o) fclose(o);
    hooks_end(j);
    if (j->result < 0) {
        dd_close(c);
        return;
    }
    if (j->cancel) {
        say(j, "Cancelled.");
        j->result = -1;
        dd_close(c);
        return;
    }
    say(j, "Read %llu sectors: %llu unreadable (zero-filled).", (unsigned long long)(size / 2048),
        (unsigned long long)bad);
    say(j, "CRC-32 of the image: %08X", crc);
    if (j->mds) {
        if (j->split)
            say(j, "No .mds written: it describes a single image file.");
        else if (mds_write(out, (unsigned long)(size / 2048)) == 0)
            say(j, "Wrote the Alcohol 120%% descriptor (.mds) next to the image.");
        else
            say(j, "Could not write the .mds file.");
    }
    if (j->verify) {
        if (j->split)
            say(j, "Verify after read is skipped for split images.");
        else {
            FILE *f = fopen(out, "rb");
            unsigned c2 = 0;
            size_t g;
            snprintf(j->what, sizeof j->what, "Verifying the image");
            j->done = 0;
            if (!f) {
                say(j, "Cannot reopen %s to verify it.", out);
                bad++;
            } else {
                while (!j->cancel && (g = fread(buf, 1, sizeof buf, f)) > 0) {
                    c2 = crc32_update(c2, buf, g);
                    j->done += g;
                }
                fclose(f);
                if (j->cancel)
                    say(j, "Verify cancelled.");
                else if (c2 == crc)
                    say(j, "Verify passed: the file on disk matches what was read.");
                else {
                    say(j, "Verify FAILED: the file on disk differs from what was read (CRC %08X).", c2);
                    bad++;
                }
            }
        }
    }
    j->result = bad ? 1 : 0;
    say(j, bad ? "Done, with problems (see above)." : "Done.");
    dd_close(c);
}

/* ---- burning: the system's own tools do the writing ---- */
static int run_logged(dt_job *j, const char *cmd)
{
#ifdef _WIN32
    char out[MAX_PATH + 40], full[2600];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD rc = 1;
    GetTempPathA(MAX_PATH, out);
    strcat(out, "isopuzzle-burn.txt");
    snprintf(full, sizeof full, "cmd.exe /c \"%s > \"%s\" 2>&1\"", cmd, out);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessA(NULL, full, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return -1;
    while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT)
        if (j->cancel) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    GetExitCodeProcess(pi.hProcess, &rc);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    FILE *f = fopen(out, "r");
    char line[400];
    if (f) {
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0]) say(j, "%s", line);
        }
        fclose(f);
        remove(out);
    }
    return (int)rc;
#else
    char full[2600];
    char line[400];
    snprintf(full, sizeof full, "%s 2>&1", cmd);
    FILE *p = popen(full, "r");
    if (!p) return -1;
    while (fgets(line, sizeof line, p)) {
        line[strcspn(line, "\r\n")] = 0;
        if (line[0]) say(j, "%s", line);
    } /* a cancel waits for the burner: stopping mid-write wastes the disc */
    int st = pclose(p);
    return st;
#endif
}
static int safe_arg(const char *s)
{
    for (; *s; s++)
        if (*s == '"' || *s == '\'' || *s == '`' || *s == '$' || *s == '\\' || *s == '\n' || *s == '&' || *s == '|' ||
            *s == ';' || *s == '<' || *s == '>' || *s == '%')
            return 0;
    return 1;
}
static void burn_once(dt_job *j)
{
    char cmd[2400];
    FILE *f;
    if (!j->image[0] || !(f = fopen(j->image, "rb"))) {
        say(j, "Choose an image file to burn.");
        j->result = -1;
        return;
    }
    fclose(f);
    if (!safe_arg(j->image) || !safe_arg(j->drive)) {
        say(j, "The image or drive name has a character that cannot be passed to the burning tool.");
        j->result = -1;
        return;
    }
    snprintf(j->what, sizeof j->what, "Burning (do not eject the disc)");
    say(j, "Burning %s%s%s%s ...", j->image, j->drive[0] ? " to " : "", j->drive,
        j->simulate ? " (simulation, nothing is written)" : "");
#if defined(__APPLE__)
    {
        char x[160];
        snprintf(x, sizeof x, "%s%s%s", j->simulate ? "-testburn " : "", j->verify ? "-verifyburn " : "-noverifyburn ",
                 "");
        if (j->speed) {
            char s[32];
            snprintf(s, sizeof s, "-speed %d ", j->speed);
            strcat(x, s);
        }
        if (j->drive[0])
            snprintf(cmd, sizeof cmd, "hdiutil burn %s-device '%s' '%s'", x, j->drive, j->image);
        else
            snprintf(cmd, sizeof cmd, "hdiutil burn %s'%s'", x, j->image);
    }
#elif defined(_WIN32)
    if (j->simulate || j->speed || j->verify)
        say(j,
            "Windows Disc Image Burner has no simulate, speed or verify setting; they are ignored (use Verify afterwards).");
    if (j->drive[0])
        snprintf(cmd, sizeof cmd, "isoburn.exe /Q %s \"%s\"", j->drive, j->image);
    else { /* no recorder named: the system's burn dialog lets the user pick one */
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        char full[1300];
        snprintf(full, sizeof full, "isoburn.exe \"%s\"", j->image);
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessA(NULL, full, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            say(j, "Windows Disc Image Burner is open: choose the recorder there.");
            j->result = 0;
        } else {
            say(j, "Windows Disc Image Burner (isoburn.exe) is not on this system; Windows 7 and later have it.");
            j->result = -1;
        }
        return;
    }
#else
    const char *d = j->drive[0] ? j->drive : "/dev/sr0";
    char sp[40] = "", sg[40] = "";
    if (j->speed) {
        snprintf(sp, sizeof sp, " speed=%d", j->speed);
        snprintf(sg, sizeof sg, " -speed=%d", j->speed);
    }
    if (j->verify)
        say(j, "The Linux burning tools cannot verify by themselves: use Verify with this image afterwards.");
    snprintf(cmd, sizeof cmd,
             "if command -v xorriso >/dev/null 2>&1; then xorriso -as cdrecord -v%s dev='%s'%s '%s'; "
             "elif command -v wodim >/dev/null 2>&1; then wodim -v%s dev='%s'%s '%s'; "
             "elif command -v growisofs >/dev/null 2>&1; then %s-dvd-compat%s -Z '%s'='%s'; "
             "else echo 'No burning tool found: install xorriso (or wodim or growisofs).'; exit 127; fi",
             j->simulate ? " -dummy" : "", d, sp, j->image, j->simulate ? " -dummy" : "", d, sp, j->image,
             j->simulate ? "echo 'growisofs cannot simulate; install xorriso or wodim.'; exit 2; true || " : "", sg, d,
             j->image);
#endif
    int r = run_logged(j, cmd);
    j->result = r == 0 ? 0 : -1;
    say(j, r == 0 ? "Burn finished." : "The burning tool reported an error (see above).");
}

static void do_burn(dt_job *j)
{
    int total = j->copies > 0 ? j->copies : 1, worst = 0;
    for (int i = 1; i <= total && !j->cancel; i++) {
        if (total > 1) say(j, "Disc %d of %d", i, total);
        burn_once(j);
        if (j->result < 0) {
            worst = j->result;
            break;
        }
        if (i < total) {
#ifdef __APPLE__
            run_logged(j, "drutil eject");
#elif !defined(_WIN32)
            run_logged(j, "eject");
#endif
            say(j, "Insert a blank disc: the next copy starts in 60 seconds (Cancel stops here).");
            for (int s = 0; s < 60 && !j->cancel; s++) {
#ifdef _WIN32
                Sleep(1000);
#else
                sleep(1);
#endif
            }
        }
    }
    j->result = worst;
}

int dt_run(dt_job *j)
{
    parse_opts(j);
    j->result = 0;
    j->done = 0;
    j->total = 0;
    j->what[0] = 0;
    switch (j->op) {
    case DT_INFO:
        do_info(j);
        break;
    case DT_VERIFY:
        do_verify(j);
        break;
    case DT_TITLES:
        do_titles(j);
        break;
    case DT_RIP:
        do_rip(j);
        break;
    case DT_COPY:
        do_copy(j);
        break;
    case DT_BURN:
        do_burn(j);
        break;
    case DT_READ:
        do_read(j);
        break;
    default:
        j->result = -1;
    }
    return j->result;
}
