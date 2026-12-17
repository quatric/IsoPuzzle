/* Sources, containers (CUE/MDS/NRG/CCD/plain/device), the node tree, extract, image and carve. */
#include "dd.h"
#include "mds.h"
#include <ctype.h>
#ifndef _WIN32
#include <strings.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <direct.h>
/* Names read off a disc are UTF-8, so output files are made with the wide calls; Windows 95/98/Me
 * only have stubs for those, so there the name is converted to the ANSI code page instead. A path the
 * user typed or picked is already in the ANSI code page: that goes to the "A" calls as it is. */
static int u_wide(const char *u, wchar_t *w, int n)
{
    return MultiByteToWideChar(CP_UTF8, 0, u, -1, w, n);
}
static int is9x(void)
{
    return (GetVersion() & 0x80000000u) != 0;
}
static int u_ansi(const char *u, char *out, int n)
{
    wchar_t w[4096];
    return u_wide(u, w, 4096) && WideCharToMultiByte(CP_ACP, 0, w, -1, out, n, NULL, NULL);
}
static FILE *u_fopen(const char *p, const char *m)
{
    wchar_t w[4096], wm[8];
    char a[4096];
    if (is9x()) return u_ansi(p, a, sizeof a) ? fopen(a, m) : NULL;
    if (!u_wide(p, w, 4096) || !u_wide(m, wm, 8)) return NULL;
    return _wfopen(w, wm);
}
static int u_mkdir(const char *p)
{
    wchar_t w[4096];
    char a[4096];
    if (is9x()) return u_ansi(p, a, sizeof a) ? _mkdir(a) : -1;
    return u_wide(p, w, 4096) ? _wmkdir(w) : -1;
}
#define MKDIR(p) u_mkdir(p)
#else
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/disk.h>
#include <sys/ioctl.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif
#define SEEK(f, o) fseeko(f, (off_t)(o), SEEK_SET)
#define u_fopen    fopen
#define MKDIR(p)   mkdir(p, 0777)
#endif

/* ---------- sources ---------- */
static dd_src *src_new(dd_ctx *c, dd_src *parent)
{
    dd_src *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->parent = parent;
    s->next_open = c->srcs;
    c->srcs = s;
    return s;
}

#ifdef _WIN32
/* an image file is read through the Win32 file calls: 64-bit seeks with SetFilePointer work back to Windows 95 */
static i64 file_read(dd_src *s, u64 off, void *buf, size_t n)
{
    HANDLE h = (HANDLE)s->p;
    LONG hi = (LONG)(off >> 32);
    DWORD g = 0;
    if (SetFilePointer(h, (LONG)(off & 0xFFFFFFFFu), &hi, FILE_BEGIN) == INVALID_SET_FILE_POINTER &&
        GetLastError() != NO_ERROR)
        return -1;
    if (n > (1u << 30)) n = 1u << 30;
    return ReadFile(h, buf, (DWORD)n, &g, NULL) ? (i64)g : -1;
}
static void file_close(dd_src *s)
{
    CloseHandle((HANDLE)s->p);
}
#else
static i64 file_read(dd_src *s, u64 off, void *buf, size_t n)
{
    FILE *f = s->p;
    if (SEEK(f, off)) return -1;
    size_t g = fread(buf, 1, n, f);
    if (g == 0 && ferror(f)) {
        clearerr(f);
        return -1;
    }
    clearerr(f);
    return (i64)g;
}
static void file_close(dd_src *s)
{
    fclose(s->p);
}
#endif


/* ---------- raw devices: reads must be aligned, so go through a 4 KiB aligned bounce buffer ---------- */
static int is_device(const char *p)
{
#ifdef _WIN32
    return !strncmp(p, "\\\\.\\", 4);
#else
    return !strncmp(p, "/dev/", 5);
#endif
}
static i64 dev_read(dd_src *s, u64 off, void *buf, size_t n)
{
    u64 a = off & ~4095ULL;
    size_t len = (size_t)((off - a + n + 4095) & ~4095ULL);
    u8 *t = malloc(len);
    if (!t) return -1;
    i64 got;
#ifdef _WIN32
    DWORD g = 0;
    LONG hi = (LONG)(a >> 32);
    got = ((SetFilePointer((HANDLE)s->p, (LONG)(a & 0xFFFFFFFFu), &hi, FILE_BEGIN) != INVALID_SET_FILE_POINTER ||
            GetLastError() == NO_ERROR) &&
           ReadFile((HANDLE)s->p, t, (DWORD)len, &g, NULL))
              ? (i64)g
              : -1;
#else
    got = pread((int)(intptr_t)s->p, t, len, (off_t)a);
#endif
    if (got < 0 || (u64)got <= off - a) {
        free(t);
        return got < 0 ? -1 : 0;
    }
    size_t k = (size_t)got - (size_t)(off - a);
    if (k > n) k = n;
    memcpy(buf, t + (off - a), k);
    free(t);
    return (i64)k;
}
static void dev_close(dd_src *s)
{
#ifdef _WIN32
    CloseHandle((HANDLE)s->p);
#else
    close((int)(intptr_t)s->p);
#endif
}
static dd_src *dev_open(dd_ctx *c, const char *path)
{
    u64 size = 0;
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    GET_LENGTH_INFORMATION gl;
    DWORD r;
    if (DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &gl, sizeof gl, &r, NULL))
        size = (u64)gl.Length.QuadPart;
    void *p = h;
