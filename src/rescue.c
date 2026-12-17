#include "rescue.h"
#include "mds.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>
#include "aspi.h"
/* Plain Win32 file calls with the 64-bit offset given to SetFilePointer, so the program also starts on
 * Windows 98 (no SetFilePointerEx there, and older C runtimes lack the _i64 file functions).
 * One worker thread owns each descriptor, so seek+read is as good as pread here. */
static int seek_to(HANDLE h, long long off)
{
    LONG hi = (LONG)(off >> 32);
    return SetFilePointer(h, (LONG)off, &hi, FILE_BEGIN) != INVALID_SET_FILE_POINTER || GetLastError() == NO_ERROR;
}
static long long rd(int fd, void *b, size_t n, long long off)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    DWORD got;
    return seek_to(h, off) && ReadFile(h, b, (DWORD)n, &got, NULL) ? (long long)got : -1;
}
static long long wr(int fd, const void *b, size_t n, long long off)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    DWORD got;
    return seek_to(h, off) && WriteFile(h, b, (DWORD)n, &got, NULL) ? (long long)got : -1;
}
static int grow(int fd, long long size)
{
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    return seek_to(h, size) && SetEndOfFile(h) ? 0 : -1;
}
static long long fsize(int fd)
{
    DWORD hi = 0, lo = GetFileSize((HANDLE)_get_osfhandle(fd), &hi);
    return lo == INVALID_FILE_SIZE && GetLastError() != NO_ERROR ? -1 : ((long long)hi << 32) | lo;
}
/* a SCSI command to the drive; data comes back in buf */
static int scsi(int fd, const unsigned char *cdb, int cl, void *buf, long len)
{
    SCSI_PASS_THROUGH_DIRECT s;
    DWORD got;
    if (fd >= ASPI_FD) return aspi_exec(fd, cdb, cl, buf, len, 1); /* Windows 98 / Me */
    memset(&s, 0, sizeof s);
    s.Length = sizeof s;
    s.CdbLength = (UCHAR)cl;
    s.DataIn = SCSI_IOCTL_DATA_IN;
    s.DataTransferLength = len;
    s.TimeOutValue = 30;
    s.DataBuffer = buf;
    memcpy(s.Cdb, cdb, cl);
    return DeviceIoControl((HANDLE)_get_osfhandle(fd), IOCTL_SCSI_PASS_THROUGH_DIRECT, &s, sizeof s, &s, sizeof s, &got,
                           NULL) &&
           s.ScsiStatus == 0;
}
#else
#define O_BINARY 0
#include <sys/ioctl.h>
#ifdef LEGACY_MAC /* Mac OS X 10.3 may not have pread/pwrite; one thread owns each descriptor */
static long long rd(int fd, void *b, size_t n, long long off)
{
    return lseek(fd, off, SEEK_SET) < 0 ? -1 : read(fd, b, n);
}
static long long wr(int fd, const void *b, size_t n, long long off)
{
    return lseek(fd, off, SEEK_SET) < 0 ? -1 : write(fd, b, n);
}
#else
static long long rd(int fd, void *b, size_t n, long long off)
{
    return pread(fd, b, n, off);
}
static long long wr(int fd, const void *b, size_t n, long long off)
{
    return pwrite(fd, b, n, off);
}
#endif
static int grow(int fd, long long size)
{
    return ftruncate(fd, size);
}
static long long fsize(int fd)
{
    struct stat st;
    return fstat(fd, &st) ? -1 : (long long)st.st_size;
}
#ifdef __APPLE__
#include <sys/disk.h>
#include <IOKit/storage/IOCDTypes.h>
#include <IOKit/storage/IOCDMediaBSDClient.h>
#else
#include <linux/fs.h>
#include <scsi/sg.h>
static int scsi(int fd, const unsigned char *cdb, int cl, void *buf, long len)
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
    return ioctl(fd, SG_IO, &h) == 0 && h.status == 0 && h.host_status == 0 && h.driver_status == 0;
}
#endif
#endif

static void say(rescue_t *r, const char *fmt, ...)
{
    char b[512];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (r->log) r->log(r->ctx, b);
}

/* Verbose mode logs every sector. A disc has millions, so the lines are collected and handed to
 * log in batches (every 64 lines, after each chunk, at once for a failure), one message per batch. */
