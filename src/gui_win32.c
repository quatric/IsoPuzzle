/* IsoPuzzle for Windows: plain Win32 controls, same layout as the Mac window. XP and later. */
#include "app_core.h"
#include "dd.h"
#include "dvdtools.h"
#include "updater.h"
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>

enum {
    ID_SRC = 100,
    ID_LD,
    ID_EJ,
    ID_IMPORT,
    ID_DIR,
    ID_CHANGE,
    ID_START,
    ID_PAUSE,
    ID_EXIT,
    ID_LOGP,
    ID_LOGM,
    ID_CLEAR,
    ID_GIVEP,
    ID_GIVEM,
    ID_EJECT,
    ID_DOWN,
    ID_LOG,
    ID_MAP,
    ID_BAR,
    ID_RAW,
    ID_FINISH,
    ID_TABS,
    ID_BSRC,
    ID_BOPEN,
    ID_BFILE,
    ID_TREE,
    ID_BEXTRACT,
    ID_BIMAGE,
    ID_BCARVE,
    ID_BCANCEL,
    ID_BBAR,
    ID_BSTAT,
    ID_TSRC,
    ID_TSRCF,
    ID_TIMG,
    ID_TIMGF,
    ID_TDIR,
    ID_TDIRC,
    ID_TTITLE,
    ID_TDRIVE,
    ID_TSPLIT,
    ID_TB1,
    ID_TB2,
    ID_TB3,
    ID_TB4,
    ID_TB5,
    ID_TB6,
    ID_TB7,
    ID_TOPTS,
    ID_TCANCEL,
    ID_TCSS,
    ID_TSKIP,
    ID_TOUT,
    ID_TBAR,
    ID_TSTAT
};
#define WM_LOG   (WM_APP + 1)
#define WM_DONE  (WM_APP + 2)
#define WM_BDONE (WM_APP + 3)
#define WM_UPD   (WM_APP + 4)
#define WM_TLOG  (WM_APP + 5)
#define WM_TDONE (WM_APP + 6)
#define TABH     24

static app_t core;
static HWND win, tabc, rpage, bpage, tpage, tsrc, timg, tdirl, ttitle, tdrive, tsplit, tcss, tskip, tbtn[7], topts,
    tcancel, tbar, tstat, tout, parent, bsrc, tree, bextract, bimage, bcarve, bcancel, bbar, bstat, stat, src, dirl,
    logv, bar, map, logl, givel, startb, pauseb, finishb, ejectc, downc, rawc;
static HFONT font;
static int verbose, give;
static upd_t upd;
static dd_ctx *ddc;
static volatile int bbusy, bcancelled;
static struct {
    volatile u64 done, total;
    char what[200];
} bprog;
static struct {
    int op;
    dd_node *node;
    char dst[1100];
    volatile int result;
} bjob;
static int upd_asked;
static dt_job tjob;
static volatile int tbusy;
static char tdir[1024];

static void on_log(void *c, const char *m)
{
    (void)c;
    PostMessageA(win, WM_LOG, 0, (LPARAM)_strdup(m));
}
static void on_done(void *c)
{
    (void)c;
    PostMessageA(win, WM_DONE, 0, 0);
}
static void on_update(void *c)
{
    (void)c;
    PostMessageA(win, WM_UPD, 0, 0);
}
static void tools_log(void *c, const char *l)
{
    (void)c;
    PostMessageA(win, WM_TLOG, 0, (LPARAM)_strdup(l));
}