#else
    int fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    off_t e = lseek(fd, 0, SEEK_END);
    if (e > 0) size = (u64)e;
#ifdef __APPLE__
    else {
        u32 bsz = 0;
        u64 cnt = 0;
        if (!ioctl(fd, DKIOCGETBLOCKSIZE, &bsz) && !ioctl(fd, DKIOCGETBLOCKCOUNT, &cnt)) size = cnt * bsz;
    }
#elif defined(__linux__)
    else {
        u64 sz = 0;
        if (!ioctl(fd, BLKGETSIZE64, &sz)) size = sz;
    }
#endif
    void *p = (void *)(intptr_t)fd;
#endif
    dd_src *s = src_new(c, NULL);
    if (!s) {
        return NULL;
    }
    s->p = p;
    s->read = dev_read;
    s->close = dev_close;
    s->size = size;
    return s;
}

static dd_src *file_open(dd_ctx *c, const char *path)
{
    if (is_device(path)) return dev_open(c, path);
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    dd_src *s = src_new(c, NULL);
    if (!s) {
        CloseHandle(h);
        return NULL;
    }
    DWORD hi = 0, lo = GetFileSize(h, &hi);
    s->p = h;
    s->read = file_read;
    s->close = file_close;
    s->size = lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR ? 0 : ((u64)hi << 32 | lo);
    return s;
#else
    FILE *f = u_fopen(path, "rb");
    if (!f) return NULL;
    dd_src *s = src_new(c, NULL);
    if (!s) {
        fclose(f);
        return NULL;
    }
    s->p = f;
    s->read = file_read;
    s->close = file_close;
    if (!SEEK(f, 0)) {
#ifdef _WIN32
        if (!_fseeki64(f, 0, SEEK_END)) s->size = (u64)_ftelli64(f);
#else
        if (!fseeko(f, 0, SEEK_END)) {
            off_t e = ftello(f);
            s->size = e > 0 ? (u64)e : 0;
        }
#endif
    }
    return s;
#endif
}

int dd_pread(dd_src *s, u64 off, void *buf, size_t n)
{
    return s->read(s, off, buf, n) == (i64)n;
}

struct win {
    u64 base;
};
static i64 win_read(dd_src *s, u64 off, void *buf, size_t n)
{
    if (off >= s->size) return 0;
    if (n > s->size - off) n = (size_t)(s->size - off);
    return s->parent->read(s->parent, ((struct win *)s->p)->base + off, buf, n);
}
int dd_locate(dd_node *n, u64 *abs)
{
    dd_vol *v = n->vol;
    u64 off;
    if (!v || n->isdir || !v->ops->locate || !v->ops->locate(v, n, &off)) return 0;
    for (dd_src *s = v->src; s; s = s->parent)
        if (s->read == win_read) off += ((struct win *)s->p)->base;
    *abs = off;
    return 1;
}
dd_src *dd_window(dd_ctx *c, dd_src *parent, u64 off, u64 len)
{
    dd_src *s = src_new(c, parent);
    struct win *w = calloc(1, sizeof *w);
    if (!s || !w) return NULL;
    w->base = off;
    s->p = w;
    s->size = len;
    s->read = win_read;
    s->close = (void (*)(dd_src *))free; /* frees only the struct pointed to by p, see dd_close */
    return s;
}

/* A CD data track seen as plain 2048-byte sectors: skips sync/header/subchannel bytes. */
struct sv {
    u64 base;
    int stride, doff;
};
static i64 sv_read(dd_src *s, u64 off, void *buf, size_t n)
{
    struct sv *v = s->p;
    size_t done = 0;
    u8 *o = buf;
    while (done < n && off < s->size) {
        size_t in = off % 2048, ch = 2048 - in;
        if (ch > n - done) ch = n - done;
        i64 g = s->parent->read(s->parent, v->base + off / 2048 * v->stride + v->doff + in, o + done, ch);
        if (g < 0) return done ? (i64)done : -1;
        done += g;
        off += g;
        if ((size_t)g < ch) break;
    }
    return (i64)done;
}
static dd_src *sector_view(dd_ctx *c, dd_src *f, u64 base, u64 nsect, int stride, int doff)
{
    dd_src *s = src_new(c, f);
    struct sv *v = calloc(1, sizeof *v);
    if (!s || !v) return NULL;
    v->base = base;
    v->stride = stride;
    v->doff = doff;
    s->p = v;
    s->read = sv_read;
    s->size = nsect * 2048;
    s->close = (void (*)(dd_src *))free;
    return s;
}

/* Finds the optical sector layout of a plain image by the signature at sector 16. */
static dd_src *view_for(dd_ctx *c, dd_src *f, u64 base, u64 len)
{
    static const int lay[][2] = {{2048, 0}, {2352, 16}, {2352, 24}, {2336, 8}, {2448, 16}, {2448, 24}};
    u8 b[6];
    for (int i = 0; i < 6; i++) {
        if (!dd_pread(f, base + 16ULL * lay[i][0] + lay[i][1], b, 6)) continue;
        if (b[0] > 3 && b[0] != 255) continue;
        if (memcmp(b + 1, "CD001", 5) && memcmp(b + 1, "BEA01", 5)) continue;
        if (lay[i][0] == 2048) break;
        return sector_view(c, f, base, len / lay[i][0], lay[i][0], lay[i][1]);
    }
    return base || len != f->size ? dd_window(c, f, base, len) : f;
}

