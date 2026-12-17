#include "app_core.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#include <windows.h>
#include <winioctl.h>
#include "aspi.h"
#define SEP '\\'
static int is9x(void)
{
    return (GetVersion() & 0x80000000UL) != 0;
} /* Windows 98 / Me */
static void close_src(int fd)
{
    if (fd < ASPI_FD) close(fd);
}
static void sleep_ms(int ms)
{
    Sleep(ms);
}
static int run(char *const argv[])
{
    return (int)_spawnvp(_P_WAIT, argv[0], (const char *const *)argv);
}
#else
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/cdrom.h>
#include <sys/ioctl.h>
#endif
#define SEP      '/'
#define O_BINARY 0
static void close_src(int fd)
{
    close(fd);
}
static void sleep_ms(int ms)
{
    usleep(ms * 1000);
}
static int run(char *const argv[])
{ /* no shell, and fork+exec works back to Mac OS X 10.3 */
    int st;
    pid_t p = fork();
    if (p == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    if (p < 0) return -1;
    waitpid(p, &st, 0);
    return st;
}
#endif

static void say(app_t *a, const char *fmt, ...)
{
    char b[512];
    va_list v;
    va_start(v, fmt);
    vsnprintf(b, sizeof b, fmt, v);
    va_end(v);
    if (a->on_log) a->on_log(a->ctx, b);
}

static void fwd(void *ctx, const char *m)
{
    app_t *a = ctx;
    if (a->on_log) a->on_log(a->ctx, m);
}

void app_init(app_t *a, void (*on_log)(void *, const char *), void (*on_done)(void *), void *ctx)
{
    memset(a, 0, sizeof *a);
    a->r.out = -1;
    a->on_log = on_log;
    a->on_done = on_done;
    a->ctx = ctx;
}

/* ---- drives and trays ---- */

int app_drives(char (*out)[64], int max)
{
    int n = 0;
#if defined(_WIN32)
    if (is9x()) return aspi_list(out, max, 1);
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26 && n < max; i++) {
        char root[4] = {'A' + i, ':', '\\', 0};
        if ((mask >> i & 1) && GetDriveTypeA(root) == DRIVE_CDROM) {
            char p[8] = {'\\', '\\', '.', '\\', 'A' + i, ':', 0};
            DWORD got;
            HANDLE h = CreateFileA(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE) continue;
            if (DeviceIoControl(h, IOCTL_STORAGE_CHECK_VERIFY, NULL, 0, NULL, 0, &got, NULL))
                snprintf(out[n++], 64, "%c:", 'A' + i); /* succeeds only with a disc in */
            CloseHandle(h);
        }
    }
#elif defined(__APPLE__)
    char line[256];
    FILE *f = popen("drutil status 2>/dev/null", "r");
    if (!f) return 0;
    while (n < max && fgets(line, sizeof line, f)) {
        char *p = strstr(line, "/dev/disk");
        if (p) {
            int k = (int)strcspn(p, " \t\r\n");
            snprintf(out[n++], 64, "%.*s", k, p);
        }
    }
    pclose(f);
#else
    for (int i = 0; i < 8 && n < max; i++) {
        char p[32];
        snprintf(p, sizeof p, "/dev/sr%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK); /* no medium is read here; O_NONBLOCK just asks the drive */
        if (fd < 0) continue;
        if (ioctl(fd, CDROM_DRIVE_STATUS, CDSL_CURRENT) == CDS_DISC_OK) snprintf(out[n++], 64, "%s", p);
        close(fd);
    }
#endif
    return n;
}

int app_disc_event(app_t *a, char out[64])
{
    char cur[8][64];
    int n = app_drives(cur, 8), ev = 0;
    for (int i = 0; i < n && !ev && a->polled; i++) {
        int known = 0;
        for (int j = 0; j < a->nseen; j++)
            known |= !strcmp(cur[i], a->seen[j]);
        if (!known) {
            snprintf(out, 64, "%.63s", cur[i]);
            ev = 1;
        }
    }
    if (!ev && a->polled && n == 0 && a->nseen > 0) {
        snprintf(out, 64, "%.63s", a->seen[0]);
        ev = -1;
    }
    memcpy(a->seen, cur, sizeof cur);
    a->nseen = n;
    a->polled = 1; /* the first call only learns what is there */
    return ev;
}

void app_tray(const char *dev, int eject)
{
#if defined(_WIN32)
    if (aspi_name(dev) || is9x()) {
        aspi_tray(dev, eject);
        return;
    }
    char p[16];
    snprintf(p, sizeof p, "\\\\.\\%c:", dev[0]);
    HANDLE h = CreateFileA(p, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got;
    if (h != INVALID_HANDLE_VALUE) {
        DeviceIoControl(h, eject ? IOCTL_STORAGE_EJECT_MEDIA : IOCTL_STORAGE_LOAD_MEDIA, NULL, 0, NULL, 0, &got, NULL);
        CloseHandle(h);
    }
#elif defined(__APPLE__)
    (void)dev;
    char *ej[] = {"drutil", "tray", "eject", NULL}, *ld[] = {"drutil", "tray", "close", NULL};
    run(eject ? ej : ld);
#else
    char d[64];
    snprintf(d, sizeof d, "%s", dev && *dev ? dev : "/dev/sr0");
    char *ej[] = {"eject", d, NULL}, *ld[] = {"eject", "-t", d, NULL};
    run(eject ? ej : ld);
#endif
}

static void power_off(void)
{
#if defined(_WIN32)
    char *c[] = {"shutdown", "/s", "/t", "10", NULL};
    if (is9x()) {
        ExitWindowsEx(EWX_SHUTDOWN, 0);
        return;
    } /* no shutdown.exe before XP */
#elif defined(__APPLE__)
    char *c[] = {"osascript", "-e", "tell application \"System Events\" to shut down", NULL};
#else
    char *c[] = {"systemctl", "poweroff", NULL};
#endif
    run(c);
}

/* ---- jobs ---- */

static int open_source(app_t *a, char *dev, size_t n)
{
    const char *s = a->source;
#if defined(_WIN32)
    int letter = isalpha((unsigned char)s[0]) && (!s[1] || (s[1] == ':' && !s[2]));
    aspi_set_error("");
    if (aspi_name(s)) {
        snprintf(dev, n, "%s", s);
        return aspi_open(s);
    }
    if (letter && is9x()) {
        snprintf(dev, n, "%s", s);
        aspi_set_error(
            "Windows 98 and Me read discs through ASPI: pick the drive from the Source list (A0:T1:L0 style)");
        return -1;
    }
    if (letter)
        snprintf(dev, n, "\\\\.\\%c:", s[0]);
    else
        snprintf(dev, n, "%s", s);
#elif defined(__APPLE__)
    if (!strncmp(s, "/dev/disk", 9)) { /* the raw node is far faster, and the volume must not be mounted */
        char *um[] = {"diskutil", "unmountDisk", (char *)s, NULL};
        run(um);
        snprintf(dev, n, "/dev/r%s", s + 5);
    } else
        snprintf(dev, n, "%s", s);
#else
    snprintf(dev, n, "%s", s);
#endif
#ifdef _WIN32
    /* sending SCSI commands to a drive needs write access to its handle */
    return open(dev, (a->raw ? _O_RDWR : _O_RDONLY) | O_BINARY);
#else
    return open(dev, O_RDONLY | O_BINARY);
#endif
}

static void job_read(app_t *a)
{
    char dev[1100], why[200], iso[1100], name[64];
    int fd = open_source(a, dev, sizeof dev);
    if (fd < 0) {
        int e = errno;
#ifdef _WIN32
        if (aspi_error()[0]) {
            say(a, "%s", aspi_error());
            return;
        }
#endif
        say(a, "Cannot open %s: %s%s", dev, strerror(e),
            e == EACCES || e == EPERM ? " (reading a disc needs root / administrator rights)" : "");
        return;
    }
    long n = rescue_probe(&a->r, fd, a->raw, why, sizeof why);
    if (n <= 0) {
        say(a, "%s", n < 0 ? why : "The source is empty");
        close_src(fd);
        return;
    }
    rescue_label(&a->r, fd, name, sizeof name);
    snprintf(iso, sizeof iso, "%s%c%s.%s", a->outdir, SEP, name, a->r.ss == SS_RAW ? "bin" : "iso");
    say(a, "Writing %s", iso);
    if (a->r.ss == SS_RAW) say(a, "Raw 2352-byte sectors: writing a .bin and a .cue");
    if (rescue_open(&a->r, iso, n) == 0) rescue_read(&a->r, fd, a->give_up);
    close_src(fd);
}

static void job_merge(app_t *a)
{
    char why[200], iso[1100], name[64] = "recovered";
    int fd = open(a->job_path, O_RDONLY | O_BINARY);
    if (fd < 0) {
        say(a, "Cannot open %s: %s", a->job_path, strerror(errno));
        return;
    }
    long n = rescue_probe(&a->r, fd, a->raw, why, sizeof why);
    if (n > 0) rescue_label(&a->r, fd, name, sizeof name); /* the same disc, so the same name as its dump */
    snprintf(iso, sizeof iso, "%s%c%s.%s", a->outdir, SEP, name, a->r.ss == SS_RAW ? "bin" : "iso");
    if (n > 0 && rescue_open(&a->r, iso, n) == 0) {
        a->r.dev = 0;
        long got = rescue_merge(&a->r, fd);
        say(a, "Imported %ld sectors from %s", got, a->job_path);
    } else if (n <= 0)
        say(a, "%s is empty", a->job_path);
    close(fd);
}

static void worker(app_t *a)
{
    if (a->job)
        job_merge(a);
    else
        job_read(a);
    rescue_close(&a->r);
    a->ended = !a->r.stop && a->r.total > 0;
    if (a->r.total > 0)
        say(a, "%s: %ld of %ld sectors good, %ld needed recovery", a->r.stop ? "Stopped" : "Finished", a->r.good,
            a->r.total, a->r.total - a->r.good);
    if (a->ended && !a->job) {
        struct stat st;
        if (a->eject && !(stat(a->source, &st) == 0 && S_ISREG(st.st_mode))) app_tray(a->source, 1);
        if (a->shutdown) power_off();
    }
    a->busy = 0;
    if (a->on_done) a->on_done(a->ctx);
}

#ifdef _WIN32
typedef struct {
    void (*fn)(app_t *);
    app_t *a;
} tjob;
static unsigned __stdcall tmain(void *p)
{
    tjob j = *(tjob *)p;
    free(p);
    j.fn(j.a);
    return 0;
}
static int spawn(void (*fn)(app_t *), app_t *a)
{
    tjob *j = malloc(sizeof *j);
    uintptr_t h;
    j->fn = fn;
    j->a = a;
    h = _beginthreadex(NULL, 0, tmain, j, 0, NULL);
    if (h)
        CloseHandle((HANDLE)h);
    else
        free(j);
    return h ? 0 : -1;
}
#else
typedef struct {
    void (*fn)(app_t *);
    app_t *a;
} tjob;
static void *tmain(void *p)
{
    tjob j = *(tjob *)p;
    free(p);
    j.fn(j.a);
    return NULL;
}
static int spawn(void (*fn)(app_t *), app_t *a)
{
    pthread_t t;
    tjob *j = malloc(sizeof *j);
    j->fn = fn;
    j->a = a;
    if (pthread_create(&t, NULL, tmain, j)) {
        free(j);
        return -1;
    }
    pthread_detach(t);
    return 0;
}
#endif

static int launch(app_t *a, int job, const char *path)
{
    if (a->busy) return -1;
    rescue_free(&a->r); /* the GUI is not drawing the old map while it calls this */
    a->r.out = -1;
    a->r.stop = 0;
    a->r.verbose = a->verbose;
    a->r.log = fwd;
    a->r.ctx = a;
    a->job = job;
    snprintf(a->job_path, sizeof a->job_path, "%s", path ? path : "");
    a->busy = 1;
    if (spawn(worker, a)) {
        a->busy = 0;
        return -1;
    }
    return 0;
}

int app_start(app_t *a)
{
    if (!a->source[0]) {
        say(a, "Choose a source first");
        return -1;
    }
    return launch(a, 0, NULL);
}
int app_import(app_t *a, const char *file)
{
    return launch(a, 1, file);
}
void app_pause(app_t *a)
{
    a->r.stop = 1;
}

/* A read from a failing disc can block for minutes and cannot be interrupted, so after a short wait
 * the map and cue sheet are saved without it; the image already holds every sector written so far.
 * The worker closes the image itself when the drive finally lets go. */
static void watchdog(app_t *a)
{
    for (int i = 0; i < 40 && a->busy; i++)
        sleep_ms(50);
    if (a->busy) {
        say(a, "The drive is not answering: saved what was recovered so far");
        rescue_flush(&a->r);
    }
}
void app_finish(app_t *a)
{
    if (!a->busy) return;
    a->r.stop = 1;
    say(a, "Finishing now...");
    spawn(watchdog, a);
}
void app_quit(app_t *a)
{
    a->r.stop = 1;
    for (int i = 0; i < 60 && a->busy; i++)
        sleep_ms(50);
    if (a->busy) rescue_flush(&a->r); /* stuck drive: the process exits anyway */
}