static HWND mk(const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id)
{
    HWND c = CreateWindowExA(style & WS_BORDER && !strcmp(cls, "EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text,
                             WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}
static HWND btn(const char *t, int x, int y, int w, int id)
{
    return mk("BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, 24, id);
}

static void refresh_drives(void)
{
    char d[8][64];
    int n = app_drives(d, 8);
    SendMessageA(src, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; i++)
        SendMessageA(src, CB_ADDSTRING, 0, (LPARAM)d[i]);
    if (n) SendMessageA(src, CB_SETCURSEL, 0, 0);
    if (tsrc) {
        SendMessageA(tsrc, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < n; i++)
            SendMessageA(tsrc, CB_ADDSTRING, 0, (LPARAM)d[i]);
        if (n) SendMessageA(tsrc, CB_SETCURSEL, 0, 0);
    }
    if (bsrc) {
        SendMessageA(bsrc, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < n; i++)
            SendMessageA(bsrc, CB_ADDSTRING, 0, (LPARAM)d[i]);
        if (n) SendMessageA(bsrc, CB_SETCURSEL, 0, 0);
    }
}

static void take(void)
{
    GetWindowTextA(src, core.source, sizeof core.source);
    core.give_up = give;
    core.verbose = verbose;
    core.eject = SendMessageA(ejectc, BM_GETCHECK, 0, 0) == BST_CHECKED;
    core.shutdown = SendMessageA(downc, BM_GETCHECK, 0, 0) == BST_CHECKED;
    core.raw = SendMessageA(rawc, BM_GETCHECK, 0, 0) == BST_CHECKED;
}
static void begin(int rc)
{
    if (rc) return;
    EnableWindow(startb, FALSE);
    EnableWindow(pauseb, TRUE);
    EnableWindow(finishb, TRUE);
    SetTimer(win, 1, 250, NULL);
}
static void refresh(void)
{
    char t[160];
    double pct = core.r.total ? 100.0 * core.r.good / core.r.total : 0;
    SendMessageA(bar, PBM_SETPOS, (int)pct, 0);
    if (core.r.total)
        snprintf(t, sizeof t, "Remaining: %ld of %ld sectors\r\nUnreadable: %ld", core.r.total - core.r.good,
                 core.r.total, core.r.bad);
    else
        t[0] = 0;
    SetWindowTextA(stat, t);
    InvalidateRect(map, NULL, FALSE);
    snprintf(t, sizeof t, "IsoPuzzle - %.1f%% (%ld unreadable)", pct, core.r.bad);
    SetWindowTextA(win, t);
}

static LRESULT CALLBACK map_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m != WM_PAINT) return DefWindowProcA(h, m, w, l);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT rc;
    GetClientRect(h, &rc);
    FillRect(dc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
    rescue_t *r = &core.r;
    if (r->map && r->total > 0) {
        HBRUSH red = CreateSolidBrush(RGB(220, 30, 30)), grn = CreateSolidBrush(RGB(30, 180, 50)),
               yel = CreateSolidBrush(RGB(240, 220, 40)), gry = CreateSolidBrush(RGB(200, 200, 200));
        int cell = 5, cols = rc.right / cell, n = cols * (rc.bottom / cell);
        for (int c = 0; c < n; c++) {
            long a = (long)((double)c * r->total / n), b = (long)((double)(c + 1) * r->total / n), g = 0, bad = 0;
            if (b <= a) b = a + 1;
            if (b > r->total) b = r->total;
            if (a >= r->total) break;
            for (long i = a; i < b; i++) {
                g += r->map[i] == 1;
                bad += r->map[i] == 2;
            }
            RECT q = {(c % cols) * cell, (c / cols) * cell, (c % cols) * cell + cell - 1, (c / cols) * cell + cell - 1};
            FillRect(dc, &q, bad ? red : g == b - a ? grn : g ? yel : gry);
        }
        DeleteObject(red);
        DeleteObject(grn);
        DeleteObject(yel);
        DeleteObject(gry);
    }
    EndPaint(h, &ps);
    return 0;
}

static int pick_file(char *out)
{
    OPENFILENAMEA o;
    memset(&o, 0, sizeof o);
    out[0] = 0;
    o.lStructSize = sizeof o;
    o.hwndOwner = win;
    o.lpstrFile = out;
    o.nMaxFile = 1024;
    o.Flags = OFN_FILEMUSTEXIST;
    return GetOpenFileNameA(&o);
}
static void pick_dir(void)
{
    BROWSEINFOA b;
    memset(&b, 0, sizeof b);
    b.hwndOwner = win;
    b.ulFlags = BIF_RETURNONLYFSDIRS;
    LPITEMIDLIST id = SHBrowseForFolderA(&b);
    if (id) {
        SHGetPathFromIDListA(id, core.outdir);
        CoTaskMemFree(id);
        SetWindowTextA(dirl, core.outdir);
    }
}

static void steppers(int id)
{
    char t[32];
    if (id == ID_LOGP || id == ID_LOGM) {
        verbose = id == ID_LOGP;
        SetWindowTextA(logl, verbose ? "Verbose" : "Normal");
    } else {
        give += id == ID_GIVEP ? 1 : give > 0 ? -1 : 0;
        if (give > 20) give = 20;
        if (give)
            snprintf(t, sizeof t, "After %d passes", give);
        else
            snprintf(t, sizeof t, "Never");
        SetWindowTextA(givel, t);
    }
}

static void addlog(const char *s)
{ /* s may hold several lines: verbose mode sends a batch */
    char *b = malloc(strlen(s) * 2 + 3), *o = b;
    int len = GetWindowTextLengthA(logv);
    for (; *s; s++) {
        if (*s == '\n') *o++ = '\r';
        *o++ = *s;
    }
    *o++ = '\r';
    *o++ = '\n';
    *o = 0;
    if (len > 50000) {
        SendMessageA(logv, EM_SETSEL, 0, 25000);
        SendMessageA(logv, EM_REPLACESEL, 0, (LPARAM) "");
        len = GetWindowTextLengthA(logv);
    } /* verbose mode writes a line per sector */
    SendMessageA(logv, EM_SETSEL, len, len);
    SendMessageA(logv, EM_REPLACESEL, 0, (LPARAM)b);
    free(b);
}

static void poll_disc(void)
{ /* a disc was put in or taken out */
    char d[64], t[100];
    if (core.busy) return;
    int e = app_disc_event(&core, d);
    if (e > 0) {
        refresh_drives();
        SetWindowTextA(src, d);
        snprintf(t, sizeof t, "Disc inserted: %s", d);
        addlog(t);
    } else if (e < 0) {
        refresh_drives();
        addlog("Disc removed");
    }
}

/* a page of the tab control: its controls report to the main window */
static LRESULT CALLBACK page_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_COMMAND || m == WM_NOTIFY) return SendMessageA(win, m, w, l);
    return DefWindowProcA(h, m, w, l);
}

