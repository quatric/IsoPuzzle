/* IsoPuzzle for Windows: plain Win32 controls, same layout as the Mac window. XP and later. */
#include "app_core.h"
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <stdio.h>
#include <string.h>

enum { ID_SRC = 100, ID_LD, ID_EJ, ID_IMPORT, ID_DIR, ID_CHANGE, ID_START, ID_PAUSE, ID_EXIT,
       ID_LOGP, ID_LOGM, ID_CLEAR, ID_GIVEP, ID_GIVEM, ID_EJECT, ID_DOWN, ID_LOG, ID_MAP, ID_BAR, ID_RAW, ID_FINISH };
#define WM_LOG  (WM_APP + 1)
#define WM_DONE (WM_APP + 2)

static app_t core;
static HWND win, stat, src, dirl, logv, bar, map, logl, givel, startb, pauseb, finishb, ejectc, downc, rawc;
static HFONT font;
static int verbose, give;

static void on_log(void *c, const char *m) { (void)c; PostMessageA(win, WM_LOG, 0, (LPARAM)_strdup(m)); }
static void on_done(void *c) { (void)c; PostMessageA(win, WM_DONE, 0, 0); }

static HWND mk(const char *cls, const char *text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExA(style & WS_BORDER && !strcmp(cls, "EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text,
                             WS_CHILD | WS_VISIBLE | style, x, y, w, h, win, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageA(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}
static HWND btn(const char *t, int x, int y, int w, int id) { return mk("BUTTON", t, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, 24, id); }

static void refresh_drives(void) {
    char d[8][64]; int n = app_drives(d, 8);
    SendMessageA(src, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < n; i++) SendMessageA(src, CB_ADDSTRING, 0, (LPARAM)d[i]);
    if (n) SendMessageA(src, CB_SETCURSEL, 0, 0);
}

static void take(void) {
    GetWindowTextA(src, core.source, sizeof core.source);
    core.give_up = give; core.verbose = verbose;
    core.eject = SendMessageA(ejectc, BM_GETCHECK, 0, 0) == BST_CHECKED;
    core.shutdown = SendMessageA(downc, BM_GETCHECK, 0, 0) == BST_CHECKED;
    core.raw = SendMessageA(rawc, BM_GETCHECK, 0, 0) == BST_CHECKED;
}
static void begin(int rc) {
    if (rc) return;
    EnableWindow(startb, FALSE); EnableWindow(pauseb, TRUE); EnableWindow(finishb, TRUE);
    SetTimer(win, 1, 250, NULL);
}
static void refresh(void) {
    char t[160]; double pct = core.r.total ? 100.0 * core.r.good / core.r.total : 0;
    SendMessageA(bar, PBM_SETPOS, (int)pct, 0);
    if (core.r.total) snprintf(t, sizeof t, "Remaining: %ld sectors   Unreadable: %ld   Total: %ld", core.r.total - core.r.good, core.r.bad, core.r.total); else t[0] = 0;
    SetWindowTextA(stat, t);
    InvalidateRect(map, NULL, FALSE);
    snprintf(t, sizeof t, "IsoPuzzle - %.1f%% (%ld unreadable)", pct, core.r.bad);
    SetWindowTextA(win, t);
}

static LRESULT CALLBACK map_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m != WM_PAINT) return DefWindowProcA(h, m, w, l);
    PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc);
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
            for (long i = a; i < b; i++) { g += r->map[i] == 1; bad += r->map[i] == 2; }
            RECT q = { (c % cols) * cell, (c / cols) * cell, (c % cols) * cell + cell - 1, (c / cols) * cell + cell - 1 };
            FillRect(dc, &q, bad ? red : g == b - a ? grn : g ? yel : gry);
        }
        DeleteObject(red); DeleteObject(grn); DeleteObject(yel); DeleteObject(gry);
    }
    EndPaint(h, &ps);
    return 0;
}

