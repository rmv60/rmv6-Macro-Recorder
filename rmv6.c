#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <objidl.h>
#include <gdiplus.h>
#define MAX_EVENTS 1000000
#define WM_KEYCMD (WM_APP+1)
#define WM_DONE (WM_APP+2)
#define OFF 183          /* extra height for the full 16:9 picture */
#define WIN_H (560+OFF)
typedef struct {
    LONGLONG t;               /* ticks since recording started */
    WORD vk, scan;
    DWORD flags;
    DWORD msg;                /* mouse message, or 0 for a keyboard event */
    DWORD data;               /* wheel amount or side-button number */
    LONG x, y;                /* mouse position on the screen */
} Event;
static Event ev[MAX_EVENTS];
static volatile int count, recording, locked, typing, pass_no, looping;
static volatile LONG playing, abort_play;
static volatile LONGLONG play_start;
static LARGE_INTEGER freq, rec_start;
static LONGLONG duration;
static char file_name[MAX_PATH]="macro.bin", typed[200], files[200][MAX_PATH];
static int nfiles, scroll;
static int compact, off = 183, full_dpi = 96;
static volatile int plays = 1;   /* how many times J plays the macro */
static HWND win;
static struct { char a[64], name[MAX_PATH], b[64]; } msgs[5];
static LONGLONG now(void) {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}
static void send_key(WORD vk, WORD scan, DWORD flags) {
    INPUT in = {0};
    in.type = INPUT_KEYBOARD;
    if (scan && vk != VK_PAUSE) {      /* scan codes: what most games read */
        in.ki.wScan = scan;
        in.ki.dwFlags = KEYEVENTF_SCANCODE;
    } else {
        in.ki.wVk = vk;
    }
    if (flags & LLKHF_EXTENDED) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (flags & LLKHF_UP)       in.ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof in);
}

static void send_mouse(const Event *e) {
    INPUT in = {0};
    LONG vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    LONG vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    LONG w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    LONG h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    DWORD f = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;

    /* SendInput wants 0..65535 across all monitors; round up to hit the pixel */
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)(((LONGLONG)(e->x - vx) * 65536 + w - 1) / w);
    in.mi.dy = (LONG)(((LONGLONG)(e->y - vy) * 65536 + h - 1) / h);
    switch (e->msg) {
        case WM_LBUTTONDOWN: f |= MOUSEEVENTF_LEFTDOWN; break;
        case WM_LBUTTONUP:   f |= MOUSEEVENTF_LEFTUP; break;
        case WM_RBUTTONDOWN: f |= MOUSEEVENTF_RIGHTDOWN; break;
        case WM_RBUTTONUP:   f |= MOUSEEVENTF_RIGHTUP; break;
        case WM_MBUTTONDOWN: f |= MOUSEEVENTF_MIDDLEDOWN; break;
        case WM_MBUTTONUP:   f |= MOUSEEVENTF_MIDDLEUP; break;
        case WM_XBUTTONDOWN: f |= MOUSEEVENTF_XDOWN; in.mi.mouseData = e->data; break;
        case WM_XBUTTONUP:   f |= MOUSEEVENTF_XUP; in.mi.mouseData = e->data; break;
        case WM_MOUSEWHEEL:  f |= MOUSEEVENTF_WHEEL; in.mi.mouseData = e->data; break;
        case WM_MOUSEHWHEEL: f |= MOUSEEVENTF_HWHEEL; in.mi.mouseData = e->data; break;
    }
    in.mi.dwFlags = f;
    SendInput(1, &in, sizeof in);
}

/* Sleep while far from the target, then busy-wait for the last 2 ms. */
static int wait_until(LONGLONG target) {
    while (now() < target) {
        if (abort_play) return 0;
        if (target - now() > freq.QuadPart / 500) Sleep(1);
    }
    return 1;
}

