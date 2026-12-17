/* IsoPuzzle for Linux: plain Xlib (libX11 only, no toolkit), same layout as the other windows.
 * Text fields take typed text (Tab moves between them); there is no clipboard or file dialog. */
#include "app_core.h"
#include "dd.h"
#include "dvdtools.h"
#include "updater.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { LD = 1, EJ, IMPORT, START, PAUSE, FINISH, EXIT, CLEAR, LOGP, LOGM, GIVEP, GIVEM, CHANGE_UNUSED };
typedef struct {
    int x, y, w, h;
    const char *t;
    int id;
} btn_t;
static const btn_t btns[] = {
    {22, 68, 34, 24, "Ld", LD},         {60, 68, 34, 24, "Ej", EJ},        {212, 68, 80, 24, "Import", IMPORT},
    {22, 172, 58, 24, "Start", START},  {84, 172, 58, 24, "Pause", PAUSE}, {146, 172, 82, 24, "Finish Now", FINISH},
    {232, 172, 68, 24, "Exit", EXIT},   {325, 212, 18, 18, "+", LOGP},     {325, 232, 18, 18, "-", LOGM},
    {405, 218, 58, 22, "Clear", CLEAR}, {325, 276, 18, 18, "+", GIVEP},    {325, 296, 18, 18, "-", GIVEM},
};
enum { F_SRC, F_IMP, F_DIR, NF };
static struct {
    int x, y, w, h;
    char t[1024];
} fld[NF] = {
    {22, 34, 270, 24, ""},
    {98, 68, 110, 24, ""},
    {22, 118, 270, 20, ""},
};
static struct {
    int x, y;
    const char *t;
    int on;
} chk[] = {
    {22, 142, "Audio / VCD / SVCD (raw 2352)", 0},
    {325, 340, "Eject", 0},
    {325, 362, "Shutdown", 0},
};

static app_t core;
static Display *dpy;
static Window win, topw, rwin, bwin, twin;
static GC gc;
static XFontStruct *fs;
static unsigned long white, black, grey, red, green, yellow, light;
static int focus = -1, verbose, give, quit, tab;
static upd_t upd;
#define TABH 24

#define NL   10
#define LW   46
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static char lines[300][LW + 1];
static int nlines;
static volatile int done_flag;

static void on_log(void *c, const char *m)
{
    (void)c;
    pthread_mutex_lock(&mu);
    for (const char *p = m;;) { /* a message may hold several lines (verbose mode sends batches) */
        size_t len = strcspn(p, "\n");
        for (size_t i = 0; i < len || i == 0; i += LW) {
            snprintf(lines[nlines % 300], LW + 1, "%.*s", (int)(len - i < LW ? len - i : LW), p + i);
            nlines++;
            if (i + LW >= len) break;
        }
        if (!p[len]) break;
        p += len + 1;
    }
    pthread_mutex_unlock(&mu);
}
static void on_done(void *c)
{
    (void)c;
    done_flag = 1;
}

static unsigned long color(const char *name)
{
    XColor c, e;
    XAllocNamedColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)), name, &c, &e);
    return c.pixel;
}
static void text(int x, int y, const char *s)
{
    XSetForeground(dpy, gc, black);
    XDrawString(dpy, win, gc, x, y, s, (int)strlen(s));
}
static void box(int x, int y, int w, int h, unsigned long fill)
{
    XSetForeground(dpy, gc, fill);
    XFillRectangle(dpy, win, gc, x, y, w, h);
    XSetForeground(dpy, gc, black);
    XDrawRectangle(dpy, win, gc, x, y, w - 1, h - 1);
}
static void group(int x, int y, int w, int h, const char *t)
{
    XSetForeground(dpy, gc, 0x808080);
    XDrawRectangle(dpy, win, gc, x, y + 6, w, h - 6);
    XSetForeground(dpy, gc, grey);
    XFillRectangle(dpy, win, gc, x + 6, y, (int)strlen(t) * fs->max_bounds.width + 6, 14);
    text(x + 9, y + 11, t);
}

