/* Lead-in information for a drive (see leadin.h): the CD table of contents and the DVD physical format.
 * The parsers are plain byte work; only the drive access below is per platform. */
#include "leadin.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#ifdef __APPLE__
#include <stdint.h>
#include <IOKit/storage/IOCDTypes.h>
#include <IOKit/storage/IOCDMediaBSDClient.h>
#else
#include <scsi/sg.h>
#endif
#endif

#define TOC_BUF 4096 /* a Full TOC: 4 header bytes and 11 per descriptor, up to ~100 sessions' worth */
#define DVD_BUF 2048
#define MAX_ENT 400

typedef struct {
    int session, adr, ctl, point, pm, ps, pf;
    long lba;
} toc_ent;

static unsigned be16(const unsigned char *p)
{
    return (unsigned)p[0] << 8 | p[1];
}
static unsigned long be32(const unsigned char *p)
{
    return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}
/* minutes:seconds:frames of a sector count (75 frames a second) */
static void fmt_time(char *o, size_t n, long sectors)
{
    long f = sectors < 0 ? 0 : sectors;
    snprintf(o, n, "%02ld:%02ld:%02ld", f / 4500, f / 75 % 60, f % 75);
}
static const char *session_type(int t)
{
    switch (t) {
    case 0x00:
        return "CD-DA / CD-ROM";
    case 0x10:
        return "CD-I";
    case 0x20:
        return "CD-ROM XA";
    default:
        return "unknown type";
    }
}

int leadin_parse_toc(const unsigned char *b, size_t n, leadin_line_fn line, void *ctx)
{
    toc_ent e[MAX_ENT];
    int ne = 0, first, last, tracks = 0;
    size_t len;
    char l[256], t1[32], t2[32];
    if (!b || n < 4) return -1;
    len = be16(b) + 2;
    if (len > n) len = n;
    if (len < 4) return -1;
    first = b[2];
    last = b[3];
    if (first < 1 || last < first) return -1;
    for (size_t off = 4; off + 11 <= len && ne < MAX_ENT; off += 11) {
        const unsigned char *p = b + off;
        toc_ent *t = &e[ne++];
        t->session = p[0];
        t->adr = p[1] >> 4;
        t->ctl = p[1] & 0xF;
        t->point = p[3];
        t->pm = p[8];
        t->ps = p[9];
        t->pf = p[10];
        t->lba = ((long)p[8] * 60 + p[9]) * 75 + p[10] - 150; /* only meaningful for track and lead-out points */
    }
    for (int i = 0; i < ne; i++)
        if (e[i].adr == 1 && e[i].point >= 1 && e[i].point <= 99) tracks++;
    snprintf(l, sizeof l, "Lead-in:  table of contents: %d session%s, %d track%s", last - first + 1,
             last > first ? "s" : "", tracks, tracks == 1 ? "" : "s");
    line(ctx, l);
    for (int s = first; s <= last; s++) {
        toc_ent *a0 = NULL, *a1 = NULL, *a2 = NULL;
        for (int i = 0; i < ne; i++) {
            if (e[i].session != s || e[i].adr != 1) continue;
            if (e[i].point == 0xA0)
                a0 = &e[i];
            else if (e[i].point == 0xA1)
                a1 = &e[i];
            else if (e[i].point == 0xA2)
                a2 = &e[i];
        }
        if (!a0 || !a1 || !a2) {
            snprintf(l, sizeof l, "Session %d:  incomplete (no first, last or lead-out entry)", s);
            line(ctx, l);
            continue;
        }
        fmt_time(t1, sizeof t1, a2->lba);
        snprintf(l, sizeof l, "Session %d:  %s, tracks %d to %d, lead-out at %s (sector %ld)", s, session_type(a0->ps),
                 a0->pm, a1->pm, t1, a2->lba);
        line(ctx, l);
        for (int tr = a0->pm; tr >= 1 && tr <= a1->pm; tr++) {
            toc_ent *cur = NULL, *next = NULL;
            long end = a2->lba;
            for (int i = 0; i < ne; i++) {
                if (e[i].session != s || e[i].adr != 1) continue;
                if (e[i].point == tr) cur = &e[i];
            }
            if (!cur) {
                snprintf(l, sizeof l, "  Track %2d  not in the table of contents", tr);
                line(ctx, l);
                continue;
            }
            for (int u = tr + 1; u <= a1->pm && !next; u++)
                for (int i = 0; i < ne; i++)
                    if (e[i].session == s && e[i].adr == 1 && e[i].point == u) {
                        next = &e[i];
                        break;
                    }
            if (next) end = next->lba;
            fmt_time(t1, sizeof t1, cur->lba);
            fmt_time(t2, sizeof t2, end - cur->lba);
            snprintf(l, sizeof l, "  Track %2d  %-5s  starts %s (sector %ld)  length %s  copy %s  pre-emphasis %s%s",
                     tr, cur->ctl & 0x04 ? "data" : "audio", t1, cur->lba, t2,
                     cur->ctl & 0x02 ? "permitted" : "prohibited", cur->ctl & 0x01 ? "yes" : "no",
                     cur->ctl & 0x08 ? "  4-channel" : "");
            line(ctx, l);
        }
    }
    return 0;
}

