/* Self-update from GitHub releases; see updater.h. Plain C for macOS (down to 10.3), Linux and
 * Windows. The network work is done by curl, the unpacking by ditto / tar and the checksum by
 * shasum / sha256sum / certutil, so there is no TLS or archive code in the app. */
#include "updater.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <limits.h>
#endif
#endif

#ifndef APP_VERSION
#define APP_VERSION "0.0.0-dev"
#endif
#define REPO    "quatric/IsoPuzzle"
#define PREFIX  "https://github.com/" REPO "/releases/download/"
#define PAGEPFX "https://github.com/" REPO "/releases/"
#define APIURL  "https://api.github.com/repos/" REPO "/releases/latest"
#define SUMS    "SHA256SUMS.txt"

/* ---- versions and the release JSON ---- */
static int vparse(const char *s, int v[8])
{
    int n = 0;
    if (*s == 'v' || *s == 'V') s++;
    for (;;) {
        if (!isdigit((unsigned char)*s) || n >= 8) return 0;
        v[n++] = atoi(s);
        while (isdigit((unsigned char)*s))
            s++;
        if (*s == '.') {
            s++;
            continue;
        }
        return *s ? 0 : n;
    }
}
int upd_newer(const char *a, const char *b)
{
    int x[8], y[8], nx = vparse(a ? a : "", x), ny = vparse(b ? b : "", y);
    if (!nx || !ny) return 0;
    for (int i = 0; i < (nx > ny ? nx : ny); i++) {
        int p = i < nx ? x[i] : 0, q = i < ny ? y[i] : 0;
        if (p != q) return p > q;
    }
    return 0;
}
/* the string value after "key": at or after from; 0 if there is none or it holds an escape */
static const char *jstr(const char *from, const char *key, char *out, size_t cap)
{
    char k[64];
    const char *p;
    snprintf(k, sizeof k, "\"%s\"", key);
    if (!(p = strstr(from, k))) return NULL;
    p += strlen(k);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p++ != ':') return NULL;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    if (*p++ != '"') return NULL;
    size_t n = 0;
    while (*p && *p != '"') {
        if (*p == '\\' || n + 1 >= cap) return NULL;
        out[n++] = *p++;
    }
    if (*p != '"') return NULL;
    out[n] = 0;
    return p + 1;
}
/* only characters that mean nothing to a shell or to cmd.exe */
static int safe(const char *s)
{
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && !strchr("._-/:+%~", *s)) return 0;
    return 1;
}
int upd_parse(const char *json, const char *asset_name, upd_t *u)
{
    char tag[64], v[480];
    int dummy[8];
    u->tag[0] = u->page[0] = u->asset[0] = u->sums[0] = 0;
    if (!json || !jstr(json, "tag_name", tag, sizeof tag) || !vparse(tag, dummy) || !safe(tag)) return 0;
    snprintf(u->tag, sizeof u->tag, "%s", tag);
    snprintf(u->page, sizeof u->page, PAGEPFX "tag/%s", tag);
    for (const char *p = json; (p = jstr(p, "browser_download_url", v, sizeof v));) {
        const char *base = strrchr(v, '/');
        if (strncmp(v, PREFIX, strlen(PREFIX)) || !safe(v) || !base) continue;
        base++;
        if (asset_name && !strcmp(base, asset_name))
            snprintf(u->asset, sizeof u->asset, "%s", v);
        else if (!strcmp(base, SUMS))
            snprintf(u->sums, sizeof u->sums, "%s", v);
    }
    return 1;
}

/* ---- this build ---- */
const char *upd_asset_name(void)
{
#if defined(__APPLE__)
#ifdef LEGACY_MAC
    return "IsoPuzzle-macos-legacy-ppc-i386-app.zip";
#else
    return "IsoPuzzle-macos-universal-app.zip";
#endif
#elif defined(_WIN32)
#ifdef _WIN64
    return "IsoPuzzle-windows-x86_64.zip";
#else
    return "IsoPuzzle-windows-x86.zip";
#endif
#elif defined(__x86_64__)
    return "IsoPuzzle-linux-x86_64.tar.gz";
#elif defined(__aarch64__)
    return "IsoPuzzle-linux-aarch64.tar.gz";
#else
    return NULL;
#endif
}
#if defined(__APPLE__) && defined(LEGACY_MAC)
#define APP_BUNDLE "IsoPuzzle Legacy.app"
#elif defined(__APPLE__)
#define APP_BUNDLE "IsoPuzzle.app"
#endif