static void draw_rescue(void)
{
    char t[128];
    int cw = fs->max_bounds.width, asc = fs->ascent;
    XSetForeground(dpy, gc, grey);
    XFillRectangle(dpy, win, gc, 0, 0, 480, 400);
    group(10, 6, 290, 96, "Source");
    group(10, 108, 290, 52, "");
    group(315, 6, 155, 180, "Progress");
    group(315, 192, 155, 58, "Log Window");
    group(315, 256, 155, 58, "Give Up On Failure");
    group(315, 320, 155, 70, "On Completion");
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
        if (chk[i].on) {
            XDrawLine(dpy, win, gc, chk[i].x + 2, chk[i].y + 2, chk[i].x + 11, chk[i].y + 11);
            XDrawLine(dpy, win, gc, chk[i].x + 11, chk[i].y + 2, chk[i].x + 2, chk[i].y + 11);
        }
        text(chk[i].x + 20, chk[i].y + 12, chk[i].t);
    }
    text(350, 226, verbose ? "Verbose" : "Normal");
    if (give)
        snprintf(t, sizeof t, "After %d passes", give);
    else
        snprintf(t, sizeof t, "Never");
    text(350, 290, t);

    double pct = core.r.total ? 100.0 * core.r.good / core.r.total : 0;
    box(10, 203, 290, 10, white);
    XSetForeground(dpy, gc, 0x2060D0);
    XFillRectangle(dpy, win, gc, 11, 204, (int)(288 * pct / 100), 8);
    if (core.r.total) {
        snprintf(t, sizeof t, "Remaining: %ld of %ld sectors", core.r.total - core.r.good, core.r.total);
        text(10, 225, t);
        snprintf(t, sizeof t, "Unreadable: %ld", core.r.bad);
        text(10, 237, t);
    }
    snprintf(t, sizeof t, "IsoPuzzle - %.1f%% (%ld unreadable)", pct, core.r.bad);
    XStoreName(dpy, topw, t);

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
            for (long i = a; i < b; i++) {
                g += r->map[i] == 1;
                bad += r->map[i] == 2;
            }
            XSetForeground(dpy, gc, bad ? red : g == b - a ? green : g ? yellow : 0xC8C8C8);
            XFillRectangle(dpy, win, gc, 323 + (c % cols) * cell, 24 + (c / cols) * cell, cell - 1, cell - 1);
        }
    }
    XFlush(dpy);
}

