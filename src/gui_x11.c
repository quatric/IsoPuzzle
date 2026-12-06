/* IsoPuzzle for Linux: plain Xlib (libX11 only, no toolkit), same layout as the other windows.
 * Text fields take typed text (Tab moves between them); there is no clipboard or file dialog. */
#include "app_core.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { LD = 1, EJ, IMPORT, START, PAUSE, FINISH, EXIT, CLEAR, LOGP, LOGM, GIVEP, GIVEM, CHANGE_UNUSED };
typedef struct { int x, y, w, h; const char *t; int id; } btn_t;
static const btn_t btns[] = {
    { 22, 68, 34, 24, "Ld", LD }, { 60, 68, 34, 24, "Ej", EJ }, { 212, 68, 80, 24, "Import", IMPORT },
    { 22, 172, 58, 24, "Start", START }, { 84, 172, 58, 24, "Pause", PAUSE }, { 146, 172, 82, 24, "Finish Now", FINISH }, { 232, 172, 68, 24, "Exit", EXIT },
    { 325, 212, 18, 18, "+", LOGP }, { 325, 232, 18, 18, "-", LOGM }, { 405, 218, 58, 22, "Clear", CLEAR },
    { 325, 276, 18, 18, "+", GIVEP }, { 325, 296, 18, 18, "-", GIVEM },
};
enum { F_SRC, F_IMP, F_DIR, NF };
static struct { int x, y, w, h; char t[1024]; } fld[NF] = {
    { 22, 34, 270, 24, "" }, { 98, 68, 110, 24, "" }, { 22, 118, 270, 20, "" },
};
static struct { int x, y; const char *t; int on; } chk[] = {
    { 22, 142, "Audio / VCD / SVCD (raw 2352)", 0 }, { 325, 340, "Eject", 0 }, { 325, 362, "Shutdown", 0 },
};

static app_t core;
static Display *dpy; static Window win; static GC gc; static XFontStruct *fs;
static unsigned long white, black, grey, red, green, yellow, light;
static int focus = -1, verbose, give, quit;

#define NL 10
#define LW 46
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char lines[300][LW + 1]; static int nlines;
static volatile int done_flag;

static void on_log(void *c, const char *m) {
    (void)c; pthread_mutex_lock(&mu);
    for (const char *p = m; ; ) {   /* a message may hold several lines (verbose mode sends batches) */
        size_t len = strcspn(p, "\n");
        for (size_t i = 0; i < len || i == 0; i += LW) { snprintf(lines[nlines % 300], LW + 1, "%.*s", (int)(len - i < LW ? len - i : LW), p + i); nlines++; if (i + LW >= len) break; }
        if (!p[len]) break;
        p += len + 1;
    }
    pthread_mutex_unlock(&mu);
}
static void on_done(void *c) { (void)c; done_flag = 1; }

static unsigned long color(const char *name) {
    XColor c, e; XAllocNamedColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)), name, &c, &e); return c.pixel;
}
static void text(int x, int y, const char *s) { XSetForeground(dpy, gc, black); XDrawString(dpy, win, gc, x, y, s, (int)strlen(s)); }
static void box(int x, int y, int w, int h, unsigned long fill) {
    XSetForeground(dpy, gc, fill); XFillRectangle(dpy, win, gc, x, y, w, h);
    XSetForeground(dpy, gc, black); XDrawRectangle(dpy, win, gc, x, y, w - 1, h - 1);
}
static void group(int x, int y, int w, int h, const char *t) {
    XSetForeground(dpy, gc, 0x808080); XDrawRectangle(dpy, win, gc, x, y + 6, w, h - 6);
    XSetForeground(dpy, gc, grey); XFillRectangle(dpy, win, gc, x + 6, y, (int)strlen(t) * fs->max_bounds.width + 6, 14);
    text(x + 9, y + 11, t);
}