/* ---------- tree ---------- */
static void clean_name(char *s)
{
    for (; *s; s++)
        if (*s == '/' || *s == '\\' || (unsigned char)*s < 32) *s = '_';
}
dd_node *dd_add(dd_node *parent, const char *name, int isdir, u64 size)
{
    dd_node *n = calloc(1, sizeof *n);
    if (!n) return NULL;
    n->name = strdup(name && *name ? name : "_");
    if (!n->name) {
        free(n);
        return NULL;
    }
    clean_name(n->name);
    n->isdir = isdir;
    n->size = size;
    n->parent = parent;
    n->vol = parent->vol;
    if (parent->last)
        parent->last->next = n;
    else
        parent->child = n;
    parent->last = n;
    return n;
}
dd_node *dd_add_volume(dd_ctx *c, dd_node *under, const char *label, const dd_fsops *ops, dd_src *src, void *p)
{
    dd_vol *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->ops = ops;
    v->src = src;
    v->p = p;
    v->next = c->vols;
    c->vols = v;
    dd_node *r = dd_add(under, label, 1, 0);
    if (!r) return NULL;
    r->vol = v;
    v->root = r;
    return r;
}

static int cmp_node(const void *a, const void *b)
{
    const dd_node *x = *(dd_node *const *)a, *y = *(dd_node *const *)b;
    if (x->isdir != y->isdir) return y->isdir - x->isdir;
    const char *p = x->name, *q = y->name;
    for (; *p && *q; p++, q++) {
        int d = tolower((unsigned char)*p) - tolower((unsigned char)*q);
        if (d) return d;
    }
    return (unsigned char)*p - (unsigned char)*q;
}
int dd_expand(dd_node *n)
{
    if (!n->isdir || n->loaded) return 0;
    n->loaded = 1;
    int rc = n->vol && n->vol->ops->readdir ? n->vol->ops->readdir(n->vol, n) : 0;
    size_t cnt = 0;
    for (dd_node *k = n->child; k; k = k->next)
        cnt++;
    if (cnt > 1) {
        dd_node **a = malloc(cnt * sizeof *a);
        if (a) {
            size_t i = 0;
            for (dd_node *k = n->child; k; k = k->next)
                a[i++] = k;
            qsort(a, cnt, sizeof *a, cmp_node);
            for (i = 0; i < cnt; i++)
                a[i]->next = i + 1 < cnt ? a[i + 1] : NULL;
            n->child = a[0];
            n->last = a[cnt - 1];
            free(a);
        }
    }
    return rc;
}
i64 dd_read(dd_node *n, u64 off, void *buf, size_t len)
{
    if (n->isdir || off >= n->size || !n->vol->ops->read) return 0;
    if (len > n->size - off) len = (size_t)(n->size - off);
    return n->vol->ops->read(n->vol, n, off, buf, len);
}
void dd_path(dd_node *n, char *out, size_t cap)
{
    char tmp[4096];
    tmp[0] = 0;
    for (; n && n->parent; n = n->parent) {
        char t2[4096];
        snprintf(t2, sizeof t2, "%s%s%s", n->name, tmp[0] ? "/" : "", tmp);
        memcpy(tmp, t2, sizeof tmp);
    }
    snprintf(out, cap, "%s", tmp);
}
const char *dd_human(u64 n, char *b)
{
    static const char *u[] = {"B", "KB", "MB", "GB", "TB"};
    double d = (double)n;
    int i = 0;
    while (d >= 1024 && i < 4) {
        d /= 1024;
        i++;
    }
    if (i)
        snprintf(b, 32, "%.1f %s", d, u[i]);
    else
        snprintf(b, 32, "%llu B", (unsigned long long)n);
    return b;
}
int dd_utf16(const u8 *s, int n, int be, char *out, size_t cap)
{
    size_t o = 0;
    for (int i = 0; i < n; i++) {
        unsigned ch = be ? s[2 * i] << 8 | s[2 * i + 1] : s[2 * i] | s[2 * i + 1] << 8;
        if (ch >= 0xD800 && ch < 0xDC00 && i + 1 < n) {
            unsigned lo = be ? s[2 * i + 2] << 8 | s[2 * i + 3] : s[2 * i + 2] | s[2 * i + 3] << 8;
            if (lo >= 0xDC00 && lo < 0xE000) {
                ch = 0x10000 + ((ch - 0xD800) << 10) + (lo - 0xDC00);
                i++;
            }
        }
        if (ch == 0) break;
        if (o + 5 > cap) break;
        if (ch < 0x80)
            out[o++] = ch;
        else if (ch < 0x800) {
            out[o++] = 0xC0 | ch >> 6;
            out[o++] = 0x80 | (ch & 63);
        } else if (ch < 0x10000) {
            out[o++] = 0xE0 | ch >> 12;
            out[o++] = 0x80 | (ch >> 6 & 63);
            out[o++] = 0x80 | (ch & 63);
        } else {
            out[o++] = 0xF0 | ch >> 18;
            out[o++] = 0x80 | (ch >> 12 & 63);
            out[o++] = 0x80 | (ch >> 6 & 63);
            out[o++] = 0x80 | (ch & 63);
        }
    }
    out[o] = 0;
    return (int)o;
}