/* ---- the Browse tab: look inside a disc, image or device, pull files out, image it, scan for lost files ---- */
#define ROWH 16
enum { B_OPEN = 1, B_EXTRACT, B_IMAGE, B_CARVE, B_CANCEL, NB = 5 };
static const btn_t bbtn[NB] = {
    {334, 8, 60, 24, "Open", B_OPEN},          {10, 328, 80, 24, "Extract", B_EXTRACT},
    {96, 328, 100, 24, "Save Image", B_IMAGE}, {202, 328, 120, 24, "Scan Lost", B_CARVE},
    {408, 328, 62, 24, "Cancel", B_CANCEL},
};
static struct {
    int x, y, w, h;
    char t[1024];
} bfld[2] = {{10, 8, 318, 24, ""}, {70, 36, 400, 24, ""}};
static int bfocus = -1, bsel, bscroll;
static dd_ctx *ddc;
static char bstatus[300] = "Type a disc image, drive or device path and press Open. Save to is where results go.";
static volatile int bbusy, bcancel, bdone, bresult;
static struct {
    volatile u64 done, total;
    char what[200];
} bprog;
static struct {
    int op;
    dd_node *node;
    char dst[2048];
} bjob;
typedef struct {
    dd_node *n;
    int depth;
} row_t;
static row_t *rows;
static int nrows, caprows;
static void add_rows(dd_node *p, int depth)
{
    for (dd_node *k = p->child; k; k = k->next) {
        if (nrows == caprows) {
            caprows = caprows ? caprows * 2 : 256;
            rows = realloc(rows, caprows * sizeof *rows);
        }
        rows[nrows].n = k;
        rows[nrows].depth = depth;
        nrows++;
        if (k->isdir && k->ui && k->loaded) add_rows(k, depth + 1);
    }
}
static void rebuild(void)
{
    nrows = 0;
    if (ddc) add_rows(&ddc->root, 0);
    if (bsel >= nrows) bsel = nrows - 1;
    if (bsel < 0) bsel = 0;
}
static int bprogress_cb(void *ud, u64 done, u64 total, const char *what)
{
    (void)ud;
    bprog.done = done;
    bprog.total = total;
    snprintf(bprog.what, sizeof bprog.what, "%s", what ? what : "");
    return bcancel;
}
static void bopen(void)
{
    char err[256];
    if (bbusy || !bfld[0].t[0]) return;
    dd_ctx *c = dd_open(bfld[0].t, err, sizeof err);
    if (!c) {
        snprintf(bstatus, sizeof bstatus, "Cannot open: %s", err);
        return;
    }
    dd_close(ddc);
    ddc = c;
    bsel = bscroll = 0;
    c->root.ui = 1;
    for (dd_node *k = c->root.child; k; k = k->next) {
        dd_expand(k);
        k->ui = 1;
    }
    snprintf(bstatus, sizeof bstatus, "%s", c->info);
    rebuild();
}
static void *bworker(void *p)
{
    int r = -1;
    (void)p;
    if (bjob.op == B_EXTRACT)
        r = dd_extract(bjob.node, bjob.dst, bprogress_cb, NULL);
    else if (bjob.op == B_IMAGE)
        r = dd_image(ddc, bjob.dst, bprogress_cb, NULL);
    else {
        r = dd_carve(ddc, bjob.dst, bprogress_cb, NULL);
        if (r >= 0) r = 0;
    }
    bresult = r;
    bdone = 1;
    return NULL;
}
static void bstart(int op)
{
    pthread_t t;
    const char *dir = bfld[1].t[0] ? bfld[1].t : ".";
    char dst[2048];
    if (bbusy || !ddc) return;
    mkdir(dir, 0755);
    if (op == B_IMAGE)
        snprintf(dst, sizeof dst, "%s/disc.iso", dir);
    else if (op == B_CARVE) {
        snprintf(dst, sizeof dst, "%s/lost-files", dir);
        mkdir(dst, 0755);
    } else
        snprintf(dst, sizeof dst, "%s", dir);
    bjob.op = op;
    snprintf(bjob.dst, sizeof bjob.dst, "%s", dst);
    bjob.node = op == B_EXTRACT && bsel >= 0 && bsel < nrows ? rows[bsel].n : &ddc->root;
    memset((void *)&bprog, 0, sizeof bprog);
    bcancel = 0;
    bdone = 0;
    bbusy = 1;
    if (pthread_create(&t, NULL, bworker, NULL)) {
        bbusy = 0;
        snprintf(bstatus, sizeof bstatus, "Cannot start the worker thread");
        return;
    }
    pthread_detach(t);
}
static void btoggle(int i)
{
    if (i < 0 || i >= nrows || !rows[i].n->isdir || bbusy) return;
    dd_node *n = rows[i].n;
    if (!n->ui) {
        dd_expand(n);
        n->ui = 1;
    } else
        n->ui = 0;
    rebuild();
}
#define BVIS 15
static void bscroll_to_sel(void)
{
    if (bsel < bscroll) bscroll = bsel;
    if (bsel >= bscroll + BVIS) bscroll = bsel - BVIS + 1;
    if (bscroll < 0) bscroll = 0;
}
static void draw_browse(void)
{
    char t[300];
    int cw = fs->max_bounds.width, asc = fs->ascent;
    XSetForeground(dpy, gc, grey);
    XFillRectangle(dpy, win, gc, 0, 0, 480, 400);
    text(10, 53, "Save to:");
    for (int i = 0; i < 2; i++) {
        box(bfld[i].x, bfld[i].y, bfld[i].w, bfld[i].h, white);
        int cap = (bfld[i].w - 8) / cw, len = (int)strlen(bfld[i].t);
        snprintf(t, sizeof t, "%s%s", len > cap ? bfld[i].t + len - cap + 1 : bfld[i].t, bfocus == i ? "_" : "");
        text(bfld[i].x + 4, bfld[i].y + bfld[i].h / 2 + asc / 2, t);
    }
    box(10, 66, 460, 254, white);
    for (int r = 0; r < BVIS && r + bscroll < nrows; r++) {
        int i = r + bscroll, y = 67 + r * ROWH;
        dd_node *n = rows[i].n;
        char h[32];
        if (i == bsel) {
            XSetForeground(dpy, gc, 0xBCD6FA);
            XFillRectangle(dpy, win, gc, 11, y, 448, ROWH);
        }
        int x = 16 + rows[i].depth * 14;
        if (n->isdir) text(x, y + 12, n->ui && n->loaded ? "v" : ">");
        snprintf(t, sizeof t, "%.58s", n->name);
        text(x + 12, y + 12, t);
        if (!n->isdir) {
            const char *sz = dd_human(n->size, h);
            text(458 - (int)strlen(sz) * cw, y + 12, sz);
        }
    }
    if (nrows > BVIS) { /* a thin scroll bar */
        int th = 254 * BVIS / nrows;
        if (th < 12) th = 12;
        XSetForeground(dpy, gc, 0xB0B0B0);
        XFillRectangle(dpy, win, gc, 462, 67 + (254 - 2 - th) * bscroll / (nrows - BVIS), 6, th);
    }
    for (int i = 0; i < NB; i++) {
        int off = i == 4 ? !bbusy : (bbusy || (i > 0 && !ddc));
        box(bbtn[i].x, bbtn[i].y, bbtn[i].w, bbtn[i].h, off ? 0xB0B0B0 : light);
        text(bbtn[i].x + (bbtn[i].w - (int)strlen(bbtn[i].t) * cw) / 2, bbtn[i].y + bbtn[i].h / 2 + asc / 2, bbtn[i].t);
    }
    box(10, 360, 460, 10, white);
    if (bbusy && bprog.total) {
        XSetForeground(dpy, gc, 0x2060D0);
        XFillRectangle(dpy, win, gc, 11, 361, (int)(458 * bprog.done / bprog.total), 8);
    }
    snprintf(t, sizeof t, "%.64s", bbusy && bprog.what[0] ? bprog.what : bstatus);
    text(10, 386, t);
}
static void bkey(KeySym k, const char *b, int n)
{
    if (bfocus >= 0) {
        int len = (int)strlen(bfld[bfocus].t);
        if (k == XK_BackSpace) {
            if (len) bfld[bfocus].t[len - 1] = 0;
        } else if (k == XK_Tab)
            bfocus = (bfocus + 1) % 2;
        else if (k == XK_Return) {
            if (bfocus == 0) bopen();
            bfocus = -1;
        } else if (k == XK_Escape)
            bfocus = -1;
        else if (n == 1 && (unsigned char)b[0] >= 32 && len < (int)sizeof bfld[bfocus].t - 1) {
            bfld[bfocus].t[len] = b[0];
            bfld[bfocus].t[len + 1] = 0;
        }
        return;
    }
    switch (k) {
    case XK_Up:
        if (bsel > 0) bsel--;
        break;
    case XK_Down:
        if (bsel < nrows - 1) bsel++;
        break;
    case XK_Prior:
        bsel -= BVIS;
        if (bsel < 0) bsel = 0;
        break;
    case XK_Next:
        bsel += BVIS;
        if (bsel > nrows - 1) bsel = nrows - 1;
        break;
    case XK_Home:
        bsel = 0;
        break;
    case XK_End:
        bsel = nrows - 1;
        break;
    case XK_Right:
        if (bsel < nrows && rows[bsel].n->isdir && !rows[bsel].n->ui) btoggle(bsel);
        break;
    case XK_Left:
        if (bsel < nrows && rows[bsel].n->isdir && rows[bsel].n->ui) btoggle(bsel);
        break;
    case XK_Return:
        btoggle(bsel);
        break;
    }
    bscroll_to_sel();
}
static int inside(int px, int py, int x, int y, int w, int h);
static void bclick(XButtonEvent *e)
{
    int x = e->x, y = e->y;
    static unsigned long last_t;
    static int last_r = -1;
    if (e->button == 4) {
        bscroll -= 3;
        if (bscroll < 0) bscroll = 0;
        return;
    }
    if (e->button == 5) {
        if (bscroll < nrows - BVIS) bscroll += 3;
        return;
    }
    if (e->button != 1) return;
    bfocus = -1;
    for (int i = 0; i < 2; i++)
        if (inside(x, y, bfld[i].x, bfld[i].y, bfld[i].w, bfld[i].h)) bfocus = i;
    for (int i = 0; i < NB; i++)
        if (inside(x, y, bbtn[i].x, bbtn[i].y, bbtn[i].w, bbtn[i].h)) {
            if (bbtn[i].id == B_CANCEL)
                bcancel = 1;
            else if (bbtn[i].id == B_OPEN)
                bopen();
            else
                bstart(bbtn[i].id);
            return;
        }
    if (inside(x, y, 10, 66, 450, 254)) {
        int r = (y - 67) / ROWH + bscroll;
        if (r < 0 || r >= nrows) return;
        bsel = r;
        if (x < 16 + rows[r].depth * 14 + 12 || (last_r == r && e->time - last_t < 400)) btoggle(r);
        last_r = r;
        last_t = e->time;
    }
}