static int pick_file(char *out) {
    OPENFILENAMEA o; memset(&o, 0, sizeof o); out[0] = 0;
    o.lStructSize = sizeof o; o.hwndOwner = win; o.lpstrFile = out; o.nMaxFile = 1024; o.Flags = OFN_FILEMUSTEXIST;
    return GetOpenFileNameA(&o);
}
static void pick_dir(void) {
    BROWSEINFOA b; memset(&b, 0, sizeof b); b.hwndOwner = win; b.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST id = SHBrowseForFolderA(&b);
    if (id) { SHGetPathFromIDListA(id, core.outdir); CoTaskMemFree(id); SetWindowTextA(dirl, core.outdir); }
}

static void steppers(int id) {
    char t[32];
    if (id == ID_LOGP || id == ID_LOGM) { verbose = id == ID_LOGP; SetWindowTextA(logl, verbose ? "Verbose" : "Normal"); }
    else {
        give += id == ID_GIVEP ? 1 : give > 0 ? -1 : 0;
        if (give > 20) give = 20;
        if (give) snprintf(t, sizeof t, "After %d passes", give); else snprintf(t, sizeof t, "Never");
        SetWindowTextA(givel, t);
    }
}

static void addlog(const char *s) {   /* s may hold several lines: verbose mode sends a batch */
    char *b = malloc(strlen(s) * 2 + 3), *o = b;
    int len = GetWindowTextLengthA(logv);
    for (; *s; s++) { if (*s == '\n') *o++ = '\r'; *o++ = *s; }
    *o++ = '\r'; *o++ = '\n'; *o = 0;
    if (len > 200000) { SendMessageA(logv, EM_SETSEL, 0, 100000); SendMessageA(logv, EM_REPLACESEL, 0, (LPARAM)""); len = GetWindowTextLengthA(logv); }   /* verbose mode writes a line per sector */
    SendMessageA(logv, EM_SETSEL, len, len); SendMessageA(logv, EM_REPLACESEL, 0, (LPARAM)b);
    free(b);
}