static void draw(void) {
    char t[128]; int cw = fs->max_bounds.width, asc = fs->ascent;
    XSetForeground(dpy, gc, grey); XFillRectangle(dpy, win, gc, 0, 0, 480, 400);
    group(10, 6, 290, 96, "Source"); group(10, 108, 290, 52, ""); group(315, 6, 155, 180, "Progress");
    group(315, 192, 155, 58, "Log Window"); group(315, 256, 155, 58, "Give Up On Failure"); group(315, 320, 155, 70, "On Completion");
    for (int i = 0; i < NF; i++) {
        box(fld[i].x, fld[i].y, fld[i].w, fld[i].h, white);
        int cap = (fld[i].w - 8) / cw, len = (int)strlen(fld[i].t);
        snprintf(t, sizeof t, "%s%s", len > cap ? fld[i].t + len - cap + 1 : fld[i].t, focus == i ? "_" : "");
        text(fld[i].x + 4, fld[i].y + fld[i].h / 2 + asc / 2, t);
    }
    for (size_t i = 0; i < sizeof btns / sizeof *btns; i++) {
        int off = (btns[i].id == START && core.busy) || ((btns[i].id == PAUSE || btns[i].id == FINISH) && !core.busy);
        box(btns[i].x, btns[i].y, btns[i].w, btns[i].h, off ? 0xB0B0B0 : light);
        int tw = (int)strlen(btns[i].t) * cw;
        text(btns[i].x + (btns[i].w - tw) / 2, btns[i].y + btns[i].h / 2 + asc / 2, btns[i].t);
    }
    for (size_t i = 0; i < sizeof chk / sizeof *chk; i++) {
        box(chk[i].x, chk[i].y, 14, 14, white);
        if (chk[i].on) { XDrawLine(dpy, win, gc, chk[i].x + 2, chk[i].y + 2, chk[i].x + 11, chk[i].y + 11); XDrawLine(dpy, win, gc, chk[i].x + 11, chk[i].y + 2, chk[i].x + 2, chk[i].y + 11); }
        text(chk[i].x + 20, chk[i].y + 12, chk[i].t);
    }
    text(350, 226, verbose ? "Verbose" : "Normal");
    if (give) snprintf(t, sizeof t, "After %d passes", give); else snprintf(t, sizeof t, "Never");
    text(350, 290, t);

    double pct = core.r.total ? 100.0 * core.r.good / core.r.total : 0;
    box(10, 203, 290, 10, white); XSetForeground(dpy, gc, 0x2060D0); XFillRectangle(dpy, win, gc, 11, 204, (int)(288 * pct / 100), 8);
    if (core.r.total) {
        snprintf(t, sizeof t, "Remaining: %ld of %ld sectors", core.r.total - core.r.good, core.r.total); text(10, 225, t);
        snprintf(t, sizeof t, "Unreadable: %ld", core.r.bad); text(10, 237, t);
    }
    snprintf(t, sizeof t, "IsoPuzzle - %.1f%% (%ld unreadable)", pct, core.r.bad);
    XStoreName(dpy, win, t);

    box(10, 244, 290, 146, white);
    pthread_mutex_lock(&mu);
    for (int i = 0; i < NL; i++) {
        int n = nlines - NL + i;
        if (n >= 0) text(14, 259 + i * 14, lines[n % 300]);
    }
    pthread_mutex_unlock(&mu);

    box(323, 24, 139, 154, white);
    rescue_t *r = &core.r;
    if (r->map && r->total > 0) {
        int cell = 5, cols = 139 / cell, n = cols * (154 / cell);
        for (int c = 0; c < n; c++) {
            long a = (long)((double)c * r->total / n), b = (long)((double)(c + 1) * r->total / n), g = 0, bad = 0;
            if (b <= a) b = a + 1;
            if (b > r->total) b = r->total;
            if (a >= r->total) break;
            for (long i = a; i < b; i++) { g += r->map[i] == 1; bad += r->map[i] == 2; }
            XSetForeground(dpy, gc, bad ? red : g == b - a ? green : g ? yellow : 0xC8C8C8);
            XFillRectangle(dpy, win, gc, 323 + (c % cols) * cell, 24 + (c / cols) * cell, cell - 1, cell - 1);
        }
    }
    XFlush(dpy);
}

static void take(void) {
    snprintf(core.source, sizeof core.source, "%s", fld[F_SRC].t);
    snprintf(core.outdir, sizeof core.outdir, "%s", fld[F_DIR].t);
    core.give_up = give; core.verbose = verbose;
    core.raw = chk[0].on; core.eject = chk[1].on; core.shutdown = chk[2].on;
}

static void act(int id) {
    switch (id) {
    case LD: case EJ: {
        char d[8][64];
        if (id == EJ) app_tray(fld[F_SRC].t, 1); else app_tray(fld[F_SRC].t, 0);
        if (app_drives(d, 8) && !fld[F_SRC].t[0]) snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", d[0]);
        break;
    }
    case IMPORT: take(); app_import(&core, fld[F_IMP].t); break;
    case START: take(); app_start(&core); break;
    case PAUSE: app_pause(&core); break;
    case FINISH: app_finish(&core); break;
    case EXIT: quit = 1; break;
    case CLEAR: pthread_mutex_lock(&mu); nlines = 0; pthread_mutex_unlock(&mu); break;
    case LOGP: verbose = 1; break;
    case LOGM: verbose = 0; break;
    case GIVEP: if (give < 20) give++; break;
    case GIVEM: if (give > 0) give--; break;
    }
}