/* ---- the Disc Tools tab: disc info, verify, DVD-Video titles, title / file copy, burn an image ---- */
enum { T_SRC, T_IMG, T_DIR, T_TITLE, T_DRIVE, T_OPTS, NT };
static struct {
    int x, y, w, h;
    char t[1024];
} tfld[NT] = {
    {64, 8, 406, 24, ""},  {64, 36, 406, 24, ""},  {64, 64, 406, 24, ""},
    {44, 92, 40, 24, "1"}, {180, 92, 110, 24, ""}, {64, 180, 296, 24, "mds retries=3 verify"},
};
static const btn_t tbtn[8] = {
    {10, 124, 78, 24, "Disc Info", DT_INFO},
    {92, 124, 64, 24, "Verify", DT_VERIFY},
    {160, 124, 84, 24, "List Titles", DT_TITLES},
    {248, 124, 70, 24, "Rip Title", DT_RIP},
    {322, 124, 80, 24, "Copy Files", DT_COPY},
    {10, 152, 84, 24, "Burn Image", DT_BURN},
    {98, 152, 62, 24, "Cancel", 99},
    {366, 180, 100, 24, "Read to ISO", DT_READ},
};
static int tfocus = -1, tsplit, tcss = 1, tskip = 1, tscroll, tarm;
static dt_job tjob;
static volatile int tbusy, tdone;
static char tstatus[200];
#define TLW 64
#define TNL 10
static pthread_mutex_t tmu = PTHREAD_MUTEX_INITIALIZER;
static char tlines[500][TLW + 1];
static int ntl;
static void tools_log(void *c, const char *m)
{
    (void)c;
    pthread_mutex_lock(&tmu);
    for (const char *p = m;;) {
        size_t len = strcspn(p, "\n");
        for (size_t i = 0; i < len || i == 0; i += TLW) {
            snprintf(tlines[ntl % 500], TLW + 1, "%.*s", (int)(len - i < TLW ? len - i : TLW), p + i);
            ntl++;
            if (i + TLW >= len) break;
        }
        if (!p[len]) break;
        p += len + 1;
    }
    pthread_mutex_unlock(&tmu);
}
static void *tworker(void *p)
{
    (void)p;
    dt_run(&tjob);
    tdone = 1;
    return NULL;
}
static void tools_go(int op)
{
    pthread_t t;
    if (tbusy || bbusy || core.busy) {
        tools_log(NULL, "Another job is running: wait for it to finish.");
        return;
    }
    if (op == DT_BURN && !tarm) {
        tarm = 1;
        snprintf(tstatus, sizeof tstatus, "Click Burn Image again to write the disc (it cannot be erased)");
        return;
    }
    tarm = 0;
    tstatus[0] = 0;
    memset(&tjob, 0, sizeof tjob);
    tjob.op = op;
    tjob.log = tools_log;
    snprintf(tjob.src, sizeof tjob.src, "%s", tfld[T_SRC].t);
    snprintf(tjob.image, sizeof tjob.image, "%s", tfld[T_IMG].t);
    snprintf(tjob.dir, sizeof tjob.dir, "%s", tfld[T_DIR].t);
    snprintf(tjob.drive, sizeof tjob.drive, "%s", tfld[T_DRIVE].t);
    snprintf(tjob.opts, sizeof tjob.opts, "%s", tfld[T_OPTS].t);
    tjob.title = atoi(tfld[T_TITLE].t);
    tjob.split = tsplit;
    tjob.decrypt = tcss;
    tjob.skipbad = tskip;
    tdone = 0;
    tbusy = 1;
    tscroll = 0;
    if (pthread_create(&t, NULL, tworker, NULL)) {
        tbusy = 0;
        tools_log(NULL, "Cannot start the worker thread");
        return;
    }
    pthread_detach(t);
}
static void draw_tools(void)
{
    char t[300];
    int cw = fs->max_bounds.width, asc = fs->ascent;
    XSetForeground(dpy, gc, grey);
    XFillRectangle(dpy, win, gc, 0, 0, 480, 400);
    text(10, 25, "Source");
    text(10, 53, "Image");
    text(10, 81, "Folder");
    text(10, 109, "Title");
    text(96, 109, "Burn drive");
    text(10, 197, "Options");
    for (int i = 0; i < NT; i++) {
        box(tfld[i].x, tfld[i].y, tfld[i].w, tfld[i].h, white);
        int cap = (tfld[i].w - 8) / cw, len = (int)strlen(tfld[i].t);
        snprintf(t, sizeof t, "%s%s", len > cap ? tfld[i].t + len - cap + 1 : tfld[i].t, tfocus == i ? "_" : "");
        text(tfld[i].x + 4, tfld[i].y + tfld[i].h / 2 + asc / 2, t);
    }
    box(300, 96, 14, 14, white);
    if (tsplit) {
        XDrawLine(dpy, win, gc, 302, 98, 311, 107);
        XDrawLine(dpy, win, gc, 311, 98, 302, 107);
    }
    text(320, 107, "Split >4 GB");
    box(170, 157, 14, 14, white);
    if (tcss) {
        XDrawLine(dpy, win, gc, 172, 159, 181, 168);
        XDrawLine(dpy, win, gc, 181, 159, 172, 168);
    }
    text(190, 168, "Decrypt (libdvdcss)");
    box(336, 157, 14, 14, white);
    if (tskip) {
        XDrawLine(dpy, win, gc, 338, 159, 347, 168);
        XDrawLine(dpy, win, gc, 347, 159, 338, 168);
    }
    text(356, 168, "Skip ARccOS");
    for (int i = 0; i < 8; i++) {
        int off = tbtn[i].id == 99 ? !tbusy : tbusy;
        box(tbtn[i].x, tbtn[i].y, tbtn[i].w, tbtn[i].h, off ? 0xB0B0B0 : light);
        text(tbtn[i].x + (tbtn[i].w - (int)strlen(tbtn[i].t) * cw) / 2, tbtn[i].y + tbtn[i].h / 2 + asc / 2, tbtn[i].t);
    }
    box(10, 212, 460, 10, white);
    if (tbusy && tjob.total) {
        XSetForeground(dpy, gc, 0x2060D0);
        XFillRectangle(dpy, win, gc, 11, 213, (int)(458 * tjob.done / tjob.total), 8);
    }
    snprintf(t, sizeof t, "%.64s", tbusy && tjob.what[0] ? tjob.what : tstatus);
    text(10, 236, t);
    box(10, 242, 460, 148, white);
    pthread_mutex_lock(&tmu);
    for (int i = 0; i < TNL; i++) {
        int n = ntl - TNL - tscroll + i;
        if (n >= 0 && n < ntl && ntl - n <= 500) text(14, 257 + i * 14, tlines[n % 500]);
    }
    pthread_mutex_unlock(&tmu);
}
static void tkey(KeySym k, const char *b, int n)
{
    if (tfocus < 0) return;
    int len = (int)strlen(tfld[tfocus].t);
    if (k == XK_BackSpace) {
        if (len) tfld[tfocus].t[len - 1] = 0;
    } else if (k == XK_Tab)
        tfocus = (tfocus + 1) % NT;
    else if (k == XK_Return || k == XK_Escape)
        tfocus = -1;
    else if (n == 1 && (unsigned char)b[0] >= 32 && len < (int)sizeof tfld[tfocus].t - 1) {
        tfld[tfocus].t[len] = b[0];
        tfld[tfocus].t[len + 1] = 0;
    }
}
static void tclick(XButtonEvent *e)
{
    int x = e->x, y = e->y, was = tarm;
    if (e->button == 4) {
        if (tscroll < ntl - TNL) tscroll++;
        return;
    }
    if (e->button == 5) {
        if (tscroll > 0) tscroll--;
        return;
    }
    if (e->button != 1) return;
    tarm = 0;
    tfocus = -1;
    for (int i = 0; i < NT; i++)
        if (inside(x, y, tfld[i].x, tfld[i].y, tfld[i].w, tfld[i].h)) tfocus = i;
    if (inside(x, y, 300, 96, 14, 14)) tsplit = !tsplit;
    if (inside(x, y, 170, 157, 14, 14)) tcss = !tcss;
    if (inside(x, y, 336, 157, 14, 14)) tskip = !tskip;
    for (int i = 0; i < 8; i++)
        if (inside(x, y, tbtn[i].x, tbtn[i].y, tbtn[i].w, tbtn[i].h)) {
            if (tbtn[i].id == 99)
                tjob.cancel = 1;
            else if (!tbusy) {
                tarm = was;
                tools_go(tbtn[i].id);
            }
            return;
        }
}