/* ---- running things ---- */
static int shell(const char *cmd)
{ /* exit status, no console window on Windows */
#ifdef _WIN32
    char *line = malloc(strlen(cmd) + 16);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    DWORD rc = 1;
    if (!line) return -1;
    sprintf(line, "cmd.exe /c \"%s\"", cmd);
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessA(NULL, line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &rc);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    free(line);
    return (int)rc;
#else
    return system(cmd);
#endif
}
static void quote(char *out, size_t cap, const char *s)
{
    size_t n = 0;
#ifdef _WIN32
    if (cap < 3) return;
    out[n++] = '"';
    for (; *s && n + 2 < cap; s++)
        if (*s != '"') out[n++] = *s;
    out[n++] = '"';
#else
    if (cap < 3) return;
    out[n++] = '\'';
    for (; *s && n + 6 < cap; s++) {
        if (*s == '\'') {
            memcpy(out + n, "'\\''", 4);
            n += 4;
        } else
            out[n++] = *s;
    }
    out[n++] = '\'';
#endif
    out[n] = 0;
}
#define Q(var, s)                                                                                                      \
    char var[1100];                                                                                                    \
    quote(var, sizeof var, s)
static int fetch(const char *url, const char *dest, int secs, int api)
{
    char cmd[3000];
    Q(u, url);
    Q(d, dest);
    snprintf(cmd, sizeof cmd, "curl -fsSL --connect-timeout 15 --max-time %d -A IsoPuzzle %s-o %s %s%s", secs,
             api ? "-H \"Accept: application/vnd.github+json\" " : "", d, u,
#ifdef _WIN32
             ""
#else
             " >/dev/null 2>&1"
#endif
    );
    return shell(cmd);
}
static char *slurp(const char *path, size_t max)
{
    FILE *f = fopen(path, "rb");
    char *b;
    size_t n;
    if (!f) return NULL;
    b = malloc(max + 1);
    if (!b) {
        fclose(f);
        return NULL;
    }
    n = fread(b, 1, max, f);
    fclose(f);
    b[n] = 0;
    return b;
}
static void rmtree(const char *p)
{
    char cmd[1200];
    Q(q, p);
#ifdef _WIN32
    snprintf(cmd, sizeof cmd, "if exist %s rd /s /q %s", q, q);
#else
    snprintf(cmd, sizeof cmd, "rm -rf %s", q);
#endif
    shell(cmd);
}
static void tmpfile_name(char *out, size_t cap, const char *what)
{
#ifdef _WIN32
    char d[MAX_PATH];
    GetTempPathA(sizeof d, d);
    snprintf(out, cap, "%sisopuzzle-%s-%lu", d, what, (unsigned long)GetCurrentProcessId());
#else
    const char *d = getenv("TMPDIR");
    snprintf(out, cap, "%s%sisopuzzle-%s-%ld", d && *d ? d : "/tmp", d && *d && d[strlen(d) - 1] == '/' ? "" : "/",
             what, (long)getpid());
#endif
}

/* ---- where this program is installed ---- */
#ifdef UPD_TEST
const char *upd_test_exe; /* the test pretends to be installed here */
#endif
static int exe_path(char *out, size_t cap)
{
#ifdef UPD_TEST
    if (upd_test_exe) {
        snprintf(out, cap, "%s", upd_test_exe);
        return 1;
    }
#endif
#if defined(_WIN32)
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)cap);
    return n > 0 && n < cap;
#elif defined(__APPLE__)
    char raw[PATH_MAX];
    uint32_t sz = sizeof raw;
    if (_NSGetExecutablePath(raw, &sz) || !realpath(raw, out)) return 0;
    return 1;
    (void)cap;