static int inside(int px, int py, int x, int y, int w, int h) { return px >= x && px < x + w && py >= y && py < y + h; }

int main(int argc, char **argv) {
    dpy = XOpenDisplay(NULL);
    if (!dpy) { fprintf(stderr, "IsoPuzzle needs an X11 display (DISPLAY is not set or the server is not reachable)\n"); return 1; }
    int scr = DefaultScreen(dpy);
    fs = XLoadQueryFont(dpy, "fixed");
    if (!fs) { fprintf(stderr, "no 'fixed' font\n"); return 1; }
    white = WhitePixel(dpy, scr); black = BlackPixel(dpy, scr);
    grey = color("#D4D0C8"); light = color("#E8E6E0"); red = color("#DC1E1E"); green = color("#1EB432"); yellow = color("#F0DC28");
    win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, 480, 400, 0, black, grey);
    XSizeHints *h = XAllocSizeHints(); h->flags = PMinSize | PMaxSize; h->min_width = h->max_width = 480; h->min_height = h->max_height = 400;
    XSetWMNormalHints(dpy, win, h);
    XSelectInput(dpy, win, ExposureMask | ButtonPressMask | KeyPressMask);
    Atom del = XInternAtom(dpy, "WM_DELETE_WINDOW", False); XSetWMProtocols(dpy, win, &del, 1);
    gc = XCreateGC(dpy, win, 0, NULL); XSetFont(dpy, gc, fs->fid);
    XMapWindow(dpy, win);

    app_init(&core, on_log, on_done, NULL);
    const char *home = getenv("HOME");
    snprintf(fld[F_DIR].t, sizeof fld[F_DIR].t, "%s", home ? home : ".");
    char d[8][64]; if (app_drives(d, 8)) snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", d[0]);
    if (argc > 1) {   /* IsoPuzzle <source> [folder] starts reading at once */
        snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", argv[1]);
        if (argc > 2) snprintf(fld[F_DIR].t, sizeof fld[F_DIR].t, "%s", argv[2]);
        act(START);
    }

    { char dd[64]; app_disc_event(&core, dd); }   /* learn which discs are in already */
    time_t polled = time(NULL);
    while (!quit) {
        if (!core.busy && time(NULL) - polled >= 2) {   /* a disc was put in or taken out */
            char dd[64], t[100]; int ev = app_disc_event(&core, dd);
            polled = time(NULL);
            if (ev > 0) { snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", dd); snprintf(t, sizeof t, "Disc inserted: %s", dd); on_log(NULL, t); }
            else if (ev < 0) on_log(NULL, "Disc removed");
        }
        while (XPending(dpy)) {
            XEvent e; XNextEvent(dpy, &e);
            if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del) quit = 1;
            else if (e.type == ButtonPress) {
                int x = e.xbutton.x, y = e.xbutton.y; focus = -1;
                for (int i = 0; i < NF; i++) if (inside(x, y, fld[i].x, fld[i].y, fld[i].w, fld[i].h)) focus = i;
                for (size_t i = 0; i < sizeof btns / sizeof *btns; i++) if (inside(x, y, btns[i].x, btns[i].y, btns[i].w, btns[i].h)) act(btns[i].id);
                for (size_t i = 0; i < sizeof chk / sizeof *chk; i++) if (inside(x, y, chk[i].x, chk[i].y, 14, 14)) chk[i].on = !chk[i].on;
            } else if (e.type == KeyPress && focus >= 0) {
                char b[16]; KeySym k; int n = XLookupString(&e.xkey, b, sizeof b, &k, NULL), len = (int)strlen(fld[focus].t);
                if (k == XK_BackSpace) { if (len) fld[focus].t[len - 1] = 0; }
                else if (k == XK_Tab) focus = (focus + 1) % NF;
                else if (n == 1 && (unsigned char)b[0] >= 32 && len < (int)sizeof fld[focus].t - 1) { fld[focus].t[len] = b[0]; fld[focus].t[len + 1] = 0; }
            }
        }
        if (done_flag) done_flag = 0;
        draw();
        usleep(core.busy ? 100000 : 50000);
    }
    app_quit(&core);
    return 0;
}