/* ---- tabs and the update banner (drawn on the top window, above both pages) ---- */
static void draw_tabs(void)
{
    static const char *const names[3] = {"Rescue", "Browse", "Disc Tools"};
    int cw = fs->max_bounds.width;
    XSetForeground(dpy, gc, grey);
    XFillRectangle(dpy, win, gc, 0, 0, 480, TABH);
    for (int i = 0; i < 3; i++) {
        int x = 6 + i * 86;
        XSetForeground(dpy, gc, i == tab ? light : grey);
        XFillRectangle(dpy, win, gc, x, 2, 82, TABH - 2);
        XSetForeground(dpy, gc, black);
        XDrawRectangle(dpy, win, gc, x, 2, 81, TABH - 3);
        text(x + (82 - (int)strlen(names[i]) * cw) / 2, 17, names[i]);
    }
    char t[100] = "";
    switch (upd.state) {
    case UPD_FOUND:
        snprintf(t, sizeof t, "%s out: click to %s", upd.tag, upd_can_install(&upd) ? "update" : "get it");
        break;
    case UPD_INSTALLING:
        snprintf(t, sizeof t, "Updating...");
        break;
    case UPD_FAILED:
        snprintf(t, sizeof t, "Update failed: click");
        break;
    }
    if (t[0]) {
        int w = (int)strlen(t) * cw;
        text(474 - w, 17, t);
    }
}
static void update_click(void)
{
    if (upd.state == UPD_FOUND) {
        if (core.busy || bbusy || tbusy) return;
        if (upd_can_install(&upd))
            upd_install_async(&upd, NULL, NULL);
        else {
            upd_open_page(upd.page);
            upd.state = UPD_NONE;
        }
    } else if (upd.state == UPD_FAILED) {
        upd_open_page(upd.page);
        upd.state = UPD_NONE;
    }
}
static void draw(void)
{
    win = topw;
    draw_tabs();
    if (tab == 0) {
        win = rwin;
        draw_rescue();
    } else if (tab == 1) {
        win = bwin;
        draw_browse();
    } else {
        win = twin;
        draw_tools();
    }
    win = topw;
    XFlush(dpy);
}