#else
    ssize_t n = readlink("/proc/self/exe", out, cap - 1);
    if (n <= 0) return 0;
    out[n] = 0;
    return 1;
#endif
}
/* root: the .app bundle on a Mac, the executable elsewhere; dir: the folder holding it */
static int install_paths(char *root, size_t cap, char *dir, size_t dcap)
{
    char exe[1024], *s;
    if (!exe_path(exe, sizeof exe)) return 0;
#ifdef __APPLE__
    s = strstr(exe, ".app/Contents/MacOS/");
    if (!s) return 0;
    s[4] = 0;
#endif
    if (strlen(exe) >= cap || strchr(exe, '"') || strchr(exe, '\n')) return 0;
    strcpy(root, exe);
    s = strrchr(exe, '/');
#ifdef _WIN32
    {
        char *b = strrchr(exe, '\\');
        if (b && (!s || b > s)) s = b;
    }
#endif
    if (!s || s == exe || (size_t)(s - exe) >= dcap) return 0;
    *s = 0;
    strcpy(dir, exe);
    return 1;
}
int upd_can_install(const upd_t *u)
{
    char root[1024], dir[1024];
    if (!u->asset[0] || !upd_asset_name() || !install_paths(root, sizeof root, dir, sizeof dir)) return 0;
#ifdef _WIN32
    return 1;
#else
    return access(dir, W_OK) == 0 && access(root, W_OK) == 0;
#endif
}

/* ---- threads ---- */
#ifdef _WIN32
#define THREAD_RET DWORD WINAPI
typedef DWORD(WINAPI *thread_fn)(void *);
static void spawn(thread_fn f, void *p)
{
    HANDLE h = CreateThread(NULL, 0, f, p, 0, NULL);
    if (h) CloseHandle(h);
}
#else
#define THREAD_RET void *
static void spawn(void *(*f)(void *), void *p)
{
    pthread_t t;
    if (!pthread_create(&t, NULL, f, p)) pthread_detach(t);
}
#endif
static void finish(upd_t *u, int state)
{
    u->state = state;
    if (u->cb) u->cb(u->ctx);
}

static THREAD_RET check_thread(void *p)
{
    upd_t *u = p;
    char tmp[1100], *json;
    int found = 0;
    tmpfile_name(tmp, sizeof tmp, "release");
    if (!fetch(APIURL, tmp, 30, 1) && (json = slurp(tmp, 1 << 20))) {
        found = upd_parse(json, upd_asset_name(), u) && upd_newer(u->tag, APP_VERSION);
        free(json);
    }
    remove(tmp);
    finish(u, found ? UPD_FOUND : UPD_NONE);
    return 0;
}
void upd_check_async(upd_t *u, void (*cb)(void *), void *ctx)
{
    u->cb = cb;
    u->ctx = ctx;
    u->err[0] = 0;
    if (strstr(APP_VERSION, "dev")) {
        u->state = UPD_NONE;
        return;
    } /* a development build has no release to compare to */
    u->state = UPD_CHECKING;
#ifdef _WIN32
    {
        char exe[1024], old[1100];
        if (exe_path(exe, sizeof exe)) {
            snprintf(old, sizeof old, "%s.old", exe);
            DeleteFileA(old);
        }
    }
#endif
    spawn(check_thread, u);
}