/* ---- the Browse tab: look inside a disc, image or device, pull files out, image it, scan for lost files ---- */
static void bstatus(const char *t)
{
    SetWindowTextA(bstat, t);
}
static void benable(void)
{
    BOOL on = ddc && !bbusy;
    EnableWindow(bextract, on);
    EnableWindow(bimage, on);
    EnableWindow(bcarve, on);
    EnableWindow(bcancel, bbusy != 0);
}
static void add_children(HTREEITEM parent_item, dd_node *p)
{
    for (dd_node *k = p->child; k; k = k->next) {
        char h[32], t[400];
        TVINSERTSTRUCTA ins;
        memset(&ins, 0, sizeof ins);
        if (k->isdir)
            snprintf(t, sizeof t, "%s", k->name);
        else
            snprintf(t, sizeof t, "%s   (%s)", k->name, dd_human(k->size, h));
        ins.hParent = parent_item;
        ins.hInsertAfter = TVI_LAST;
        ins.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
        ins.item.pszText = t;
        ins.item.lParam = (LPARAM)k;
        ins.item.cChildren = k->isdir ? 1 : 0;
        SendMessageA(tree, TVM_INSERTITEMA, 0, (LPARAM)&ins);
    }
}
static void browse_open(const char *path)
{
    char err[256], t[300];
    if (bbusy || !path[0]) return;
    dd_ctx *c = dd_open(path, err, sizeof err);
    if (!c) {
        snprintf(t, sizeof t, "Cannot open: %s", err);
        bstatus(t);
        return;
    }
    SendMessageA(tree, TVM_DELETEITEM, 0, (LPARAM)TVI_ROOT); /* drop the old rows before their nodes go */
    dd_close(ddc);
    ddc = c;
    add_children(TVI_ROOT, &c->root);
    for (HTREEITEM it = (HTREEITEM)SendMessageA(tree, TVM_GETNEXTITEM, TVGN_ROOT, 0); it;
         it = (HTREEITEM)SendMessageA(tree, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)it))
        SendMessageA(tree, TVM_EXPAND, TVE_EXPAND, (LPARAM)it);
    bstatus(c->info);
    benable();
}
static dd_node *tree_node(HTREEITEM it)
{
    TVITEMA tv;
    memset(&tv, 0, sizeof tv);
    tv.mask = TVIF_PARAM;
    tv.hItem = it;
    return SendMessageA(tree, TVM_GETITEMA, 0, (LPARAM)&tv) ? (dd_node *)tv.lParam : NULL;
}
static int bprogress_cb(void *ud, u64 done, u64 total, const char *what)
{
    (void)ud;
    bprog.done = done;
    bprog.total = total;
    snprintf(bprog.what, sizeof bprog.what, "%s", what ? what : "");
    return bcancelled;
}
static DWORD WINAPI bworker(LPVOID p)
{
    int r = -1;
    (void)p;
    if (bjob.op == ID_BEXTRACT)
        r = dd_extract(bjob.node, bjob.dst, bprogress_cb, NULL);
    else if (bjob.op == ID_BIMAGE)
        r = dd_image(ddc, bjob.dst, bprogress_cb, NULL);
    else {
        r = dd_carve(ddc, bjob.dst, bprogress_cb, NULL);
        if (r >= 0) r = 0;
    }
    bjob.result = r;
    PostMessageA(win, WM_BDONE, 0, 0);
    return 0;
}
static void bstart(int op, const char *dst)
{
    HANDLE t;
    bjob.op = op;
    snprintf(bjob.dst, sizeof bjob.dst, "%s", dst);
    bjob.node = &ddc->root;
    if (op == ID_BEXTRACT) {
        HTREEITEM it = (HTREEITEM)SendMessageA(tree, TVM_GETNEXTITEM, TVGN_CARET, 0);
        dd_node *n = it ? tree_node(it) : NULL;
        if (n) bjob.node = n;
    }
    memset((void *)&bprog, 0, sizeof bprog);
    bcancelled = 0;
    bbusy = 1;
    benable();
    SendMessageA(bbar, PBM_SETPOS, 0, 0);
    t = CreateThread(NULL, 0, bworker, NULL, 0, NULL);
    if (!t) {
        bbusy = 0;
        benable();
        bstatus("Cannot start the worker thread");
        return;
    }
    CloseHandle(t);
    SetTimer(win, 3, 200, NULL);
}
static int pick_folder(char *out)
{
    BROWSEINFOA b;
    memset(&b, 0, sizeof b);
    b.hwndOwner = win;
    b.ulFlags = BIF_RETURNONLYFSDIRS;
    LPITEMIDLIST id = SHBrowseForFolderA(&b);
    if (!id) return 0;
    SHGetPathFromIDListA(id, out);
    CoTaskMemFree(id);
    return out[0] != 0;
}
static void browse_tick(void)
{
    if (bprog.total) SendMessageA(bbar, PBM_SETPOS, (WPARAM)(bprog.done * 100 / bprog.total), 0);
    if (bprog.what[0]) bstatus(bprog.what);
}
static void browse_done(void)
{
    KillTimer(win, 3);
    bbusy = 0;
    SendMessageA(bbar, PBM_SETPOS, 0, 0);
    bstatus(bjob.result < 0   ? "Cancelled or failed"
            : bjob.result > 0 ? "Finished (some sectors could not be read and were zero-filled)"
                              : "Finished");
    benable();
}
static void browse_command(int id)
{
    char p[1100];
    switch (id) {
    case ID_BOPEN:
        GetWindowTextA(bsrc, p, sizeof p);
        browse_open(p);
        break;
    case ID_BFILE:
        if (pick_file(p)) {
            SetWindowTextA(bsrc, p);
            browse_open(p);
        }
        break;
    case ID_BEXTRACT:
    case ID_BCARVE:
        if (!bbusy && ddc && pick_folder(p)) bstart(id, p);
        break;
    case ID_BIMAGE: {
        OPENFILENAMEA o;
        memset(&o, 0, sizeof o);
        strcpy(p, "disc.iso");
        o.lStructSize = sizeof o;
        o.hwndOwner = win;
        o.lpstrFile = p;
        o.nMaxFile = sizeof p;
        o.lpstrDefExt = "iso";
        o.Flags = OFN_OVERWRITEPROMPT;
        if (!bbusy && ddc && GetSaveFileNameA(&o)) bstart(id, p);
        break;
    }
    case ID_BCANCEL:
        bcancelled = 1;
        break;
    }
}
static LRESULT browse_notify(NMHDR *nm)
{
    if (nm->hwndFrom == tree && nm->code == TVN_ITEMEXPANDINGA) {
        NMTREEVIEWA *tv = (NMTREEVIEWA *)nm;
        dd_node *n = (dd_node *)tv->itemNew.lParam;
        if (bbusy) return TRUE; /* a job is reading the disc: do not move the head */
        if (tv->action == TVE_EXPAND && n && !n->ui) {
            dd_expand(n);
            n->ui = 1;
            add_children(tv->itemNew.hItem, n);
        }
    }
    return 0;
}