/* ---------- audio tracks as WAV ---------- */
static i64 audio_read(dd_vol *v, dd_node *n, u64 off, void *buf, size_t len)
{
    (void)v;
    u8 *o = buf;
    size_t done = 0;
    if (off < 44) {
        u8 h[44];
        u32 dl = (u32)n->b, rl = dl + 36, sr = 44100, br = 176400;
        memcpy(h, "RIFF", 4);
        memcpy(h + 4, &rl, 4);
        memcpy(h + 8, "WAVEfmt ", 8);
        u32 fl = 16;
        memcpy(h + 16, &fl, 4);
        u16 fmt = 1, ch = 2, ba = 4, bits = 16;
        memcpy(h + 20, &fmt, 2);
        memcpy(h + 22, &ch, 2);
        memcpy(h + 24, &sr, 4);
        memcpy(h + 28, &br, 4);
        memcpy(h + 32, &ba, 2);
        memcpy(h + 34, &bits, 2);
        memcpy(h + 36, "data", 4);
        memcpy(h + 40, &dl, 4); /* little-endian hosts only */
        size_t k = 44 - off < len ? 44 - off : len;
        memcpy(o, h + off, k);
        done = k;
        off += k;
    }
    if (done < len) {
        dd_src *f = n->x;
        i64 g = f->read(f, n->a + off - 44, o + done, len - done);
        if (g < 0) return done ? (i64)done : -1;
        done += g;
    }
    return (i64)done;
}
const dd_fsops fs_audio_ops = {NULL, audio_read, NULL, NULL};
dd_node *dd_add_audio(dd_ctx *c, dd_node *folder, dd_src *file, const char *name, u64 off, u64 len)
{
    (void)c;
    dd_node *n = dd_add(folder, name, 0, len + 44);
    if (n) {
        n->a = off;
        n->b = len;
        n->x = file;
    }
    return n;
}

/* ---------- probing ---------- */
int dd_probe(dd_ctx *c, dd_src *s, dd_node *under, int depth)
{
    int n = fs_iso_probe(c, s, under);
    n += fs_udf_probe(c, s, under);
    n += fs_hfs_probe(c, s, under, depth);
    n += fs_fat_probe(c, s, under);
    if (!n && depth < 3) n += fs_part_probe(c, s, under, depth);
    return n;
}

/* ---------- containers ---------- */
struct trk {
    int audio, stride, doff;
    u64 off, nsect;
    dd_src *f;
};

static int mode_layout(const char *m, int *stride, int *doff)
{
    if (!strncmp(m, "MODE1/2048", 10) || !strncmp(m, "MODE2/2048", 10)) {
        *stride = 2048;
        *doff = 0;
    } else if (!strncmp(m, "MODE1/2352", 10) || !strncmp(m, "CDI/2352", 8)) {
        *stride = 2352;
        *doff = 16;
    } else if (!strncmp(m, "MODE2/2352", 10)) {
        *stride = 2352;
        *doff = 24;
    } else if (!strncmp(m, "MODE2/2336", 10) || !strncmp(m, "CDI/2336", 8)) {
        *stride = 2336;
        *doff = 8;
    } else
        return 0;
    return 1;
}

static int add_tracks(dd_ctx *c, struct trk *t, int n, dd_node *under)
{
    int vols = 0;
    dd_node *audio = NULL;
    for (int i = 0; i < n; i++) {
        char nm[64];
        snprintf(nm, sizeof nm, "Track %02d", i + 1);
        if (t[i].audio) {
            if (t[i].stride != 2352) continue;
            if (!audio) {
                audio = dd_add_volume(c, under, "Audio tracks", &fs_audio_ops, t[i].f, NULL);
                if (audio) audio->loaded = 1;
            }
            snprintf(nm, sizeof nm, "Track %02d.wav", i + 1);
            if (audio) {
                dd_add_audio(c, audio, t[i].f, nm, t[i].off, t[i].nsect * 2352);
                vols++;
            }
            continue;
        }
        dd_src *v = sector_view(c, t[i].f, t[i].off, t[i].nsect, t[i].stride, t[i].doff);
        if (!v) continue;
        if (!c->top) c->top = v;
        dd_node *holder = under;
        if (n > 1) {
            holder = dd_add(under, nm, 1, 0);
            if (!holder) continue;
            holder->loaded = 1;
        }
        int k = dd_probe(c, v, holder, 0);
        if (!k && n > 1) {
            dd_add(holder, "(no recognised file system)", 1, 0)->loaded = 1;
        }
        vols += k;
    }
    return vols;
}

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb"); /* a path from the user, in the ANSI code page on Windows */
    if (!f) return NULL;
    char *b = malloc(1 << 20 | 1);
    if (!b) {
        fclose(f);
        return NULL;
    }
    *len = fread(b, 1, 1 << 20, f);
    b[*len] = 0;
    fclose(f);
    return b;
}
static void dir_of(const char *path, char *d, size_t cap)
{
    snprintf(d, cap, "%s", path);
    char *s = strrchr(d, '/');
#ifdef _WIN32
    char *s2 = strrchr(d, '\\');
    if (s2 > s) s = s2;
#endif
    if (s)
        s[1] = 0;
    else
        d[0] = 0;
}
static const char *ext_of(const char *p)
{
    const char *e = strrchr(p, '.');
    return e ? e : "";
}
static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