static DWORD WINAPI play(LPVOID loop) {
    Event held[256];
    int down[256] = {0};
    LONGLONG start, worst = 0;
    int i;
    Event button[5];          /* buttons currently held: L, R, M, X1, X2 */
    int bdown[5] = {0};

    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    do {
        start = now();
        play_start = start;
        pass_no++;
        ZeroMemory(down, sizeof down);
        ZeroMemory(bdown, sizeof bdown);
        for (i = 0; i < count; i++) {
            /* Deadlines are measured from one start time, so error never adds up */
            if (!wait_until(start + ev[i].t)) break;
            LONGLONG late = now() - (start + ev[i].t);
            if (late > worst) worst = late;
            Event *e = &ev[i];
            if (!e->msg) {
                send_key(e->vk, e->scan, e->flags);
                int k = e->vk & 0xFF;
                down[k] = !(e->flags & LLKHF_UP);
                held[k] = *e;
            } else {
                send_mouse(e);
                int n = -1, press = 0;
                switch (e->msg) {
                    case WM_LBUTTONDOWN: press = 1; /* fall through */
                    case WM_LBUTTONUP:   n = 0; break;
                    case WM_RBUTTONDOWN: press = 1; /* fall through */
                    case WM_RBUTTONUP:   n = 1; break;
                    case WM_MBUTTONDOWN: press = 1; /* fall through */
                    case WM_MBUTTONUP:   n = 2; break;
                    case WM_XBUTTONDOWN: press = 1; /* fall through */
                    case WM_XBUTTONUP:   n = e->data == XBUTTON1 ? 3 : 4; break;
                }
                if (n >= 0) { bdown[n] = press; button[n] = *e; }
            }
        }
        if (i == count) wait_until(start + duration);

        for (int k = 0; k < 256; k++)      /* never leave a key stuck down */
            if (down[k]) send_key(held[k].vk, held[k].scan, held[k].flags | LLKHF_UP);

        for (int n = 0; n < 5; n++)   /* release held mouse buttons too */
            if (bdown[n]) {
                /* each "up" message is its "down" message plus 1 */
                button[n].msg += 1;
                send_mouse(&button[n]);
            }
    } while ((loop || pass_no < plays) && !abort_play);

    PostMessage(win, WM_DONE, loop ? pass_no - 1 : -1, abort_play);
    InterlockedExchange(&playing, 0);
    return 0;
}
static LRESULT CALLBACK mouse_hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && recording && count < MAX_EVENTS) {
        LONGLONG t = now();
        MSLLHOOKSTRUCT *m = (MSLLHOOKSTRUCT *)lp;
        RECT r;   /* don't record clicks on this app's own buttons */
        GetWindowRect(win, &r);
        if (!(m->flags & LLMHF_INJECTED) &&
            !(GetForegroundWindow() == win && PtInRect(&r, m->pt))) {
            Event e = {0};
            e.t = t - rec_start.QuadPart;
            e.msg = (DWORD)wp;
            /* wheel is signed; side-button number is in the high word */
            if (wp == WM_MOUSEWHEEL || wp == WM_MOUSEHWHEEL)
                e.data = (DWORD)(int)(short)HIWORD(m->mouseData);
            else
                e.data = HIWORD(m->mouseData);
            e.x = m->pt.x;
            e.y = m->pt.y;
            ev[count++] = e;
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}
static void set_dpi_aware(void) {
    typedef BOOL (WINAPI *Fn)(HANDLE);
    Fn fn = (Fn)(void *)GetProcAddress(GetModuleHandleA("user32.dll"),
                                       "SetProcessDpiAwarenessContext");
    if (!fn || !fn((HANDLE)-4)) SetProcessDPIAware();
}
static void use_exe_folder(void) {
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    while (n && path[n - 1] != L'\\') n--;
    path[n] = L'\0';
    SetCurrentDirectoryW(path);
}

static void note(const char *a, const char *name, const char *b) {
    memmove(msgs, msgs+1, sizeof msgs - sizeof msgs[0]);
    snprintf(msgs[4].a, 64, "%s", a);
    snprintf(msgs[4].name, MAX_PATH, "%s", name);
    snprintf(msgs[4].b, 64, "%s", b);
}
static void scan_files(void) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA("*.bin", &fd);
    nfiles = 0; scroll = 0;
    if (h == INVALID_HANDLE_VALUE) return;
    do strcpy(files[nfiles++], fd.cFileName);
    while (nfiles < 200 && FindNextFileA(h, &fd));
    FindClose(h);
}
static void load(void) {
    FILE *f = fopen(file_name, "rb");
    count = 0; duration = 0;
    if (!f) { note("New scroll: ", file_name, ""); return; }
    if (fread(&duration, sizeof duration, 1, f) != 1 ||
        fread((void*)&count, sizeof count, 1, f) != 1 ||
        count < 0 || count > MAX_EVENTS ||
        fread(ev, sizeof(Event), count, f) != (size_t)count) count = 0;
    fclose(f);
    note("Now selected: ", file_name, count ? "" : " (empty)");
}
static void save(void) {
    int n = count;
    FILE *f = fopen(file_name, "wb");
    if (!f) { note("Could not save ", file_name, ""); return; }
    fwrite(&duration, sizeof duration, 1, f);
    fwrite(&n, sizeof n, 1, f);
    fwrite(ev, sizeof(Event), n, f);
    fclose(f);
    note("Saved to ", file_name, "");
    scan_files();
}
static void command(int c) {
    if (c == '=') { locked = !locked; note(locked ? "Keylock enabled" : "Keylock disabled", "", ""); }
    else if (c == 'C') memset(msgs, 0, sizeof msgs);
    else if (c == 'O') {
        if (playing) InterlockedExchange(&abort_play, 1);
        else if (recording) { recording = 0; note("Recording discarded.", "", ""); load(); }
    } else if (playing) return;
    else if (c == 'K') {
        if (!recording) {
            count = 0; rec_start.QuadPart = now(); recording = 1;
            note("Recording into ", file_name, "");
        } else {
            recording = 0; duration = now() - rec_start.QuadPart; save();
        }
    } else if (recording) return;
    else if (c == 'P') {
        typing = 1; typed[0] = 0; scan_files();
        ShowWindow(win, SW_RESTORE); SetForegroundWindow(win);
    } else if (c == 'J' || c == 'L') {
        if (!count) { note("Nothing to play in ", file_name, ""); return; }
        abort_play = 0; play_start = 0; pass_no = 0; looping = c == 'L';
        playing = 1;
        note("NOW PLAYING: ", file_name, "");
        HANDLE h = CreateThread(NULL, 0, play, (LPVOID)(INT_PTR)looping, 0, NULL);
        if (h) CloseHandle(h); else playing = 0;
    }
}
static LRESULT CALLBACK hook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        LONGLONG t = now();
        KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)lp;
        DWORD vk = k->vkCode;
        static int held[256], eaten[256];
        if (!(k->flags & LLKHF_INJECTED) && !typing) {
            int up = (k->flags & LLKHF_UP) != 0, i = vk & 255;
            int c = vk == VK_OEM_PLUS ? '=' : (int)vk;
            int hot = (c == '=' && !(GetAsyncKeyState(VK_SHIFT) & 0x8000)) ||
                (!locked && (c=='J' || c=='K' || c=='L' || c=='O' || c=='P'));
            if (up) {
                held[i] = 0;
                if (eaten[i]) { eaten[i] = 0; return 1; }
            } else {
                int first = !held[i];
                held[i] = 1;
                if (c == 'C' && first && !(GetAsyncKeyState(VK_CONTROL) & 0x8000))
                    PostMessage(win, WM_KEYCMD, 'C', 0);
                if (hot || eaten[i]) {
                    eaten[i] = 1;
                    if (first) PostMessage(win, WM_KEYCMD, c, 0);
                    return 1;
                }
            }
            if (recording && count < MAX_EVENTS) {
                Event e = {0};
                e.t = t - rec_start.QuadPart;
                e.vk = (WORD)vk; e.scan = (WORD)k->scanCode; e.flags = k->flags;
                ev[count++] = e;
            }
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}
/* Hooks get their own thread so drawing never disturbs the timing */
static DWORD WINAPI hooks(LPVOID unused) {
    MSG m;
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    if (!SetWindowsHookEx(WH_KEYBOARD_LL, hook, GetModuleHandle(NULL), 0) ||
        !SetWindowsHookEx(WH_MOUSE_LL, mouse_hook, GetModuleHandle(NULL), 0))
        MessageBoxA(win, "Could not start input capture.", "rmv6", MB_OK);
    while (GetMessage(&m, NULL, 0, 0) > 0) DispatchMessage(&m);
    return 0;
}