/* ---- download, verify, swap ---- */
static int hex64(const char *s)
{
    int n = 0;
    for (; isxdigit((unsigned char)s[n]); n++)
        ;
    return n == 64;
}
static int read_hash(const char *path, char out[65])
{ /* shasum, sha256sum and certutil output */
    char *t = slurp(path, 8192), *line, *save = NULL;
    int ok = 0;
    if (!t) return 0;
    for (line = t; line && !ok; line = save) {
        char flat[200];
        size_t n = 0;
        save = strchr(line, '\n');
        if (save) *save++ = 0;
        while (*line == ' ')
            line++;
        if (hex64(line)) {
            memcpy(out, line, 64);
            ok = 1;
            break;
        }
        for (const char *c = line; *c && n < sizeof flat - 1; c++)
            if (*c != ' ' && *c != '\r') flat[n++] = *c;
        flat[n] = 0;
        if (n == 64 && hex64(flat)) {
            memcpy(out, flat, 64);
            ok = 1;
        }
    }
    out[ok ? 64 : 0] = 0;
    free(t);
    if (ok)
        for (int i = 0; i < 64; i++)
            out[i] = (char)tolower((unsigned char)out[i]);
    return ok;
}
static int sums_list(const char *sums_path, const char *name, const char *hash)
{ /* 1 if SHA256SUMS lists name with hash */
    char *t = slurp(sums_path, 1 << 16), *line, *save = NULL;
    int ok = 0;
    if (!t) return 0;
    for (line = t; line && !ok; line = save) {
        char *f;
        int i;
        save = strchr(line, '\n');
        if (save) *save++ = 0;
        if (!hex64(line)) continue;
        f = line + 64;
        while (*f == ' ' || *f == '*' || *f == '\t')
            f++;
        for (i = (int)strlen(f); i > 0 && (f[i - 1] == '\r' || f[i - 1] == ' '); i--)
            f[i - 1] = 0;
        for (i = 0; i < 64; i++)
            if (tolower((unsigned char)line[i]) != hash[i]) break;
        if (i == 64 && !strcmp(f, name)) ok = 1;
    }
    free(t);
    return ok;
}
static void winpath(char *s)
{ /* cmd.exe's own tools want backslashes */
#ifdef _WIN32
    for (; *s; s++)
        if (*s == '/') *s = '\\';
#else
    (void)s;
#endif
}
static int fail(upd_t *u, const char *msg)
{
    snprintf(u->err, sizeof u->err, "%s", msg);
    return 0;
}