static void poll_disc(void) {   /* a disc was put in or taken out */
    char d[64], t[100];
    if (core.busy) return;
    int e = app_disc_event(&core, d);
    if (e > 0) { refresh_drives(); SetWindowTextA(src, d); snprintf(t, sizeof t, "Disc inserted: %s", d); addlog(t); }
    else if (e < 0) { refresh_drives(); addlog("Disc removed"); }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    char p[1024];
    switch (m) {
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case ID_LD: app_tray("", 0); refresh_drives(); break;
        case ID_EJ: GetWindowTextA(src, p, sizeof p); app_tray(p, 1); break;
        case ID_IMPORT: if (pick_file(p)) { take(); begin(app_import(&core, p)); } break;
        case ID_CHANGE: pick_dir(); break;
        case ID_START: take(); begin(app_start(&core)); break;
        case ID_PAUSE: app_pause(&core); break;
        case ID_FINISH: app_finish(&core); break;
        case ID_EXIT: DestroyWindow(h); break;
        case ID_CLEAR: SetWindowTextA(logv, ""); break;
        case ID_LOGP: case ID_LOGM: case ID_GIVEP: case ID_GIVEM: steppers(LOWORD(w)); break;
        }
        return 0;
    case WM_LOG: addlog((char *)l); free((char *)l); return 0;
    case WM_DONE: KillTimer(h, 1); refresh(); EnableWindow(startb, TRUE); EnableWindow(pauseb, FALSE); EnableWindow(finishb, FALSE); return 0;
    case WM_TIMER: if (w == 2) poll_disc(); else refresh(); return 0;
    case WM_DESTROY: app_quit(&core); PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)cmd;
    INITCOMMONCONTROLSEX ic = { sizeof ic, ICC_PROGRESS_CLASS }; InitCommonControlsEx(&ic);
    CoInitialize(NULL);
    WNDCLASSA wc; memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = "IsoPuzzle";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    wc.lpfnWndProc = map_proc; wc.lpszClassName = "IsoMap"; wc.hIcon = NULL; RegisterClassA(&wc);

    RECT r = { 0, 0, 480, 400 }; AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    win = CreateWindowA("IsoPuzzle", "IsoPuzzle " APP_VERSION, WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE,
                        CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    app_init(&core, on_log, on_done, NULL);
    SHGetSpecialFolderPathA(win, core.outdir, CSIDL_DESKTOPDIRECTORY, FALSE);

    mk("BUTTON", "Source", BS_GROUPBOX, 10, 6, 290, 96, 0);
    mk("BUTTON", "", BS_GROUPBOX, 10, 108, 290, 52, 0);
    mk("BUTTON", "Progress", BS_GROUPBOX, 315, 6, 155, 180, 0);
    mk("BUTTON", "Log Window", BS_GROUPBOX, 315, 192, 155, 58, 0);
    mk("BUTTON", "Give Up On Failure", BS_GROUPBOX, 315, 256, 155, 58, 0);
    mk("BUTTON", "On Completion", BS_GROUPBOX, 315, 320, 155, 70, 0);

    src = mk("COMBOBOX", "", CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_TABSTOP | WS_VSCROLL, 22, 32, 266, 120, ID_SRC);
    btn("Ld", 22, 68, 34, ID_LD); btn("Ej", 60, 68, 34, ID_EJ); btn("Import File", 212, 68, 80, ID_IMPORT);
    dirl = mk("STATIC", core.outdir, SS_PATHELLIPSIS, 22, 122, 185, 16, ID_DIR);
    rawc = mk("BUTTON", "Audio / VCD / SVCD (raw 2352)", BS_AUTOCHECKBOX | WS_TABSTOP, 22, 140, 270, 16, ID_RAW);
    btn("Change", 212, 123, 80, ID_CHANGE);
    startb = btn("Start", 22, 172, 58, ID_START); pauseb = btn("Pause", 84, 172, 58, ID_PAUSE); EnableWindow(pauseb, FALSE);
    finishb = btn("Finish Now", 146, 172, 82, ID_FINISH); EnableWindow(finishb, FALSE);
    btn("Exit", 232, 172, 68, ID_EXIT);
    bar = CreateWindowA(PROGRESS_CLASSA, "", WS_CHILD | WS_VISIBLE, 10, 203, 290, 10, win, (HMENU)ID_BAR, inst, NULL);
    stat = mk("STATIC", "", 0, 10, 215, 290, 15, 0);
    logv = mk("EDIT", "", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER, 10, 232, 290, 158, ID_LOG);
    SendMessageA(logv, EM_LIMITTEXT, 1 << 20, 0);
    map = CreateWindowA("IsoMap", "", WS_CHILD | WS_VISIBLE, 323, 24, 139, 154, win, (HMENU)ID_MAP, inst, NULL);
    btn("+", 325, 212, 18, ID_LOGP); btn("-", 325, 232, 18, ID_LOGM);
    logl = mk("STATIC", "Normal", 0, 350, 222, 50, 18, 0); btn("Clear", 405, 218, 58, ID_CLEAR);
    btn("+", 325, 276, 18, ID_GIVEP); btn("-", 325, 296, 18, ID_GIVEM);
    givel = mk("STATIC", "Never", 0, 350, 286, 112, 18, 0);
    ejectc = mk("BUTTON", "Eject", BS_AUTOCHECKBOX | WS_TABSTOP, 325, 340, 130, 18, ID_EJECT);
    downc = mk("BUTTON", "Shutdown", BS_AUTOCHECKBOX | WS_TABSTOP, 325, 362, 130, 18, ID_DOWN);
    refresh_drives();
    { char d[64]; app_disc_event(&core, d); }   /* learn which discs are in already */
    SetTimer(win, 2, 2000, NULL);
    ShowWindow(win, show);

    MSG msg;
    while (GetMessageA(&msg, NULL, 0, 0) > 0) { if (!IsDialogMessageA(win, &msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); } }
    return 0;
}