static void vflush(rescue_t *r)
{
    if (!r->vlen) return;
    r->vbuf[r->vlen - 1] = 0; /* the last newline */
    if (r->log) r->log(r->ctx, r->vbuf);
    r->vlen = r->vcount = 0;
}
static void vsay(rescue_t *r, int urgent, const char *fmt, ...)
{
    char l[96];
    va_list a;
    int n;
    va_start(a, fmt);
    n = vsnprintf(l, sizeof l, fmt, a);
    va_end(a);
    if (n >= (int)sizeof l) n = (int)sizeof l - 1;
    if (r->vlen + n + 2 > (int)sizeof r->vbuf) vflush(r);
    memcpy(r->vbuf + r->vlen, l, n);
    r->vlen += n;
    r->vbuf[r->vlen++] = '\n';
    if (urgent || ++r->vcount >= 64) vflush(r);
}

/* One raw 2352-byte sector run from a drive. Untested on real discs here: see the README. */
static int cd_read(int fd, long lba, long cnt, unsigned char *b)
{
#ifdef __APPLE__
    static int
        cdda; /* shortcut: if the drive refuses the all-areas read, use the CD-DA user area for the rest of the run */
    for (int tries = 0; tries < 2; tries++) {
        dk_cd_read_t c;
        memset(&c, 0, sizeof c);
        c.offset = (uint64_t)lba * SS_RAW;
        c.buffer = b;
        c.bufferLength = (uint32_t)(cnt * SS_RAW);
        c.sectorArea = cdda ? kCDSectorAreaUser
                            : (kCDSectorAreaSync | kCDSectorAreaHeader | kCDSectorAreaSubHeader | kCDSectorAreaUser |
                               kCDSectorAreaAuxiliary);
        c.sectorType = cdda ? kCDSectorTypeCDDA : kCDSectorTypeUnknown;
        if (ioctl(fd, DKIOCCDREAD, &c) == 0) return 1;
        if (cdda || errno != EINVAL) return 0;
        cdda = 1;
    }
    return 0;
#else
    /* READ CD: any sector type, sync + headers + user data + EDC/ECC = 2352 bytes */
    unsigned char cdb[12] = {0xBE,
                             0,
                             (unsigned char)(lba >> 24),
                             (unsigned char)(lba >> 16),
                             (unsigned char)(lba >> 8),
                             (unsigned char)lba,
                             (unsigned char)(cnt >> 16),
                             (unsigned char)(cnt >> 8),
                             (unsigned char)cnt,
                             0xF8,
                             0,
                             0};
    return scsi(fd, cdb, 12, b, cnt * SS_RAW);
#endif
}

long rescue_probe(rescue_t *r, int fd, int raw, char *why, size_t n)
{
    r->raw = raw;
    r->dev = 0;
    r->ss = raw ? SS_RAW : SS_DATA;
#ifdef _WIN32
    unsigned char cap[8], cdb[10] = {0x25};
    GET_LENGTH_INFORMATION li;
    DWORD got;
    r->chunk = raw || fd >= ASPI_FD ? 16 : 64; /* ASPI layers on old Windows take small transfers */
    if ((raw || fd >= ASPI_FD) && scsi(fd, cdb, 10, cap, 8)) {
        r->dev = 1;
        return (((long)cap[0] << 24) | (cap[1] << 16) | (cap[2] << 8) | cap[3]) + 1;
    }
    if (fd >= ASPI_FD) {
        snprintf(why, n, "the drive did not answer READ CAPACITY (is a disc in it?)");
        return -1;
    }
    if (DeviceIoControl((HANDLE)_get_osfhandle(fd), IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &li, sizeof li, &got, NULL)) {
        r->dev = 1;
        return (long)(li.Length.QuadPart / SS_DATA);
    }
    return (long)(fsize(fd) / r->ss); /* an image file */
#else
    struct stat st;
    fstat(fd, &st);
    r->chunk = raw ? 16 : 64;
    if (S_ISREG(st.st_mode)) return st.st_size / r->ss;
    r->dev = 1;
#ifdef __APPLE__
    uint32_t bs = 0;
    uint64_t bc = 0;
    if (ioctl(fd, DKIOCGETBLOCKSIZE, &bs) || ioctl(fd, DKIOCGETBLOCKCOUNT, &bc)) {
        snprintf(why, n, "cannot get the disc size: %s", strerror(errno));
        return -1;
    }
    if (bs == SS_RAW) {
        r->raw = 1;
        r->ss = SS_RAW;
        r->chunk = 16;
    } /* the drive calls it an audio / raw disc */
    else if (bs != SS_DATA) {
        snprintf(why, n, "sector size %u is not supported", bs);
        return -1;
    }
    return (long)bc;
#else
    if (raw) {
        unsigned char cap[8], cdb[10] = {0x25};
        if (!scsi(fd, cdb, 10, cap, 8)) {
            snprintf(why, n, "cannot get the disc size (READ CAPACITY failed)");
            return -1;
        }
        return (((long)cap[0] << 24) | (cap[1] << 16) | (cap[2] << 8) | cap[3]) + 1;
    }
    uint64_t bytes = 0;
    if (ioctl(fd, BLKGETSIZE64, &bytes)) {
        snprintf(why, n, "cannot get the disc size: %s", strerror(errno));
        return -1;
    }
    return (long)(bytes / SS_DATA);
#endif
#endif
}