static void take(void)
{
    snprintf(core.source, sizeof core.source, "%s", fld[F_SRC].t);
    snprintf(core.outdir, sizeof core.outdir, "%s", fld[F_DIR].t);
    core.give_up = give;
    core.verbose = verbose;
    core.raw = chk[0].on;
    core.eject = chk[1].on;
    core.shutdown = chk[2].on;
}

static void act(int id)
{
    switch (id) {
    case LD:
    case EJ: {
        char d[8][64];
        if (id == EJ)
            app_tray(fld[F_SRC].t, 1);
        else
            app_tray(fld[F_SRC].t, 0);
        if (app_drives(d, 8) && !fld[F_SRC].t[0]) snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", d[0]);
        break;
    }
    case IMPORT:
        take();
        app_import(&core, fld[F_IMP].t);
        break;
    case START:
        take();
        app_start(&core);
        break;
    case PAUSE:
        app_pause(&core);
        break;
    case FINISH:
        app_finish(&core);
        break;
    case EXIT:
        quit = 1;
        break;
    case CLEAR:
        pthread_mutex_lock(&mu);
        nlines = 0;
        pthread_mutex_unlock(&mu);
        break;
    case LOGP:
        verbose = 1;
        break;
    case LOGM:
        verbose = 0;
        break;
    case GIVEP:
        if (give < 20) give++;
        break;
    case GIVEM:
        if (give > 0) give--;
        break;
    }
}