/* ---------- painting ---------- */
static void box(HDC d, int x, int y, int w, int h, COLORREF c, int round) {
    SelectObject(d, GetStockObject(DC_BRUSH)); SelectObject(d, GetStockObject(DC_PEN));
    SetDCBrushColor(d, c); SetDCPenColor(d, c);
    RoundRect(d, x, y, x+w, y+h, round, round);
}
static void tri(HDC d, int x1,int y1,int x2,int y2,int x3,int y3, COLORREF c) {
    POINT p[3] = {{x1,y1},{x2,y2},{x3,y3}};
    box(d, 0,0,0,0, c, 0); Polygon(d, p, 3);
}
static int text(HDC d, int x, int y, const char *s, int size, COLORREF c) {
    HFONT f = CreateFontA(-size,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,
                          CLEARTYPE_QUALITY,0,"Palatino Linotype");
    HGDIOBJ old = SelectObject(d, f);
    SIZE z;
    SetTextColor(d, c); TextOutA(d, x, y, s, strlen(s));
    GetTextExtentPoint32A(d, s, strlen(s), &z);
    SelectObject(d, old); DeleteObject(f);
    return x + z.cx;
}
#define INK RGB(214,238,245)      /* moonlight text */
#define STONE RGB(32,46,80)
#define AMBER RGB(196,112,46)
#define CREAM RGB(232,226,212)
#define BLUE RGB(135,206,250)
#define NAVY RGB(24,35,64)
#define NIGHT RGB(14,21,40)
/* Optional animated background: background.gif next to the .exe */
static GpImage *gif;
static UINT frames, frame;
static PropertyItem *delays;
static DWORD next_frame;
static const GUID TIME_DIM =
    {0x6aedbd6d,0x3fb5,0x418a,{0x83,0xa6,0x7f,0x45,0x22,0x9d,0xc8,0x72}};