static int load_cue(dd_ctx *c, const char *path, dd_node *under, char *err, size_t es)
{
    size_t len;
    char *txt = slurp(path, &len);
    if (!txt) {
        snprintf(err, es, "cannot read %s", path);
        return -1;
    }
    char dir[1024];
    dir_of(path, dir, sizeof dir);
    struct trk t[99];
    int n = 0;
    dd_src *cur = NULL;
    int bad = 0;
    for (char *l = strtok(txt, "\r\n"); l && !bad; l = strtok(NULL, "\r\n")) {
        while (*l == ' ' || *l == '\t')
            l++;
        if (!strncasecmp(l, "FILE", 4)) {
            char *a = l + 4, name[512];
            while (*a == ' ')
                a++;
            if (*a == '"') {
                char *e = strchr(++a, '"');
                if (!e) {
                    bad = 1;
                    break;
                }
                snprintf(name, sizeof name, "%.*s", (int)(e - a), a);
            } else
                snprintf(name, sizeof name, "%.*s", (int)strcspn(a, " "), a);
            char full[1700];
            snprintf(full, sizeof full, "%s%s", dir, name);
            cur = file_open(c, full);
            if (!cur) {
                snprintf(err, es, "cue refers to missing file %s", name);
                bad = 1;
            }
        } else if (!strncasecmp(l, "TRACK", 5) && cur && n < 99) {
            char *m = l + 5;
            while (*m == ' ')
                m++;
            while (isdigit((unsigned char)*m))
                m++;
            while (*m == ' ')
                m++;
            struct trk *k = &t[n++];
            memset(k, 0, sizeof *k);
            k->f = cur;
            if (!strncasecmp(m, "AUDIO", 5)) {
                k->audio = 1;
                k->stride = 2352;
            } else if (!mode_layout(m, &k->stride, &k->doff)) {
                k->audio = 0;
                k->stride = 2352;
                k->doff = 16;
            }
        } else if (!strncasecmp(l, "INDEX", 5) && n) {
            int idx, mm, ss, ff;
            if (sscanf(l + 5, "%d %d:%d:%d", &idx, &mm, &ss, &ff) == 4 && idx == 1)
                t[n - 1].off = ((u64)(mm * 60 + ss) * 75 + ff) * t[n - 1].stride;
        }
    }
    free(txt);
    if (bad) return -1;
    for (int i = 0; i < n; i++) {
        u64 end = t[i].f->size;
        for (int j = i + 1; j < n; j++)
            if (t[j].f == t[i].f) {
                end = t[j].off;
                break;
            }
        t[i].nsect = end > t[i].off ? (end - t[i].off) / t[i].stride : 0;
    }
    if (!n) {
        snprintf(err, es, "cue sheet has no tracks");
        return -1;
    }
    return add_tracks(c, t, n, under);
}

static int load_mds(dd_ctx *c, const char *path, dd_node *under, char *err, size_t es)
{
    size_t len;
    u8 *h = (u8 *)slurp(path, &len);
    if (!h || len < 0x58 || memcmp(h, "MEDIA DESCRIPTOR", 16)) {
        free(h);
        snprintf(err, es, "not an MDS file");
        return -1;
    }
    char mdf[1100];
    snprintf(mdf, sizeof mdf, "%s", path);
    strcpy(strrchr(mdf, '.'), ".mdf");
    dd_src *f = file_open(c, mdf);
    if (!f) {
        char *e = strrchr(mdf, '.');
        strcpy(e, ".MDF");
        f = file_open(c, mdf);
    }
    if (!f) {
        char *e = strrchr(mdf, '.');
        strcpy(e, ".iso");
        f = file_open(c, mdf);
    } /* DVD Decrypter style: the data file is an .iso */
    if (!f) {
        char *e = strrchr(mdf, '.');
        strcpy(e, ".ISO");
        f = file_open(c, mdf);
    }
    if (!f) {
        free(h);
        snprintf(err, es, "missing .mdf data file next to %s", path);
        return -1;
    }
    struct trk t[99];
    int n = 0;
    u32 nsess = le16(h + 0x14), so = le32(h + 0x50);
    for (u32 s = 0; s < nsess && s < 32; s++) {
        if (so + (s + 1) * 0x18 > len) break;
        const u8 *sb = h + so + s * 0x18;
        u32 to = le32(sb + 20);
        int blocks = sb[10];
        for (int i = 0; i < blocks && n < 99; i++) {
            if (to + (u64)(i + 1) * 0x50 > len) break;
            const u8 *tb = h + to + i * 0x50;
            if (tb[4] < 1 || tb[4] > 99) continue;
            struct trk *k = &t[n++];
            memset(k, 0, sizeof *k);
            k->f = f;
            k->stride = le16(tb + 16);
            k->off = le64(tb + 40);
            if (tb[0] == 0xA9)
                k->audio = 1;
            else
                k->doff = k->stride == 2048 ? 0 : k->stride == 2336 ? 8 : tb[0] == 0xAA ? 16 : 24;
            if (!k->stride) n--;
        }
    }
    free(h);
    for (int i = 0; i < n; i++) {
        u64 end = i + 1 < n ? t[i + 1].off : f->size;
        t[i].nsect = end > t[i].off ? (end - t[i].off) / t[i].stride : 0;
    }
    if (!n) {
        snprintf(err, es, "no tracks in MDS");
        return -1;
    }
    return add_tracks(c, t, n, under);
}