static void save(rescue_t *r)
{
    FILE *f = fopen(r->map_path, "wb");
    if (!f) return;
    fwrite(r->map, 1, r->total, f);
    fclose(f);
    r->saved = time(NULL);
}

int rescue_open(rescue_t *r, const char *iso, long n)
{
    struct stat st;
    FILE *f;
    snprintf(r->iso, sizeof r->iso, "%s", iso);
    snprintf(r->map_path, sizeof r->map_path, "%s.map", iso);
    r->out = open(iso, O_RDWR | O_CREAT | O_BINARY, 0644);
    if (r->out < 0) {
        say(r, "Cannot create %s: %s", iso, strerror(errno));
        return -1;
    }
    long long cur = fsize(r->out);
    if (cur > 0 && cur != (long long)n * r->ss) {
        say(r, "%s exists with a different size; move it away or pick another folder", iso);
        close(r->out);
        r->out = -1;
        return -1;
    }
    if (grow(r->out, (long long)n * r->ss)) { /* unread sectors read back as zeros */
        say(r,
            "Cannot make %s %lld MB long: the disk is full, or its file system does not allow a file that big (FAT32 stops at 4 GB)",
            iso, (long long)n * r->ss >> 20);
        close(r->out);
        r->out = -1;
        return -1;
    }
    r->map = calloc(n, 1);
    r->good = r->bad = 0;
    if (stat(r->map_path, &st) == 0 && st.st_size == n && (f = fopen(r->map_path, "rb"))) {
        if (fread(r->map, 1, n, f) != (size_t)n) memset(r->map, 0, n);
        fclose(f);
    }
    for (long i = 0; i < n; i++) {
        r->good += r->map[i] == 1;
        r->bad += r->map[i] == 2;
    }
    r->total = n;
    r->saved = time(NULL);
    return 0;
}

static void mark(rescue_t *r, long k, int v)
{
    r->good -= r->map[k] == 1;
    r->bad -= r->map[k] == 2;
    r->map[k] = v;
    r->good += v == 1;
    r->bad += v == 2;
}

static int put(rescue_t *r, long i, long c, const unsigned char *b)
{
    if (wr(r->out, b, c * r->ss, (long long)i * r->ss) != (long long)c * r->ss) {
        say(r, "Write failed: %s", strerror(errno));
        r->stop = 1;
        return 0;
    }
    for (long k = i; k < i + c; k++)
        mark(r, k, 1);
    return 1;
}

#ifdef _WIN32
/* READ(10) for a data disc through ASPI */
static int cd_read10(int fd, long lba, long cnt, unsigned char *b)
{
    unsigned char cdb[10] = {0x28,
                             0,
                             (unsigned char)(lba >> 24),
                             (unsigned char)(lba >> 16),
                             (unsigned char)(lba >> 8),
                             (unsigned char)lba,
                             0,
                             (unsigned char)(cnt >> 8),
                             (unsigned char)cnt,
                             0};
    return scsi(fd, cdb, 10, b, cnt * SS_DATA);
}
#endif

static int get(rescue_t *r, int fd, long i, long c, unsigned char *b)
{
#ifdef _WIN32
    if (fd >= ASPI_FD && !r->raw) return cd_read10(fd, i, c, b);
#endif
    if (r->raw && r->dev) return cd_read(fd, i, c, b);
    return rd(fd, b, c * r->ss, (long long)i * r->ss) == (long long)c * r->ss;
}

void rescue_label(rescue_t *r, int fd, char *out, size_t n)
{
    unsigned char *b = malloc(r->ss);
    int off = 0, k = 0;
    char l[33];
    snprintf(out, n, "recovered");
    if (!b) return;
    if (!get(r, fd, 16, 1, b)) goto done;
    if (r->ss == SS_RAW) { /* sync, header, then mode 1 data at 16 or mode 2 form 1 data at 24 */
        if (b[0] || b[1] != 0xFF || b[11]) goto done;
        off = b[15] == 2 ? 24 : 16;
    }
    if (memcmp(b + off + 1, "CD001", 5)) goto done;
    for (int i = 0; i < 32; i++)
        l[i] = (char)b[off + 40 + i];
    l[32] = 0;
    for (int i = 31; i >= 0 && l[i] == ' '; i--)
        l[i] = 0;
    for (int i = 0; l[i] && k < 32; i++) {
        unsigned char c = (unsigned char)l[i];
        if (c >= 128 || !(isalnum(c) || c == '-' || c == '.')) c = '_';
        if (!(k == 0 && c == '.')) l[k++] = (char)c; /* never a hidden file */
    }
    l[k] = 0;
    if (k) snprintf(out, n, "%s", l);
done:
    free(b);
}