/* ---- the Disc Tools tab: disc info, verify, DVD-Video titles, title / file copy, burn an image ---- */
static void tools_enable(void)
{
    for (int i = 0; i < 7; i++)
        EnableWindow(tbtn[i], !tbusy);
    EnableWindow(tcancel, tbusy != 0);
}
static void tools_line(const char *s)
{ /* one result line, appended to the output box */
    char *b = malloc(strlen(s) + 3);
    int len = GetWindowTextLengthA(tout);
    sprintf(b, "%s\r\n", s);
    SendMessageA(tout, EM_SETSEL, len, len);
    SendMessageA(tout, EM_REPLACESEL, 0, (LPARAM)b);
    free(b);
}
static DWORD WINAPI tools_worker(LPVOID p)
{
    (void)p;
    dt_run(&tjob);
    PostMessageA(win, WM_TDONE, 0, 0);
    return 0;
}
static void tools_go(int op)
{
    HANDLE t;
    char buf[1024];
    if (tbusy || bbusy || core.busy) {
        tools_line("Another job is running: wait for it to finish.");
        return;
    }
    memset(&tjob, 0, sizeof tjob);
    tjob.op = op;
    tjob.log = tools_log;
    GetWindowTextA(tsrc, tjob.src, sizeof tjob.src);
    GetWindowTextA(timg, tjob.image, sizeof tjob.image);
    snprintf(tjob.dir, sizeof tjob.dir, "%s", tdir);
    GetWindowTextA(tdrive, tjob.drive, sizeof tjob.drive);
    GetWindowTextA(topts, tjob.opts, sizeof tjob.opts);
    GetWindowTextA(ttitle, buf, sizeof buf);
    tjob.title = atoi(buf);
    tjob.split = SendMessageA(tsplit, BM_GETCHECK, 0, 0) == BST_CHECKED;
    tjob.decrypt = SendMessageA(tcss, BM_GETCHECK, 0, 0) == BST_CHECKED;
    tjob.skipbad = SendMessageA(tskip, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (op == DT_BURN) {
        char q[1300];
        const char *img = strrchr(tjob.image, '\\');
        snprintf(q, sizeof q, "Write %s to the disc in %s?\n\nA recordable disc cannot be erased afterwards.",
                 img ? img + 1 : tjob.image, tjob.drive[0] ? tjob.drive : "the drive you choose");
        if (MessageBoxA(win, q, "Burn image?", MB_YESNO | MB_ICONWARNING) != IDYES) return;
    }
    tbusy = 1;
    tools_enable();
    SendMessageA(tbar, PBM_SETPOS, 0, 0);
    SetWindowTextA(tstat, "");
    t = CreateThread(NULL, 0, tools_worker, NULL, 0, NULL);
    if (!t) {
        tbusy = 0;
        tools_enable();
        tools_line("Cannot start the worker thread");
        return;
    }
    CloseHandle(t);
    SetTimer(win, 5, 200, NULL);
}
static void tools_tick(void)
{
    if (tjob.total) SendMessageA(tbar, PBM_SETPOS, (WPARAM)(tjob.done * 100 / tjob.total), 0);
    if (tjob.what[0]) SetWindowTextA(tstat, tjob.what);
}
static void tools_done(void)
{
    KillTimer(win, 5);
    tbusy = 0;
    SendMessageA(tbar, PBM_SETPOS, 0, 0);
    SetWindowTextA(tstat, "");
    tools_enable();
    if (tjob.result >= 0 && tjob.beep) MessageBeep(MB_OK);
    if (tjob.result >= 0 && tjob.eject && tjob.op != DT_INFO && tjob.op != DT_TITLES) app_tray(tjob.src, 1);
}
static void tools_command(int id)
{
    char p[1024];
    switch (id) {
    case ID_TSRCF:
        if (pick_file(p)) SetWindowTextA(tsrc, p);
        break;
    case ID_TIMGF:
        if (pick_file(p)) SetWindowTextA(timg, p);
        break;
    case ID_TDIRC:
        if (pick_folder(p)) {
            snprintf(tdir, sizeof tdir, "%s", p);
            SetWindowTextA(tdirl, p);
        }
        break;
    case ID_TB1:
    case ID_TB2:
    case ID_TB3:
    case ID_TB4:
    case ID_TB5:
    case ID_TB6:
    case ID_TB7:
        tools_go(id - ID_TB1 + 1);
        break; /* DT_INFO .. DT_BURN */
    case ID_TCANCEL:
        tjob.cancel = 1;
        break;
    }
}

/* ---- updates: asked once, never while a job runs ---- */
static void offer_update(void)
{
    char t[400];
    if (upd_asked) return;
    if (core.busy || bbusy || tbusy) {
        SetTimer(win, 4, 5000, NULL);
        return;
    }
    upd_asked = 1;
    if (upd_can_install(&upd)) {
        snprintf(t, sizeof t, "IsoPuzzle %s is out (you have v%s).\n\nUpdate now? IsoPuzzle restarts when it is done.",
                 upd.tag, APP_VERSION);
        if (MessageBoxA(win, t, "Update available", MB_YESNO | MB_ICONINFORMATION) == IDYES) {
            addlog("Downloading the update...");
            upd_install_async(&upd, on_update, NULL);
        }
    } else {
        snprintf(t, sizeof t, "IsoPuzzle %s is out (you have v%s).\n\nOpen the download page?", upd.tag, APP_VERSION);
        if (MessageBoxA(win, t, "Update available", MB_YESNO | MB_ICONINFORMATION) == IDYES) upd_open_page(upd.page);
    }
}
static void update_event(void)
{
    char t[400];
    switch (upd.state) {
    case UPD_FOUND:
        offer_update();
        break;
    case UPD_READY:
        DestroyWindow(win);
        break; /* the new copy is already running */
    case UPD_FAILED:
        snprintf(t, sizeof t, "Could not update IsoPuzzle: %s\n\nOpen the download page instead?", upd.err);
        if (MessageBoxA(win, t, "Update failed", MB_YESNO | MB_ICONWARNING) == IDYES) upd_open_page(upd.page);
        break;
    }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    char p[1024];
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_LD:
            app_tray("", 0);
            refresh_drives();
            break;
        case ID_EJ:
            GetWindowTextA(src, p, sizeof p);
            app_tray(p, 1);
            break;
        case ID_IMPORT:
            if (pick_file(p)) {
                take();
                begin(app_import(&core, p));
            }
            break;
        case ID_CHANGE:
            pick_dir();
            break;
        case ID_START:
            take();
            begin(app_start(&core));
            break;
        case ID_PAUSE:
            app_pause(&core);
            break;
        case ID_FINISH:
            app_finish(&core);
            break;
        case ID_EXIT:
            DestroyWindow(h);
            break;
        case ID_CLEAR:
            SetWindowTextA(logv, "");
            break;
        case ID_LOGP:
        case ID_LOGM:
        case ID_GIVEP:
        case ID_GIVEM:
            steppers(LOWORD(w));
            break;
        default:
            browse_command(LOWORD(w));
            tools_command(LOWORD(w));
            break;
        }
        return 0;
    case WM_NOTIFY:
        if (((NMHDR *)l)->hwndFrom == tabc && ((NMHDR *)l)->code == TCN_SELCHANGE) {
            int sel = (int)SendMessageA(tabc, TCM_GETCURSEL, 0, 0);
            ShowWindow(rpage, sel == 0 ? SW_SHOW : SW_HIDE);
            ShowWindow(bpage, sel == 1 ? SW_SHOW : SW_HIDE);
            ShowWindow(tpage, sel == 2 ? SW_SHOW : SW_HIDE);
            return 0;
        }
        return browse_notify((NMHDR *)l);
    case WM_BDONE:
        browse_done();
        return 0;
    case WM_TLOG:
        tools_line((char *)l);
        free((char *)l);
        return 0;
    case WM_TDONE:
        tools_done();
        return 0;
    case WM_UPD:
        update_event();
        return 0;
    case WM_LOG:
        addlog((char *)l);
        free((char *)l);
        return 0;
    case WM_DONE:
        KillTimer(h, 1);
        refresh();
        EnableWindow(startb, TRUE);
        EnableWindow(pauseb, FALSE);
        EnableWindow(finishb, FALSE);
        return 0;
    case WM_TIMER:
        if (w == 2)
            poll_disc();
        else if (w == 3)
            browse_tick();
        else if (w == 5)
            tools_tick();
        else if (w == 4) {
            KillTimer(h, 4);
            offer_update();
        } else
            refresh();
        return 0;
    case WM_DESTROY:
        bcancelled = 1;
        tjob.cancel = 1;
        app_quit(&core);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    (void)prev;
    (void)cmd;
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_PROGRESS_CLASS | ICC_TAB_CLASSES | ICC_TREEVIEW_CLASSES};
    InitCommonControlsEx(&ic);
    CoInitialize(NULL);
    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = "IsoPuzzle";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    wc.lpfnWndProc = map_proc;
    wc.lpszClassName = "IsoMap";
    wc.hIcon = NULL;
    RegisterClassA(&wc);
    wc.lpfnWndProc = page_proc;
    wc.lpszClassName = "IsoPage";
    RegisterClassA(&wc);

    RECT r = {0, 0, 480, 400 + TABH};
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    win = CreateWindowA("IsoPuzzle", "IsoPuzzle " APP_VERSION, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                        CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    app_init(&core, on_log, on_done, NULL);
    tabc = CreateWindowA(WC_TABCONTROLA, "", WS_CHILD | WS_VISIBLE | TCS_FOCUSNEVER, 0, 0, 480, TABH, win,
                         (HMENU)ID_TABS, inst, NULL);
    SendMessageA(tabc, WM_SETFONT, (WPARAM)font, TRUE);
    {
        TCITEMA ti;
        memset(&ti, 0, sizeof ti);
        ti.mask = TCIF_TEXT;
        ti.pszText = (char *)"Rescue";
        SendMessageA(tabc, TCM_INSERTITEMA, 0, (LPARAM)&ti);
        ti.pszText = (char *)"Browse";
        SendMessageA(tabc, TCM_INSERTITEMA, 1, (LPARAM)&ti);
        ti.pszText = (char *)"Disc Tools";
        SendMessageA(tabc, TCM_INSERTITEMA, 2, (LPARAM)&ti);
    }
    rpage =
        CreateWindowA("IsoPage", "", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, TABH, 480, 400, win, NULL, inst, NULL);
    bpage = CreateWindowA("IsoPage", "", WS_CHILD | WS_CLIPCHILDREN, 0, TABH, 480, 400, win, NULL, inst, NULL);
    tpage = CreateWindowA("IsoPage", "", WS_CHILD | WS_CLIPCHILDREN, 0, TABH, 480, 400, win, NULL, inst, NULL);
    parent = rpage;
    SHGetSpecialFolderPathA(win, core.outdir, CSIDL_DESKTOPDIRECTORY, FALSE);

    mk("BUTTON", "Source", BS_GROUPBOX, 10, 6, 290, 96, 0);
    mk("BUTTON", "", BS_GROUPBOX, 10, 108, 290, 52, 0);
    mk("BUTTON", "Progress", BS_GROUPBOX, 315, 6, 155, 180, 0);
    mk("BUTTON", "Log Window", BS_GROUPBOX, 315, 192, 155, 58, 0);
    mk("BUTTON", "Give Up On Failure", BS_GROUPBOX, 315, 256, 155, 58, 0);
    mk("BUTTON", "On Completion", BS_GROUPBOX, 315, 320, 155, 70, 0);

    src = mk("COMBOBOX", "", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL, 22, 32, 266, 120, ID_SRC);
    btn("Ld", 22, 68, 34, ID_LD);
    btn("Ej", 60, 68, 34, ID_EJ);
    btn("Import File", 212, 68, 80, ID_IMPORT);
    dirl = mk("STATIC", core.outdir, SS_PATHELLIPSIS, 22, 122, 185, 16, ID_DIR);
    rawc = mk("BUTTON", "Audio / VCD / SVCD (raw 2352)", BS_AUTOCHECKBOX | WS_TABSTOP, 22, 140, 270, 16, ID_RAW);
    btn("Change", 212, 123, 80, ID_CHANGE);
    startb = btn("Start", 22, 172, 58, ID_START);
    pauseb = btn("Pause", 84, 172, 58, ID_PAUSE);
    EnableWindow(pauseb, FALSE);
    finishb = btn("Finish Now", 146, 172, 82, ID_FINISH);
    EnableWindow(finishb, FALSE);
    btn("Exit", 232, 172, 68, ID_EXIT);
    bar = CreateWindowA(PROGRESS_CLASSA, "", WS_CHILD | WS_VISIBLE, 10, 203, 290, 10, rpage, (HMENU)ID_BAR, inst, NULL);
    stat = mk("STATIC", "", 0, 10, 215, 290, 30, 0);
    logv =
        mk("EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER, 10, 246, 290, 144, ID_LOG);
    SendMessageA(logv, EM_LIMITTEXT, 1 << 20, 0);
    map = CreateWindowA("IsoMap", "", WS_CHILD | WS_VISIBLE, 323, 24, 139, 154, rpage, (HMENU)ID_MAP, inst, NULL);
    btn("+", 325, 212, 18, ID_LOGP);
    btn("-", 325, 232, 18, ID_LOGM);
    logl = mk("STATIC", "Normal", 0, 350, 222, 50, 18, 0);
    btn("Clear", 405, 218, 58, ID_CLEAR);
    btn("+", 325, 276, 18, ID_GIVEP);
    btn("-", 325, 296, 18, ID_GIVEM);
    givel = mk("STATIC", "Never", 0, 350, 286, 112, 18, 0);
    ejectc = mk("BUTTON", "Eject", BS_AUTOCHECKBOX | WS_TABSTOP, 325, 340, 130, 18, ID_EJECT);
    downc = mk("BUTTON", "Shutdown", BS_AUTOCHECKBOX | WS_TABSTOP, 325, 362, 130, 18, ID_DOWN);
    parent = bpage;
    bsrc = mk("COMBOBOX", "", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL, 10, 8, 296, 120, ID_BSRC);
    btn("Open", 312, 8, 52, ID_BOPEN);
    btn("File...", 368, 8, 60, ID_BFILE);
    tree = CreateWindowExA(WS_EX_CLIENTEDGE, WC_TREEVIEWA, "",
                           WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT |
                               TVS_SHOWSELALWAYS,
                           10, 40, 460, 290, bpage, (HMENU)ID_TREE, inst, NULL);
    SendMessageA(tree, WM_SETFONT, (WPARAM)font, TRUE);
    bextract = btn("Extract...", 10, 338, 78, ID_BEXTRACT);
    bimage = btn("Save Image...", 92, 338, 96, ID_BIMAGE);
    bcarve = btn("Scan Lost Files...", 192, 338, 118, ID_BCARVE);
    bcancel = btn("Cancel", 410, 338, 60, ID_BCANCEL);
    bbar =
        CreateWindowA(PROGRESS_CLASSA, "", WS_CHILD | WS_VISIBLE, 10, 368, 460, 10, bpage, (HMENU)ID_BBAR, inst, NULL);
    bstat = mk("STATIC", "Open a disc image, a drive or a device to look inside.", SS_LEFTNOWORDWRAP, 10, 380, 460, 16,
               ID_BSTAT);
    benable();
    parent = tpage;
    mk("STATIC", "Source", 0, 10, 12, 50, 16, 0);
    tsrc = mk("COMBOBOX", "", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL, 64, 8, 296, 120, ID_TSRC);
    btn("File...", 366, 8, 60, ID_TSRCF);
    mk("STATIC", "Image", 0, 10, 42, 50, 16, 0);
    timg = mk("EDIT", "", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 64, 38, 296, 22, ID_TIMG);
    btn("File...", 366, 38, 60, ID_TIMGF);
    mk("STATIC", "Folder", 0, 10, 72, 50, 16, 0);
    snprintf(tdir, sizeof tdir, "%s", core.outdir);
    tdirl = mk("STATIC", tdir, SS_PATHELLIPSIS, 64, 72, 296, 16, ID_TDIR);
    btn("Change...", 366, 68, 72, ID_TDIRC);
    mk("STATIC", "Title", 0, 10, 100, 34, 16, 0);
    ttitle = mk("EDIT", "1", ES_NUMBER | WS_BORDER | WS_TABSTOP, 44, 96, 36, 22, ID_TTITLE);
    mk("STATIC", "Burn drive", 0, 92, 100, 64, 16, 0);
    tdrive = mk("EDIT", "", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 158, 96, 90, 22, ID_TDRIVE);
    tsplit = mk("BUTTON", "Split files over 4 GB", BS_AUTOCHECKBOX | WS_TABSTOP, 264, 98, 200, 18, ID_TSPLIT);
    {
        static const char *names[6] = {"Disc Info", "Verify", "List Titles", "Rip Title", "Copy Files", "Burn Image"};
        static const int xs[6] = {10, 92, 160, 248, 322, 10}, ws[6] = {78, 64, 84, 70, 80, 84},
                         ys[6] = {124, 124, 124, 124, 124, 152};
        for (int i = 0; i < 6; i++)
            tbtn[i] = btn(names[i], xs[i], ys[i], ws[i], ID_TB1 + i);
    }
    tcancel = btn("Cancel", 98, 152, 62, ID_TCANCEL);
    tcss = mk("BUTTON", "Decrypt (libdvdcss)", BS_AUTOCHECKBOX | WS_TABSTOP, 170, 156, 140, 18, ID_TCSS);
    SendMessageA(tcss, BM_SETCHECK, BST_CHECKED, 0);
    tskip = mk("BUTTON", "Skip ARccOS sectors", BS_AUTOCHECKBOX | WS_TABSTOP, 312, 156, 160, 18, ID_TSKIP);
    SendMessageA(tskip, BM_SETCHECK, BST_CHECKED, 0);
    mk("STATIC", "Options", 0, 10, 186, 50, 16, 0);
    topts = mk("EDIT", "mds retries=3 verify", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP, 64, 182, 296, 22, ID_TOPTS);
    tbtn[6] = btn("Read to ISO", 366, 181, 100, ID_TB7);
    tbar =
        CreateWindowA(PROGRESS_CLASSA, "", WS_CHILD | WS_VISIBLE, 10, 212, 460, 10, tpage, (HMENU)ID_TBAR, inst, NULL);
    tstat = mk("STATIC", "", SS_LEFTNOWORDWRAP, 10, 224, 460, 16, ID_TSTAT);
    tout = mk("EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER, 10, 244, 460, 146,
              ID_TOUT);
    SendMessageA(tout, EM_LIMITTEXT, 1 << 20, 0);
    tools_enable();
    parent = rpage;
    refresh_drives();
    {
        char d[64];
        app_disc_event(&core, d);
    } /* learn which discs are in already */
    SetTimer(win, 2, 2000, NULL);
    upd_check_async(&upd, on_update, NULL);
    ShowWindow(win, show);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageA(SendMessageA(tabc, TCM_GETCURSEL, 0, 0) == 2   ? tpage
                              : SendMessageA(tabc, TCM_GETCURSEL, 0, 0) == 1 ? bpage
                                                                             : rpage,
                              &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    return 0;
}