static void load_gif(void) {
    static ULONG_PTR token;
    GdiplusStartupInput in = {1, NULL, FALSE, FALSE};
    UINT size = 0;
    if (GdiplusStartup(&token, &in, NULL) != Ok) return;
    if (GdipLoadImageFromFile(L"background.gif", &gif) != Ok) { gif = NULL; return; }
    if (GdipImageGetFrameCount(gif, &TIME_DIM, &frames) != Ok) frames = 1;
    if (GdipGetPropertyItemSize(gif, PropertyTagFrameDelay, &size) == Ok && size) {
        delays = malloc(size);
        if (delays && GdipGetPropertyItem(gif, PropertyTagFrameDelay, size, delays) != Ok) {
            free(delays); delays = NULL;
        }
    }
}

static int draw_gif(HDC d) {
    GpGraphics *g;
    UINT w = 0, h = 0;
    if (!gif) return 0;
    GdipGetImageWidth(gif, &w);
    GdipGetImageHeight(gif, &h);
    if (!w || !h) return 0;
    if (frames > 1 && GetTickCount() >= next_frame) {
        frame = (frame + 1) % frames;
        GdipImageSelectActiveFrame(gif, &TIME_DIM, frame);
        DWORD ms = delays && frame < delays->length / 4
                 ? ((DWORD*)delays->value)[frame] * 10 : 100;
        next_frame = GetTickCount() + (ms < 20 ? 100 : ms);
    }
    /* fill the whole banner, cropping the edges rather than stretching */
    double sx = 760.0 / w, sy = 428.0 / h, k = sx > sy ? sx : sy;
    int dw = (int)(w * k + 1), dh = (int)(h * k + 1);
    if (GdipCreateFromHDC(d, &g) != Ok) return 0;
    GdipDrawImageRectI(g, gif, (760 - dw) / 2, (428 - dh) / 2, dw, dh);
    GdipDeleteGraphics(g);
    return 1;
}

static void title(HDC d) {          /* dark shadow keeps it readable */
    text(d, 30, 24, "rmv6 Macro Recorder", 36, RGB(20,15,30));
    text(d, 28, 22, "rmv6 Macro Recorder", 36, RGB(245,232,200));
}