static const char *book_name(unsigned book)
{
    switch (book) {
    case 0x0:
        return "DVD-ROM";
    case 0x1:
        return "DVD-RAM";
    case 0x2:
        return "DVD-R";
    case 0x3:
        return "DVD-RW";
    case 0x9:
        return "DVD+RW";
    case 0xA:
        return "DVD+R";
    default:
        return "unknown book";
    }
}

int leadin_parse_dvd(const unsigned char *b, size_t n, leadin_line_fn line, void *ctx)
{
    const unsigned char *d;
    size_t len;
    unsigned book, ver, layers;
    unsigned long start, end, end0;
    char l[256], types[64];
    if (!b || n < 4 + 16) return -1;
    len = be16(b) + 2;
    if (len > n) len = n;
    if (len < 4 + 16) return -1;
    d = b + 4; /* the physical format information follows the 4-byte header */
    book = d[0] >> 4;
    ver = d[0] & 0xF;
    layers = ((d[2] >> 5) & 3) == 1 ? 2 : 1;
    start = be32(d + 4);
    end = be32(d + 8);
    end0 = be32(d + 12);
    if (end < start) return -1;
    types[0] = 0;
    if (d[2] & 0x01) strcat(types, "embossed");
    if (d[2] & 0x02) strcat(types, types[0] ? "/recordable" : "recordable");
    if (d[2] & 0x04) strcat(types, types[0] ? "/rewritable" : "rewritable");
    if (!types[0]) strcpy(types, "no layer type");
    snprintf(l, sizeof l, "Lead-in:  %s, version %u, %s, %u layer%s (%s), %s track path", book_name(book), ver,
             d[1] >> 4 ? "80 mm" : "120 mm", layers, layers > 1 ? "s" : "", types,
             d[2] & 0x10 ? "opposite" : "parallel");
    line(ctx, l);
    snprintf(l, sizeof l, "Data zone: sectors 0x%lX to 0x%lX (%lu sectors, %.2f GB)", start, end, end - start + 1,
             (double)(end - start + 1) * 2048 / 1e9);
    line(ctx, l);
    if (layers == 2) {
        snprintf(l, sizeof l, "Layer 0:  ends at sector 0x%lX", end0);
        line(ctx, l);
    }
    return 0;
}

/* ---- drive access ---- */
static int is_drive(const char *p)
{
#ifdef _WIN32
    return !strncmp(p, "\\\\.\\", 4);
#else
    return !strncmp(p, "/dev/", 5);
#endif
}

#ifdef _WIN32
typedef HANDLE drv_t;
#define DRV_BAD INVALID_HANDLE_VALUE
static drv_t drv_open(const char *p)
{
    return CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}