static void tick(rescue_t *r)
{
    if (time(NULL) - r->saved >= 10) save(r);
}

int rescue_read(rescue_t *r, int fd, int giveup)
{
    unsigned char *buf = malloc((size_t)r->chunk * r->ss);
    long n = r->total;
    say(r, "Reading %ld sectors of %d bytes (%ld MB)", n, r->ss, n * r->ss >> 20);
    for (long i = 0; i < n && !r->stop; i += r->chunk) {
        long c = n - i < r->chunk ? n - i : r->chunk;
        int todo = 0;
        for (long k = i; k < i + c; k++)
            todo |= r->map[k] == 0;
        if (todo && get(r, fd, i, c, buf)) {
            if (put(r, i, c, buf) && r->verbose)
                for (long k = i; k < i + c; k++)
                    vsay(r, 0, "Sector %ld: OK", k);
        } else if (todo && r->verbose)
            vsay(r, 1, "Sectors %ld-%ld: read failed, trying them one by one later", i, i + c - 1);
        vflush(r);
        tick(r);
    }
    for (int pass = 1; !r->stop && r->good < n; pass++) {
        if (giveup && pass > giveup) {
            say(r, "Giving up after %d passes", giveup);
            break;
        }
        say(r, "Pass %d: %ld sectors left", pass, n - r->good); /* each pass ends with vflush below */
        for (long k = 0; k < n && !r->stop; k++) {
            if (r->map[k] == 1) continue;
            if (get(r, fd, k, 1, buf)) {
                if (put(r, k, 1, buf) && r->verbose) vsay(r, 0, "Sector %ld: OK", k);
            } else {
                mark(r, k, 2);
                if (r->verbose) vsay(r, 1, "Sector %ld: unreadable", k);
            }
            tick(r);
        }
        vflush(r);
    }
    vflush(r);
    free(buf);
    return !r->stop;
}

long rescue_merge(rescue_t *r, int fd)
{
    unsigned char *b = malloc(r->ss);
    long got = 0;
    for (long k = 0; k < r->total && !r->stop; k++) {
        if (r->map[k] == 1 || rd(fd, b, r->ss, (long long)k * r->ss) != r->ss) continue;
        /* shortcut: a zero sector counts as missing, because other tools write zeros
         * for what they could not read; a real all-zero sector is just re-read from the disc */
        for (int i = 0; i < r->ss; i++)
            if (b[i]) {
                got += put(r, k, 1, b);
                break;
            }
    }
    free(b);
    return got;
}

/* shortcut: one track for the whole disc. A multi-track Audio CD or VCD plays as one long track
 * from this cue sheet; split it with any cue tool once the data is safe. */
static void cue(rescue_t *r)
{
    unsigned char h[16] = {0};
    const char *type = "AUDIO", *base = strrchr(r->iso, '/');
    if (!base) base = strrchr(r->iso, '\\');
    base = base ? base + 1 : r->iso;
    if (r->map[0] == 1 && rd(r->out, h, 16, 0) == 16 && h[0] == 0 && h[11] == 0 && h[1] == 0xFF)
        type = h[15] == 1 ? "MODE1/2352" : "MODE2/2352"; /* sync pattern: a data or video track */
    char p[1100];
    snprintf(p, sizeof p, "%.*s.cue", (int)(strlen(r->iso) - (strlen(r->iso) > 4 ? 4 : 0)), r->iso);
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "FILE \"%s\" BINARY\n  TRACK 01 %s\n    INDEX 01 00:00:00\n", base, type);
    fclose(f);
}

void rescue_flush(rescue_t *r)
{
    if (r->out < 0 || !r->map) return;
    save(r);
    if (r->ss == SS_RAW)
        cue(r);
    else if (r->total > 0 && r->bad == 0 && r->good == r->total)
        mds_write(r->iso, (unsigned long)r->total); /* a complete disc: the Alcohol descriptor too */
}

void rescue_close(rescue_t *r)
{
    if (r->out < 0 || !r->map) return;
    rescue_flush(r);
    close(r->out);
    r->out = -1;
}

void rescue_free(rescue_t *r)
{
    free(r->map);
    r->map = NULL;
    r->total = r->good = r->bad = 0;
}