static void scene(HDC d, int tick) {
    for (int y = 0; y < 250; y += 2)      /* twilight sky */
        box(d, 0, y, 761, 3, RGB(35+y*3/4, 45+y/2, 95+y/4), 0);
    for (int i = 0; i < 40; i++)          /* twinkling stars */
        if ((tick/8 + i) % 11) box(d, (i*137)%750, (i*53)%110, 3, 3, CREAM, 3);
    box(d, 610, 35, 60, 60, RGB(255,240,200), 60);      /* moon */
    for (int i = 0; i < 3; i++) {         /* drifting clouds */
        int x = (tick/3 + i*290) % 900 - 120, y = 60 + i*28;
        box(d, x, y, 100, 20, RGB(190,160,185), 20);
        box(d, x+22, y-10, 48, 26, RGB(190,160,185), 26);
    }
    box(d, -150, 190, 560, 200, RGB(52,82,78), 400);    /* hills */
    box(d, 330, 175, 600, 220, RGB(42,70,68), 420);
    COLORREF stone = RGB(70,66,92);                     /* castle */
    box(d, 480, 130, 150, 80, stone, 0);
    for (int i = 0; i < 8; i++) box(d, 482+i*19, 121, 11, 12, stone, 0);
    for (int i = 0; i < 3; i++) {
        int x = 462 + i*78, top = i == 1 ? 80 : 108;
        box(d, x, top, 34, 210-top, stone, 0);
        tri(d, x-6, top, x+17, top-34, x+40, top, RGB(150,70,70));
        box(d, x+16, top-52, 2, 20, CREAM, 0);
        tri(d, x+18, top-52, x+38 + (tick/10+i)%2*4, top-47, x+18, top-42, RGB(220,180,80));
        box(d, x+12, top+16, 10, 18, RGB(255, 190 + (tick+i*7)%20*2, 90), 10);
    }
    box(d, 538, 172, 34, 50, RGB(45,30,30), 30);
}
static const char *labels[5] = {"Record  [K]","Play  [J]","Loop  [L]","Abort  [O]","Lock  [=]"};
static void shade(HDC d, int x, int y, int w, int h) {
    HDC m = CreateCompatibleDC(d);
    HBITMAP b = CreateCompatibleBitmap(d, 1, 1);
    HGDIOBJ old = SelectObject(m, b);
    BLENDFUNCTION f = {AC_SRC_OVER, 0, 170, 0};   /* about two thirds solid */
    SetPixel(m, 0, 0, NAVY);
    AlphaBlend(d, x, y, w, h, m, 0, 0, 1, 1, f);
    SelectObject(m, old); DeleteObject(b); DeleteDC(m);
}
static void panel(HDC d, int x, int y, int w, int h) {
    if (compact) { shade(d, x, y, w, h); return; }
    box(d, x-1, y-1, w+2, h+2, RGB(62,88,132), 16);
    box(d, x, y, w, h, NAVY, 14);
}
static void paint(HDC d) {
    static int tick;
    char s[300];
    SetBkMode(d, TRANSPARENT);
    ++tick;
    box(d, 0, 0, 761, 430, RGB(35,45,95), 0);
    if (!draw_gif(d)) {
        SetWindowOrgEx(d, 0, -OFF, NULL);
        scene(d, tick);
    }
    SetWindowOrgEx(d, 0, -353, NULL);       /* title sits low, clear of the moon */
    if (!compact) title(d);
    SetWindowOrgEx(d, 0, 0, NULL);
    box(d, 10, 10, 32, 28, AMBER, 8);           /* size toggle */
    box(d, 12, 12, 28, 24, NIGHT, 6);
    if (compact) box(d, 16, 16, 20, 16, CREAM, 0);
    else box(d, 21, 20, 10, 8, CREAM, 0);
    if (typing == 2) snprintf(s, sizeof s, "Times to play: %s_", typed);
    else snprintf(s, sizeof s, "Times to play: %d", plays);
    text(d, 580, 14, s, 19, RGB(20,15,30));     /* shadow */
    text(d, 578, 12, s, 19, CREAM);
    SetWindowOrgEx(d, 0, -off, NULL);       /* controls: below, or over, the picture */
    if (!compact) {
        box(d, 0, 245, 761, 320, NIGHT, 0);
        box(d, 0, 245, 761, 3, AMBER, 0);       /* lantern-lit edge */
    }
    for (int i = 0; i < 5; i++) {
        int on = (i==0 && recording) || (i==2 && playing && looping) || (i==4 && locked);
        box(d, 20+i*145, 262, 136, 50, AMBER, 16);
        box(d, 23+i*145, 265, 130, 44, on ? RGB(232,145,60) : STONE, 12);
        text(d, 40+i*145, 275, i==0 && recording ? "Save  [K]" : labels[i], 18, on ? NIGHT : INK);
    }
    panel(d, 20, 322, 720, 72);
    int x = text(d, 34, 328, recording ? "Recording into: " : playing ? "NOW PLAYING: " : "Selected file: ", 19, CREAM);
    text(d, x, 328, file_name, 19, BLUE);
    double done = 0;
    if (playing && play_start && duration > 0) done = (double)(now()-play_start)/duration;
    if (done > 1) done = 1;
    box(d, 34, 362, 440, 18, RGB(70,78,110), 10);
    if (done > 0.02) box(d, 34, 362, (int)(440*done), 18, RGB(232,145,60), 10);
    if (recording) snprintf(s, sizeof s, "%.1f s, %d events", (double)(now()-rec_start.QuadPart)/freq.QuadPart, count);
    else if (playing && looping) snprintf(s, sizeof s, "%d%%   loops done: %d", (int)(done*100), pass_no > 0 ? pass_no-1 : 0);
    else if (playing && plays > 1)
        snprintf(s, sizeof s, "%d%%   play %d of %d", (int)(done*100),
                 pass_no > 0 ? pass_no : 1, plays);
    else snprintf(s, sizeof s, "%d%%", (int)(done*100));
    text(d, 488, 359, s, 17, CREAM);
    panel(d, 20, 402, 270, 146);
    if (typing == 1) { snprintf(s, sizeof s, "Name: %s_", typed); text(d, 34, 408, s, 17, BLUE); }
    else text(d, 34, 408, "Saved Macros  [P] new", 17, CREAM);
    for (int i = 0; i < 5 && i+scroll < nfiles; i++) {
        if (!_stricmp(files[i+scroll], file_name)) text(d, 30, 432+i*22, ">", 16, CREAM);
        text(d, 46, 432+i*22, files[i+scroll], 16, BLUE);
    }
    panel(d, 302, 402, 438, 146);
    for (int i = 0; i < 5; i++) {
        x = text(d, 316, 432+i*22, msgs[i].a, 16, CREAM);
        x = text(d, x, 432+i*22, msgs[i].name, 16, BLUE);
        text(d, x, 432+i*22, msgs[i].b, 16, CREAM);
    }
}
static int dpi = 96;
static void select_file(const char *n) {
    snprintf(file_name, sizeof file_name, "%s", n);
    load(); scan_files();
}
static int height(void) { return compact ? 428 : WIN_H; }
static void toggle_size(HWND h) {
    compact = !compact;
    off = compact ? -132 : OFF;
    dpi = compact ? full_dpi * 3 / 4 : full_dpi;
    RECT r = {0, 0, MulDiv(760, dpi, 96), MulDiv(height(), dpi, 96)};
    AdjustWindowRect(&r, (DWORD)GetWindowLongA(h, GWL_STYLE), FALSE);
    SetWindowPos(h, NULL, 0, 0, r.right-r.left, r.bottom-r.top,
                 SWP_NOMOVE | SWP_NOZORDER);
    InvalidateRect(h, NULL, FALSE);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_KEYCMD: command((int)w); return 0;
    case WM_DONE:
        play_start = 0;
        note(l ? "Playback stopped." : "Playback complete.", "", "");
        if ((int)w >= 0) { char s[32]; snprintf(s, 32, "Loops completed: %d", (int)w); note(s, "", ""); }
        return 0;
    case WM_TIMER: InvalidateRect(h, NULL, FALSE); return 0;
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONDOWN: {
        int x = MulDiv((short)LOWORD(l), 96, dpi), y = MulDiv((short)HIWORD(l), 96, dpi) - off;
        int py = y + off;
        if (x >= 10 && x < 42 && py >= 10 && py < 38) { toggle_size(h); return 0; }
        if (typing == 2) typing = 0;
        if (py >= 8 && py < 42 && x >= 570) {
            if (!playing && !recording) { typing = 2; typed[0] = 0; SetFocus(h); }
        }
        else if (y >= 262 && y < 312 && x >= 20 && x < 740) {
            int b = (x-20)/145;
            typing = 0;
            command("KJLO="[b]);
            /* hand focus back to your other window */
            if (b < 3 && (recording || playing)) ShowWindow(h, SW_MINIMIZE);
        } else if (x >= 20 && x < 290 && y >= 432 && !recording && !playing) {
            int i = (y-432)/22;
            if (i < 5 && i+scroll < nfiles) { typing = 0; select_file(files[i+scroll]); }
        }
        return 0; }
    case WM_MOUSEWHEEL:
        scroll += GET_WHEEL_DELTA_WPARAM(w) > 0 ? -1 : 1;
        if (scroll > nfiles-5) scroll = nfiles-5;
        if (scroll < 0) scroll = 0;
        return 0;
    case WM_KILLFOCUS: typing = 0; return 0;
    case WM_CHAR:
        if (typing == 2) {             /* typing the number of plays */
            size_t n = strlen(typed);
            if (w == 13) { if (atoi(typed) > 0) plays = atoi(typed); typing = 0; }
            else if (w == 27) typing = 0;
            else if (w == 8) { if (n) typed[n-1] = 0; }
            else if (w >= '0' && w <= '9' && n < 4) { typed[n] = (char)w; typed[n+1] = 0; }
        } else if (typing) {
            size_t n = strlen(typed);
            if (w == 13) {
                typing = 0;
                if (n) {
                    char name[MAX_PATH];
                    snprintf(name, MAX_PATH, "%s%s", typed,
                             n >= 4 && !_stricmp(typed+n-4, ".bin") ? "" : ".bin");
                    select_file(name);
                }
            } else if (w == 27) typing = 0;
            else if (w == 8) { if (n) typed[n-1] = 0; }
            else if (w >= 32 && w < 127 && n < sizeof typed - 1 && !strchr("\\/:*?\"<>|", (int)w)) {
                typed[n] = (char)w; typed[n+1] = 0;
            }
        }
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {                      /* draw off screen: no flicker */
        PAINTSTRUCT ps;
        HDC d = BeginPaint(h, &ps), mem = CreateCompatibleDC(d);
        int W = MulDiv(760, dpi, 96), H = MulDiv(height(), dpi, 96);
        HBITMAP bmp = CreateCompatibleBitmap(d, W, H);
        HGDIOBJ old = SelectObject(mem, bmp);
        SetMapMode(mem, MM_ANISOTROPIC);
        SetWindowExtEx(mem, 96, 96, NULL); SetViewportExtEx(mem, dpi, dpi, NULL);
        paint(mem);
        SetWindowOrgEx(mem, 0, 0, NULL);  /* undo paint offsets before copying */
        SetMapMode(mem, MM_TEXT);
        BitBlt(d, 0, 0, W, H, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old); DeleteObject(bmp); DeleteDC(mem);
        EndPaint(h, &ps);
        return 0; }
    case WM_DESTROY: abort_play = 1; PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, w, l);
}
int WINAPI WinMain(HINSTANCE in, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)cmd;
    set_dpi_aware();
    use_exe_folder();
    QueryPerformanceFrequency(&freq);
    timeBeginPeriod(1);
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    HDC sd = GetDC(NULL); dpi = GetDeviceCaps(sd, LOGPIXELSX); ReleaseDC(NULL, sd);
    RECT work;   /* shrink to fit if Windows scaling would push it off screen */
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) {
        int fit = (work.bottom - work.top) * 96 / (WIN_H + 40);
        if (dpi > fit) dpi = fit;
    }
    full_dpi = dpi;
    WNDCLASSA wc = {0};
    wc.lpfnWndProc = proc; wc.hInstance = in; wc.lpszClassName = "rmv6"; wc.style = CS_DBLCLKS;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hIcon = LoadIconA(in, MAKEINTRESOURCEA(1));
    RegisterClassA(&wc);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = {0, 0, MulDiv(760, dpi, 96), MulDiv(WIN_H, dpi, 96)};
    AdjustWindowRect(&r, style, FALSE);
    win = CreateWindowA("rmv6", "rmv6 Macro Recorder", style, CW_USEDEFAULT, CW_USEDEFAULT,
                        r.right-r.left, r.bottom-r.top, NULL, NULL, in, NULL);
    load(); scan_files();
    load_gif();
    ShowWindow(win, show);
    SetTimer(win, 1, 40, NULL);
    CloseHandle(CreateThread(NULL, 0, hooks, NULL, 0, NULL));
    MSG m;
    while (GetMessage(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessage(&m); }
    timeEndPeriod(1);
    return 0;
}