/* Nero NRG: footer points at chunks; ETN2/ETNF list the track offsets. Data tracks only. */
static int load_nrg(dd_ctx *c, dd_src *f, dd_node *under)
{
    u8 b[12];
    u64 co = 0;
    if (f->size < 12 || !dd_pread(f, f->size - 12, b, 12)) return -1;
    if (!memcmp(b, "NER5", 4))
        co = be64(b + 4);
    else if (!memcmp(b + 4, "NERO", 4))
        co = be32(b + 8);
    else
        return -1;
    int vols = 0;
    u8 ch[8];
    for (int guard = 0; guard < 64 && co + 8 <= f->size && dd_pread(f, co, ch, 8); guard++) {
        u32 cl = be32(ch + 4);
        if (!memcmp(ch, "END!", 4)) break;
        int e2 = !memcmp(ch, "ETN2", 4), e1 = !memcmp(ch, "ETNF", 4);
        if ((e1 || e2) && cl >= 20 && cl < (1 << 16)) {
            int es = e2 ? 32 : 20;
            u8 *d = malloc(cl);
            if (d && dd_pread(f, co + 8, d, cl)) {
                for (u32 o = 0; o + es <= cl; o += es) {
                    u64 off = e2 ? be64(d + o) : be32(d + o), sz = e2 ? be64(d + o + 8) : be32(d + o + 4);
                    if (off >= f->size) continue;
                    if (sz > f->size - off) sz = f->size - off;
                    dd_src *v = view_for(c, f, off, sz);
                    if (!c->top) c->top = v;
                    vols += dd_probe(c, v, under, 0);
                }
            }
            free(d);
        }
        co += 8 + cl;
    }
    return vols;
}

dd_ctx *dd_open(const char *path, char *err, size_t es)
{
    dd_ctx *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    snprintf(c->path, sizeof c->path, "%s", path);
    const char *base = strrchr(path, '/');
#ifdef _WIN32
    const char *b2 = strrchr(path, '\\');
    if (b2 > base) base = b2;
#endif
    c->root.name = strdup(base ? base + 1 : path);
    c->root.isdir = 1;
    c->root.loaded = 1;
    const char *e = ext_of(path);
    int vols = -1;
    err[0] = 0;
    if (ieq(e, ".cue"))
        vols = load_cue(c, path, &c->root, err, es);
    else if (ieq(e, ".mds"))
        vols = load_mds(c, path, &c->root, err, es);
    else {
        char alt[1100];
        snprintf(alt, sizeof alt, "%s", path);
        if (ieq(e, ".ccd")) {
            strcpy(strrchr(alt, '.'), ".img");
        }
        dd_src *f = file_open(c, alt);
        if (!f && ieq(e, ".ccd")) {
            strcpy(strrchr(alt, '.'), ".IMG");
            f = file_open(c, alt);
        }
        if (!f) {
            snprintf(err, es, "cannot open %s", ieq(e, ".ccd") ? alt : path);
            dd_close(c);
            return NULL;
        }
        if (ieq(e, ".nrg")) vols = load_nrg(c, f, &c->root);
        if (vols < 0) {
            dd_src *v = view_for(c, f, 0, f->size);
            c->top = v;
            vols = dd_probe(c, v, &c->root, 0);
        }
    }
    if (vols < 0) {
        if (!err[0]) snprintf(err, es, "cannot open %s", path);
        dd_close(c);
        return NULL;
    }
    if (!c->top) c->top = c->srcs; /* last opened source */
    char sz[32];
    snprintf(c->info, sizeof c->info, "%s, %d volume%s%s", c->top ? dd_human(c->top->size, sz) : "unknown size", vols,
             vols == 1 ? "" : "s", vols ? "" : " (no file system recognised: use Scan for lost files)");
    return c;
}

static void free_tree(dd_node *n)
{
    for (dd_node *k = n->child, *nx; k; k = nx) {
        nx = k->next;
        free_tree(k);
    }
    free(n->name);
    if (n->vol && n->vol->ops != &fs_audio_ops) free(n->x);
    if (n->parent) free(n);
}
void dd_close(dd_ctx *c)
{
    if (!c) return;
    free_tree(&c->root);
    for (dd_vol *v = c->vols, *nx; v; v = nx) {
        nx = v->next;
        if (v->ops && v->ops->destroy) v->ops->destroy(v);
        free(v);
    }
    for (dd_src *s = c->srcs, *nx; s; s = nx) {
        nx = s->next_open;
        if (s->close == file_close || s->close == dev_close)
            s->close(s);
        else if (s->close)
            free(s->p);
        free(s);
    }
    free(c);
}