static int install(upd_t *u)
{
    char root[1024], dir[1024], stage[1200], archive[1500], sumsf[1300], hashf[1300], newdir[1300], staged[1500];
    char cmd[4000], h[65], name[200];
    const char *base;
    if (!upd_can_install(u) || !install_paths(root, sizeof root, dir, sizeof dir))
        return fail(u, "this copy cannot be replaced in place");
    base = strrchr(u->asset, '/') + 1;
    snprintf(name, sizeof name, "%s", base);
    snprintf(stage, sizeof stage, "%s/.IsoPuzzle-update", dir);
    snprintf(archive, sizeof archive, "%s/%s", stage, name);
    snprintf(sumsf, sizeof sumsf, "%s/" SUMS, stage);
    snprintf(hashf, sizeof hashf, "%s/hash.txt", stage);
    snprintf(newdir, sizeof newdir, "%s/new", stage);
    winpath(stage);
    winpath(archive);
    winpath(sumsf);
    winpath(hashf);
    winpath(newdir);
    rmtree(stage);
#ifdef _WIN32
    if (!CreateDirectoryA(stage, NULL) || !CreateDirectoryA(newdir, NULL))
        return fail(u, "cannot create the update folder");
#else
    if (mkdir(stage, 0755) || mkdir(newdir, 0755)) return fail(u, "cannot create the update folder");
#endif
    /* everything is unpacked beside the install first, so a failed step leaves it untouched */
    if (fetch(u->asset, archive, 900, 0)) {
        rmtree(stage);
        return fail(u, "download failed");
    }
    if (u->sums[0] && !fetch(u->sums, sumsf, 60, 0)) {
        Q(a, archive);
        Q(o, hashf);
#if defined(_WIN32)
        snprintf(cmd, sizeof cmd, "certutil -hashfile %s SHA256 > %s", a, o);
#elif defined(__APPLE__)
        snprintf(cmd, sizeof cmd, "shasum -a 256 %s > %s 2>/dev/null", a, o);
#else
        snprintf(cmd, sizeof cmd, "sha256sum %s > %s 2>/dev/null", a, o);
#endif
        if (shell(cmd) || !read_hash(hashf, h) || !sums_list(sumsf, name, h)) {
            rmtree(stage);
            return fail(u, "the download does not match its checksum");
        }
    }
    {
        Q(a, archive);
        Q(n, newdir);
#if defined(__APPLE__)
        snprintf(cmd, sizeof cmd, "ditto -x -k %s %s", a, n);
        snprintf(staged, sizeof staged, "%s/" APP_BUNDLE, newdir);
#elif defined(_WIN32)
        snprintf(cmd, sizeof cmd, "tar -xf %s -C %s", a, n);
        snprintf(staged, sizeof staged, "%s/IsoPuzzle.exe", newdir);
#else
        snprintf(cmd, sizeof cmd, "tar -xzf %s -C %s >/dev/null 2>&1", a, n);
        snprintf(staged, sizeof staged, "%s/linux-%s/IsoPuzzle", newdir,
#ifdef __aarch64__
                 "aarch64"
#else
                 "x86_64"
#endif
        );
#endif
        if (shell(cmd)) {
            rmtree(stage);
            return fail(u, "cannot unpack the download");
        }
    }
    winpath(staged);
    {
        struct stat st;
        if (stat(staged, &st)) {
            rmtree(stage);
            return fail(u, "the download holds no program");
        }
    }
#ifdef _WIN32
    { /* a running .exe can be renamed but not overwritten: move it aside, put the new one in its place */
        char old[1100];
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        snprintf(old, sizeof old, "%s.old", root);
        DeleteFileA(old);
        if (!MoveFileExA(root, old, MOVEFILE_REPLACE_EXISTING)) {
            rmtree(stage);
            return fail(u, "cannot replace the program");
        }
        if (!MoveFileExA(staged, root, MOVEFILE_COPY_ALLOWED)) {
            MoveFileExA(old, root, MOVEFILE_REPLACE_EXISTING);
            rmtree(stage);
            return fail(u, "cannot replace the program");
        }
        rmtree(stage);
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessA(root, NULL, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    }
#else
    { /* once this process has gone: swap, then start the new copy */
        char script[3600];
        Q(r, root);
        Q(s, staged);
        Q(g, stage);
#ifdef __APPLE__
        char old[1100], oldq[1200];
        snprintf(old, sizeof old, "%s.old", root);
        quote(oldq, sizeof oldq, old);
        snprintf(script, sizeof script,
                 "while kill -0 %ld 2>/dev/null; do sleep 1; done; rm -rf %s; "
                 "if mv %s %s && mv %s %s; then rm -rf %s %s; else mv %s %s; fi; open -n %s",
                 (long)getpid(), oldq, r, oldq, s, r, oldq, g, oldq, r, r);
#else
        snprintf(script, sizeof script,
                 "while kill -0 %ld 2>/dev/null; do sleep 1; done; mv -f %s %s && chmod 755 %s; rm -rf %s; exec %s",
                 (long)getpid(), s, r, r, g, r);
#endif
        {
            char sq[3800], run[4000];
            quote(sq, sizeof sq, script);
            snprintf(run, sizeof run, "nohup sh -c %s >/dev/null 2>&1 &", sq);
            shell(run);
        }
    }
#endif
    return 1;
}
static THREAD_RET install_thread(void *p)
{
    upd_t *u = p;
    finish(u, install(u) ? UPD_READY : UPD_FAILED);
    return 0;
}
void upd_install_async(upd_t *u, void (*cb)(void *), void *ctx)
{
    u->cb = cb;
    u->ctx = ctx;
    u->err[0] = 0;
    u->state = UPD_INSTALLING;
    spawn(install_thread, u);
}
void upd_open_page(const char *url)
{
    char cmd[700], q[600];
    if (strncmp(url, PAGEPFX, strlen(PAGEPFX)) || !safe(url)) url = PAGEPFX "latest";
    quote(q, sizeof q, url);
#if defined(__APPLE__)
    snprintf(cmd, sizeof cmd, "open %s", q);
#elif defined(_WIN32)
    snprintf(cmd, sizeof cmd, "start \"\" %s", q);
#else
    snprintf(cmd, sizeof cmd, "xdg-open %s >/dev/null 2>&1 &", q);
#endif
    shell(cmd);
}