static int inside(int px, int py, int x, int y, int w, int h)
{
    return px >= x && px < x + w && py >= y && py < y + h;
}

int main(int argc, char **argv)
{
    dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "IsoPuzzle needs an X11 display (DISPLAY is not set or the server is not reachable)\n");
        return 1;
    }
    int scr = DefaultScreen(dpy);
    fs = XLoadQueryFont(dpy, "fixed");
    if (!fs) {
        fprintf(stderr, "no 'fixed' font\n");
        return 1;
    }
    white = WhitePixel(dpy, scr);
    black = BlackPixel(dpy, scr);
    grey = color("#D4D0C8");
    light = color("#E8E6E0");
    red = color("#DC1E1E");
    green = color("#1EB432");
    yellow = color("#F0DC28");
    topw = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, 480, 400 + TABH, 0, black, grey);
    XSizeHints *h = XAllocSizeHints();
    h->flags = PMinSize | PMaxSize;
    h->min_width = h->max_width = 480;
    h->min_height = h->max_height = 400 + TABH;
    XSetWMNormalHints(dpy, topw, h);
    rwin = XCreateSimpleWindow(dpy, topw, 0, TABH, 480, 400, 0, black, grey);
    bwin = XCreateSimpleWindow(dpy, topw, 0, TABH, 480, 400, 0, black, grey);
    twin = XCreateSimpleWindow(dpy, topw, 0, TABH, 480, 400, 0, black, grey);
    win = topw;
    XSelectInput(dpy, topw, ExposureMask | ButtonPressMask | KeyPressMask);
    XSelectInput(dpy, rwin, ExposureMask | ButtonPressMask | KeyPressMask);
    XSelectInput(dpy, bwin, ExposureMask | ButtonPressMask | KeyPressMask);
    XSelectInput(dpy, twin, ExposureMask | ButtonPressMask | KeyPressMask);
    Atom del = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, topw, &del, 1);
    gc = XCreateGC(dpy, topw, 0, NULL);
    XSetFont(dpy, gc, fs->fid);
    XMapWindow(dpy, rwin);
    XMapWindow(dpy, topw);

    app_init(&core, on_log, on_done, NULL);
    const char *home = getenv("HOME");
    snprintf(fld[F_DIR].t, sizeof fld[F_DIR].t, "%s", home ? home : ".");
    char d[8][64];
    if (app_drives(d, 8)) {
        snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", d[0]);
        snprintf(bfld[0].t, sizeof bfld[0].t, "%s", d[0]);
    }
    snprintf(bfld[1].t, sizeof bfld[1].t, "%s", fld[F_DIR].t);
    snprintf(tfld[T_DIR].t, sizeof tfld[T_DIR].t, "%s", fld[F_DIR].t);
    snprintf(tfld[T_SRC].t, sizeof tfld[T_SRC].t, "%s", bfld[0].t);
    upd_check_async(&upd, NULL, NULL);
    if (argc > 1) { /* IsoPuzzle <source> [folder] starts reading at once */
        snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", argv[1]);
        if (argc > 2) snprintf(fld[F_DIR].t, sizeof fld[F_DIR].t, "%s", argv[2]);
        act(START);
    }

    {
        char dd[64];
        app_disc_event(&core, dd);
    } /* learn which discs are in already */
    time_t polled = time(NULL);
    while (!quit) {
        if (!core.busy && time(NULL) - polled >= 2) { /* a disc was put in or taken out */
            char dd[64], t[100];
            int ev = app_disc_event(&core, dd);
            polled = time(NULL);
            if (ev > 0) {
                snprintf(fld[F_SRC].t, sizeof fld[F_SRC].t, "%s", dd);
                snprintf(t, sizeof t, "Disc inserted: %s", dd);
                on_log(NULL, t);
            } else if (ev < 0)
                on_log(NULL, "Disc removed");
        }
        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == ClientMessage && (Atom)e.xclient.data.l[0] == del)
                quit = 1;
            else if (e.type == ButtonPress && e.xbutton.window == topw) {
                int x = e.xbutton.x, y = e.xbutton.y;
                if (y < TABH && x >= 6 && x < 264 && e.xbutton.button == 1) {
                    int nt = (x - 6) / 86;
                    Window pages[3] = {rwin, bwin, twin};
                    if (nt != tab) {
                        XUnmapWindow(dpy, pages[tab]);
                        XMapWindow(dpy, pages[nt]);
                        tab = nt;
                    }
                } else if (y < TABH && x >= 270)
                    update_click();
            } else if (e.type == ButtonPress && e.xbutton.window == bwin)
                bclick(&e.xbutton);
            else if (e.type == ButtonPress && e.xbutton.window == twin)
                tclick(&e.xbutton);
            else if (e.type == ButtonPress) {
                int x = e.xbutton.x, y = e.xbutton.y;
                focus = -1;
                for (int i = 0; i < NF; i++)
                    if (inside(x, y, fld[i].x, fld[i].y, fld[i].w, fld[i].h)) focus = i;
                for (size_t i = 0; i < sizeof btns / sizeof *btns; i++)
                    if (inside(x, y, btns[i].x, btns[i].y, btns[i].w, btns[i].h)) act(btns[i].id);
                for (size_t i = 0; i < sizeof chk / sizeof *chk; i++)
                    if (inside(x, y, chk[i].x, chk[i].y, 14, 14)) chk[i].on = !chk[i].on;
            } else if (e.type == KeyPress && tab >= 1) {
                char b[16];
                KeySym k;
                int n = XLookupString(&e.xkey, b, sizeof b, &k, NULL);
                if (tab == 1)
                    bkey(k, b, n);
                else
                    tkey(k, b, n);
            } else if (e.type == KeyPress && focus >= 0) {
                char b[16];
                KeySym k;
                int n = XLookupString(&e.xkey, b, sizeof b, &k, NULL), len = (int)strlen(fld[focus].t);
                if (k == XK_BackSpace) {
                    if (len) fld[focus].t[len - 1] = 0;
                } else if (k == XK_Tab)
                    focus = (focus + 1) % NF;
                else if (n == 1 && (unsigned char)b[0] >= 32 && len < (int)sizeof fld[focus].t - 1) {
                    fld[focus].t[len] = b[0];
                    fld[focus].t[len + 1] = 0;
                }
            }
        }
        if (done_flag) done_flag = 0;
        if (bbusy && bdone) {
            bbusy = 0;
            bdone = 0;
            snprintf(bstatus, sizeof bstatus, "%s",
                     bresult < 0   ? "Cancelled or failed"
                     : bresult > 0 ? "Finished (some sectors could not be read and were zero-filled)"
                                   : "Finished");
        }
        if (tbusy && tdone) {
            tbusy = 0;
            tdone = 0;
            if (tjob.result >= 0 && tjob.beep) XBell(dpy, 0);
            if (tjob.result >= 0 && tjob.eject && tjob.op != DT_INFO && tjob.op != DT_TITLES) app_tray(tjob.src, 1);
        }
        if (upd.state == UPD_READY) quit = 1; /* the helper swaps the new copy in once this process has gone */
        draw();
        usleep(core.busy ? 100000 : 50000);
    }
    bcancel = 1;
    tjob.cancel = 1;
    app_quit(&core);
    return 0;
}