/* ---------- extract ---------- */
static void safe_name(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (; *in && o + 1 < cap; in++)
        out[o++] = strchr("<>:\"|?*", *in) ? '_' : *in;
    out[o] = 0;
    if (!o || !strcmp(out, ".") || !strcmp(out, "..")) strcpy(out, "_");
}
i64 (*dd_read_hook)(dd_node *, u64 off, void *buf, size_t n);
static i64 rd(dd_node *n, u64 off, void *buf, size_t len)
{
    if (dd_read_hook) {
        i64 r = dd_read_hook(n, off, buf, len);
        if (r != -2) return r;
    }
    return dd_read(n, off, buf, len);
}
u64 dd_split_limit; /* 0: write every file whole; else files bigger than this are written as name.001, name.002, ... */
struct ex {
    dd_progress cb;
    void *ud;
    u64 done, total;
    int bad, stop;
};

static u64 tree_size(dd_node *n)
{
    if (!n->isdir) return n->size;
    dd_expand(n);
    u64 t = 0;
    for (dd_node *k = n->child; k; k = k->next)
        t += tree_size(k);
    return t;
}
static void extract_rec(dd_node *n, const char *dir, struct ex *e, int depth)
{
    char nm[512], dst[4096];
    safe_name(n->name, nm, sizeof nm);
    snprintf(dst, sizeof dst, "%s/%s", dir, nm);
    if (n->isdir) {
        if (depth > 64) return;
        MKDIR(dst);
        dd_expand(n);
        for (dd_node *k = n->child; k && !e->stop; k = k->next)
            extract_rec(k, dst, e, depth + 1);
        return;
    }
    int split = dd_split_limit && n->size > dd_split_limit, part = 1;
    u64 inpart = 0;
    if (split) {
        size_t l = strlen(dst);
        snprintf(dst + l, sizeof dst - l, ".%03d", part);
    }
    FILE *o = u_fopen(dst, "wb");
    if (!o) {
        e->bad++;
        return;
    }
    static u8 buf[1 << 16];
    int fbad = 0;
    for (u64 off = 0; off < n->size && !e->stop;) {
        size_t want = n->size - off < sizeof buf ? (size_t)(n->size - off) : sizeof buf;
        if (split && want > dd_split_limit - inpart) want = (size_t)(dd_split_limit - inpart);
        i64 g = rd(n, off, buf, want);
        if (g != (i64)want) { /* retry sector by sector, zero-fill what cannot be read */
            for (size_t p = 0; p < want; p += 2048) {
                size_t w2 = want - p < 2048 ? want - p : 2048;
                i64 g2 = rd(n, off + p, buf + p, w2);
                if (g2 != (i64)w2) {
                    memset(buf + p, 0, w2);
                    fbad = 1;
                }
            }
        }
        fwrite(buf, 1, want, o);
        off += want;
        e->done += want;
        inpart += want;
        if (split && inpart >= dd_split_limit && off < n->size) { /* the next part */
            fclose(o);
            inpart = 0;
            snprintf(dst + strlen(dst) - 3, 4, "%03d", ++part % 1000);
            o = u_fopen(dst, "wb");
            if (!o) {
                e->bad++;
                return;
            }
        }
        if (e->cb && e->cb(e->ud, e->done, e->total, n->name)) e->stop = 1;
    }
    fclose(o);
    e->bad += fbad;
}
static void mkdirs(const char *path)
{ /* mkdir -p */
    char t[4096];
    size_t n = strlen(path);
    if (n >= sizeof t) return;
    memcpy(t, path, n + 1);
    for (size_t i = 1; i < n; i++)
        if ((t[i] == '/' || t[i] == '\\') && t[i - 1] != ':' && t[i - 1] != '/' && t[i - 1] != '\\') {
            char c = t[i];
            t[i] = 0;
            MKDIR(t);
            t[i] = c;
        }
    MKDIR(t);
}
int dd_extract(dd_node *n, const char *outdir, dd_progress cb, void *ud)
{
    struct ex e = {cb, ud, 0, 0, 0, 0};
    mkdirs(outdir);
    e.total = tree_size(n);
    if (n->parent == NULL) {
        for (dd_node *k = n->child; k && !e.stop; k = k->next)
            extract_rec(k, outdir, &e, 0);
    } else
        extract_rec(n, outdir, &e, 0);
    return e.stop ? -1 : e.bad;
}

/* ---------- image ---------- */
int dd_image(dd_ctx *c, const char *out, dd_progress cb, void *ud)
{
    dd_src *s = c->top;
    FILE *o = u_fopen(out, "wb");
    if (!s || !o) {
        if (o) fclose(o);
        return -1;
    }
    enum { N = 64 };
    static u8 buf[N * 2048];
    u64 pos = 0, bad = 0, run = 0;
    int small = 0;
    for (;;) {
        if (s->size && pos >= s->size) break;
        size_t want = small > 0 ? 2048 : sizeof buf;
        if (small > 0) small--;
        if (s->size && s->size - pos < want) want = (size_t)(s->size - pos);
        i64 g = s->read(s, pos, buf, want);
        if (g > 0) {
            fwrite(buf, 1, (size_t)g, o);
            pos += (u64)g;
            run = 0;
        } else if (g == 0)
            break;
        else { /* bad sector: zero-fill it and move on */
            size_t z = want < 2048 ? want : 2048;
            memset(buf, 0, z);
            fwrite(buf, 1, z, o);
            pos += z;
            bad++;
            run++;
            small = 64; /* probe the damaged area one sector at a time */
            if (!s->size && run > 1000) break;
        }
        if (cb && cb(ud, pos, s->size, "image")) {
            fclose(o);
            return -1;
        }
    }
    fclose(o);
    if (!bad) {
        size_t l = strlen(out);
        if (l > 4 && !strcmp(out + l - 4, ".iso")) mds_write(out, (unsigned long)(pos / 2048));
    }
    return (int)bad;
}