static void drv_close(drv_t d)
{
    CloseHandle(d);
}
static int drv_cdb(drv_t d, const unsigned char *cdb, int cl, void *buf, long len)
{
    SCSI_PASS_THROUGH_DIRECT s;
    DWORD got;
    memset(&s, 0, sizeof s);
    s.Length = sizeof s;
    s.CdbLength = (UCHAR)cl;
    s.DataIn = SCSI_IOCTL_DATA_IN;
    s.DataTransferLength = (ULONG)len;
    s.TimeOutValue = 30;
    s.DataBuffer = buf;
    memcpy(s.Cdb, cdb, cl);
    return DeviceIoControl(d, IOCTL_SCSI_PASS_THROUGH_DIRECT, &s, sizeof s, &s, sizeof s, &got, NULL) &&
           s.ScsiStatus == 0;
}
#else
typedef int drv_t;
#define DRV_BAD (-1)
static drv_t drv_open(const char *p)
{
    return open(p, O_RDONLY);
}
static void drv_close(drv_t d)
{
    close(d);
}
#ifdef __APPLE__
/* macOS has no SCSI pass-through here; its CD table of contents ioctl gives the same Full TOC */
static int drv_toc(drv_t d, unsigned char *buf, long len)
{
    dk_cd_read_toc_t t;
    memset(&t, 0, sizeof t);
    t.format = 0x02;
    t.bufferLength = (uint16_t)len;
    t.buffer = buf;
    return ioctl(d, DKIOCCDREADTOC, &t) == 0;
}
#else
static int drv_cdb(drv_t d, const unsigned char *cdb, int cl, void *buf, long len)
{
    sg_io_hdr_t h;
    unsigned char sense[32];
    memset(&h, 0, sizeof h);
    h.interface_id = 'S';
    h.cmd_len = (unsigned char)cl;
    h.cmdp = (unsigned char *)cdb;
    h.dxfer_direction = SG_DXFER_FROM_DEV;
    h.dxferp = buf;
    h.dxfer_len = (unsigned)len;
    h.sbp = sense;
    h.mx_sb_len = sizeof sense;
    h.timeout = 30000;
    return ioctl(d, SG_IO, &h) == 0 && h.status == 0 && h.host_status == 0 && h.driver_status == 0;
}
#endif
#endif

/* READ TOC, format 2 (Full TOC), MSF addresses, allocation length len */
static int read_toc(drv_t d, unsigned char *buf, long len)
{
#ifdef __APPLE__
    return drv_toc(d, buf, len);
#else
    unsigned char cdb[10] = {0x43, 0x02, 0x02, 0, 0, 0, 0, (unsigned char)(len >> 8), (unsigned char)len, 0};
    return drv_cdb(d, cdb, 10, buf, len);
#endif
}
/* READ DVD STRUCTURE, format 0x00 (physical), layer 0 */
static int read_dvd(drv_t d, unsigned char *buf, long len)
{
#ifdef __APPLE__
    (void)d;
    (void)buf;
    (void)len;
    return 0;
#else
    unsigned char cdb[12] = {0xAD, 0, 0, 0, 0, 0, 0, 0x00, (unsigned char)(len >> 8), (unsigned char)len, 0, 0};
    return drv_cdb(d, cdb, 12, buf, len);
#endif
}

int leadin_info(const char *path, unsigned long long size, leadin_line_fn line, void *ctx)
{
    unsigned char buf[TOC_BUF];
    drv_t d;
    int r;
    if (!is_drive(path) || !size || size > 8540000000ULL) return -2; /* image files, Blu-ray and larger: not read */
    d = drv_open(path);
    if (d == DRV_BAD) {
        line(ctx, "Lead-in:  the drive could not be opened to read its lead-in");
        return -1;
    }
    memset(buf, 0, sizeof buf);
    if (size <= 900000000ULL) {
        if (!read_toc(d, buf, TOC_BUF)) {
            line(
                ctx,
                "Lead-in:  the drive did not return the table of contents (no disc, or the drive does not support it)");
            r = -1;
        } else if (leadin_parse_toc(buf, TOC_BUF, line, ctx) < 0) {
            line(ctx, "Lead-in:  the table of contents is damaged or missing");
            r = -1;
        } else
            r = 0;
    } else {
        if (!read_dvd(d, buf, DVD_BUF)) {
#ifdef __APPLE__
            line(ctx, "Lead-in:  macOS does not pass the DVD physical format through (use Linux or Windows for it)");
#else
            line(
                ctx,
                "Lead-in:  the drive did not return the DVD physical format (no disc, or the drive does not support it)");
#endif
            r = -1;
        } else if (leadin_parse_dvd(buf, DVD_BUF, line, ctx) < 0) {
            line(ctx, "Lead-in:  the DVD physical format is damaged or missing");
            r = -1;
        } else
            r = 0;
    }
    drv_close(d);
    return r;
}