/* ---------- carve ---------- */
static const struct sig {
    const char *ext, *head;
    int hl, hoff;
    const char *foot;
    int fl, extra;
    u64 cap;
    int kind;
} sigs[] = {
    {"jpg", "\xFF\xD8\xFF", 3, 0, "\xFF\xD9", 2, 0, 64u << 20, 0},
    {"png", "\x89PNG\r\n\x1A\n", 8, 0, "IEND", 4, 4, 64u << 20, 0},
    {"gif", "GIF8", 4, 0, "\x00\x3B", 2, 0, 64u << 20, 0}, /* shortcut: weak trailer, may truncate odd GIFs */
    {"pdf", "%PDF-", 5, 0, "%%EOF", 5, 0, 512u << 20, 0},
    {"zip", "PK\x03\x04", 4, 0, "PK\x05\x06", 4, 18, (u64)1 << 30, 0}, /* shortcut: ignores zip comment */
    {"bmp", "BM", 2, 0, NULL, 0, 0, 0, 1},
    {"wav", "RIFF", 4, 0, NULL, 0, 0, 0, 2},
};
static u64 sig_len(dd_src *s, u64 start, const struct sig *g)
{
    if (g->kind == 1 || g->kind == 2) {
        u8 h[16];
        if (!dd_pread(s, start, h, 16)) return 0;
        if (g->kind == 1) {
            u32 l = le32(h + 2);
            return !h[6] && !h[7] && !h[8] && !h[9] && l > 54 && l < (256u << 20) ? l : 0;
        }
        if (memcmp(h + 8, "WAVE", 4) && memcmp(h + 8, "AVI ", 4)) return 0;
        return (u64)le32(h + 4) + 8;
    }
    static u8 buf[1 << 16];
    u64 pos = start;
    size_t keep = 0;
    while (pos - start < g->cap) {
        i64 got = s->read(s, pos + keep, buf + keep, sizeof buf - keep);
        if (got <= 0) return 0;
        size_t n = keep + (size_t)got;
        for (size_t i = 0; i + g->fl <= n; i++)
            if (!memcmp(buf + i, g->foot, g->fl) && pos + i > start) return pos + i + g->fl + g->extra - start;
        keep = (size_t)(g->fl - 1) < n ? (size_t)(g->fl - 1) : n;
        memmove(buf, buf + n - keep, keep);
        pos += n - keep;
    }
    return 0;
}
int dd_carve(dd_ctx *c, const char *outdir, dd_progress cb, void *ud)
{
    dd_src *s = c->top;
    if (!s) return -1;
    static u8 win[1 << 20], tmp[1 << 16];
    MKDIR(outdir);
    int found = 0;
    u64 pos = 0;
    while (!s->size || pos < s->size) {
        i64 g = s->read(s, pos, win, sizeof win);
        if (g <= 0) {
            if (g == 0 || !s->size) break;
            pos += 2048;
            continue;
        } /* skip a bad sector */
        i64 jump = 0;
        for (i64 o = 0; o + 16 <= g && !jump; o += 512) {
            for (size_t k = 0; k < sizeof sigs / sizeof *sigs; k++) {
                const struct sig *sg = &sigs[k];
                if (memcmp(win + o + sg->hoff, sg->head, sg->hl)) continue;
                u64 len = sig_len(s, pos + o, sg);
                if (!len) continue;
                char name[4608];
                const char *ext = sg->ext;
                if (sg->kind == 2 && !memcmp(win + o + 8, "AVI ", 4)) ext = "avi";
                snprintf(name, sizeof name, "%s/f%010llx.%s", outdir, (unsigned long long)(pos + o), ext);
                FILE *f = u_fopen(name, "wb");
                if (!f) continue;
                for (u64 left = len, at = pos + o; left > 0;) {
                    size_t want = left < sizeof tmp ? (size_t)left : sizeof tmp;
                    i64 r = s->read(s, at, tmp, want);
                    if (r <= 0) break;
                    fwrite(tmp, 1, (size_t)r, f);
                    left -= (u64)r;
                    at += (u64)r;
                }
                fclose(f);
                found++;
                jump = (i64)((len + 511) / 512 * 512) + o;
                if (cb && cb(ud, pos, s->size, name)) return -1;
                break;
            }
        }
        if (jump)
            pos += (u64)jump;
        else {
            u64 adv = (u64)g / 512 * 512;
            if (!adv) break;
            pos += adv;
        }
        if (cb && cb(ud, pos, s->size, "scanning")) return -1;
    }
    return found;
}
