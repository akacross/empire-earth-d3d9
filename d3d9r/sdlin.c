/* Keyboard and mouse through SDL3 (falling back to SDL2) instead of DirectInput.
 *
 * Low-Level Engine.dll's ISInitialize (0x100394a7) is the game's only DirectInput user. It calls
 * DirectInputCreateA(0x700), creates GUID_SysKeyboard (c_dfDIKeyboard, NONEXCLUSIVE|FOREGROUND) and
 * GUID_SysMouse (c_dfDIMouse, EXCLUSIVE|FOREGROUND), both with a 256-entry buffer. ISKeyboard::Refresh and
 * ISMouse::Refresh read the buffer (GetDeviceData; DI_BUFFEROVERFLOW makes them re-read GetDeviceState);
 * ISMouse takes buttons and the wheel (DIMOFS_Z) from the buffer and X/Y from GetDeviceState, which as in
 * DirectInput returns the movement since the previous GetDeviceState call. Resume/Suspend call
 * SetCooperativeLevel, Acquire and Unacquire.
 *
 * DirectInputCreateA in that DLL's import table is pointed at a stand-in with exactly those semantics, fed
 * by SDL events. SDL wraps the game's own window and leaves its message loop alone
 * (SDL_WINDOWS_ENABLE_MESSAGELOOP=0): SDL's window procedure sees the messages the game dispatches.
 *   - Fullscreen: SDL relative mouse mode while the mouse is acquired (raw movement, cursor hidden and kept in
 *     the window), as DirectInput's exclusive mode.
 *   - D9R_WINDOWED: the game's cursor follows the system pointer, scaled from the window's client area to the
 *     back buffer, steered by where the game draws its cursor (g_cursor_x/y, as tools/game-ctl.sh "move").
 * D9R_INPUT=sdl3|sdl2|dinput picks a backend (default: SDL3, else SDL2, else the real DirectInput). The SDL DLLs
 * are loaded from <game>\d3d9-renderer\ first. If SDL can't wrap the window, the devices fall back to real
 * DirectInput devices. */
#include "d9r.h"
#include "sdlin.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

#define DI_OK_ 0
#define DI_BUFFEROVERFLOW_ 1
#define DIERR_NOTACQUIRED_ ((long)0x8007000CL)
#define DIERR_INVALIDPARAM_ ((long)0x80070057L)
#define DIERR_NOINTERFACE_ ((long)0x80004002L)
#define DIERR_UNSUPPORTED_ ((long)0x80004001L)
#define DIERR_DEVICENOTREG_ ((long)0x80040154L)
#define DIGDD_PEEK_ 1

typedef long (__stdcall *Create_t)(HINSTANCE, DWORD, void **, void *);
static Create_t o_create;
static const SdlBackend *g_be;
static int g_attached = -1;                       /* -1 not yet, 0 failed, 1 SDL wraps the window */
static HWND g_hwnd;
static DWORD g_wnd_tid;
static int g_focus;
static unsigned g_game_w, g_game_h;
static CRITICAL_SECTION g_cs;
int d9_windowed(void);
extern volatile LONG g_cursor_x, g_cursor_y;
extern volatile DWORD g_cursor_frame;

void sdlin_set_game_size(unsigned w, unsigned h) { g_game_w = w; g_game_h = h; }

/* ------------------------------------------------------------------ SDL scancode -> DIK */
static const uint8_t sdl_to_dik[256] = {
    [4] = 0x1E, [5] = 0x30, [6] = 0x2E, [7] = 0x20, [8] = 0x12, [9] = 0x21, [10] = 0x22, [11] = 0x23,
    [12] = 0x17, [13] = 0x24, [14] = 0x25, [15] = 0x26, [16] = 0x32, [17] = 0x31, [18] = 0x18, [19] = 0x19,
    [20] = 0x10, [21] = 0x13, [22] = 0x1F, [23] = 0x14, [24] = 0x16, [25] = 0x2F, [26] = 0x11, [27] = 0x2D,
    [28] = 0x15, [29] = 0x2C,
    [30] = 0x02, [31] = 0x03, [32] = 0x04, [33] = 0x05, [34] = 0x06, [35] = 0x07, [36] = 0x08, [37] = 0x09,
    [38] = 0x0A, [39] = 0x0B,
    [40] = 0x1C, [41] = 0x01, [42] = 0x0E, [43] = 0x0F, [44] = 0x39, [45] = 0x0C, [46] = 0x0D, [47] = 0x1A,
    [48] = 0x1B, [49] = 0x2B, [50] = 0x2B, [51] = 0x27, [52] = 0x28, [53] = 0x29, [54] = 0x33, [55] = 0x34,
    [56] = 0x35, [57] = 0x3A,
    [58] = 0x3B, [59] = 0x3C, [60] = 0x3D, [61] = 0x3E, [62] = 0x3F, [63] = 0x40, [64] = 0x41, [65] = 0x42,
    [66] = 0x43, [67] = 0x44, [68] = 0x57, [69] = 0x58,
    [70] = 0xB7, [71] = 0x46, [72] = 0xC5, [73] = 0xD2, [74] = 0xC7, [75] = 0xC9, [76] = 0xD3, [77] = 0xCF,
    [78] = 0xD1, [79] = 0xCD, [80] = 0xCB, [81] = 0xD0, [82] = 0xC8,
    [83] = 0x45, [84] = 0xB5, [85] = 0x37, [86] = 0x4A, [87] = 0x4E, [88] = 0x9C,
    [89] = 0x4F, [90] = 0x50, [91] = 0x51, [92] = 0x4B, [93] = 0x4C, [94] = 0x4D, [95] = 0x47, [96] = 0x48,
    [97] = 0x49, [98] = 0x52, [99] = 0x53, [100] = 0x56, [101] = 0xDD, [103] = 0x8D /* KP_EQUALS */,
    [104] = 0x64, [105] = 0x65, [106] = 0x66,
    [224] = 0x1D, [225] = 0x2A, [226] = 0x38, [227] = 0xDB, [228] = 0x9D, [229] = 0x36, [230] = 0xB8, [231] = 0xDC,
};

/* ------------------------------------------------------------------ device state */
typedef struct { DWORD ofs, data, time, seq; } DIOD;          /* DIDEVICEOBJECTDATA (DirectInput 7, 16 bytes) */
typedef struct {
    DIOD q[256];
    unsigned head, n, cap;
    int overflow;
} Queue;
static DWORD g_seq;

static void q_push(Queue *q, DWORD ofs, DWORD data)
{
    if (q->n >= q->cap) { q->overflow = 1; return; }          /* DirectInput drops new data when full */
    DIOD *e = &q->q[(q->head + q->n) % 256];
    e->ofs = ofs; e->data = data; e->time = GetTickCount(); e->seq = ++g_seq;
    q->n++;
}

typedef struct FakeDev {
    void **vt;
    LONG ref;
    int type;                                     /* 2 mouse, 3 keyboard */
    int acquired;
    DWORD coop;
    HWND hwnd;
    Queue q;
    void *real;                                   /* set when this device fell back to real DirectInput */
    const void *fmt;
} FakeDev;

static FakeDev g_kbd = {.type = 3, .q.cap = 256}, g_mouse = {.type = 2, .q.cap = 256};
static uint8_t g_keys[256];
static uint8_t g_btn[4];
static float g_mx, g_my, g_mz;                    /* movement since the last GetDeviceState, back-buffer pixels */
static float g_px = -1, g_py = -1;                /* system pointer in the client area (windowed) */
static DWORD g_ptime;
static int g_relative, g_cursor_hidden;
static unsigned g_nev;

/* ------------------------------------------------------------------ event sinks */
static float scale_x(void)
{
    RECT r;
    if (!g_hwnd || !GetClientRect(g_hwnd, &r) || r.right <= 0 || !g_game_w) return 1.0f;
    return (float)g_game_w / (float)r.right;
}
static float scale_y(void)
{
    RECT r;
    if (!g_hwnd || !GetClientRect(g_hwnd, &r) || r.bottom <= 0 || !g_game_h) return 1.0f;
    return (float)g_game_h / (float)r.bottom;
}

void sdlin_ev_key(int sc, int down)
{
    if (sc < 0 || sc > 255 || !sdl_to_dik[sc]) return;
    int k = sdl_to_dik[sc];
    if (g_nev++ < 30) d9log("sdl input: key sdl %d -> DIK %02x %s", sc, k, down ? "down" : "up");
    if (!!g_keys[k] == !!down) return;
    g_keys[k] = down ? 0x80 : 0;
    if (g_kbd.acquired && !g_kbd.real) q_push(&g_kbd.q, (DWORD)k, g_keys[k]);
}

/* D9R_CTL "key DIK": a key press on the SDL keyboard stand-in; returns 0 when that isn't the game's keyboard */
int sdlin_key_dik(int k, int down)
{
    if (k <= 0 || k > 255 || !g_kbd.acquired || g_kbd.real) return 0;
    if (!!g_keys[k] == !!down) return 1;
    g_keys[k] = down ? 0x80 : 0;
    q_push(&g_kbd.q, (DWORD)k, g_keys[k]);
    return 1;
}

/* D9R_CTL posts window messages along with its synthetic clicks; SDL would read them as real mouse input at
 * window (not game) coordinates and press the button a second time, so its mouse events are dropped meanwhile */
static volatile DWORD g_synth_until;
void sdlin_synthetic(DWORD ms) { g_synth_until = GetTickCount() + ms; }
static int synthetic(void) { return (LONG)(g_synth_until - GetTickCount()) > 0; }
void sdlin_ev_motion(float x, float y, float dx, float dy)
{
    if (synthetic()) return;
    g_mx += dx * scale_x(); g_my += dy * scale_y();
    g_px = x; g_py = y; g_ptime = GetTickCount();
    /* DirectInput buffers movement too, and ISMouse::Refresh reads GetDeviceState only when the buffer gave it
     * at least one event; the values themselves aren't used */
    if (g_mouse.acquired && !g_mouse.real && !g_focus) {
        if (dx) q_push(&g_mouse.q, 0, (DWORD)(LONG)lrintf(dx));
        if (dy) q_push(&g_mouse.q, 4, (DWORD)(LONG)lrintf(dy));
    }
}

void sdlin_ev_button(int b, int down)
{
    if (synthetic()) return;
    int i = b == 1 ? 0 : b == 3 ? 1 : b == 2 ? 2 : b == 4 ? 3 : -1;   /* SDL left, middle, right, X1 -> DI 0, 2, 1, 3 */
    if (i < 0) return;
    if (g_nev++ < 30) d9log("sdl input: button %d %s", i, down ? "down" : "up");
    if (!!g_btn[i] == !!down) return;
    g_btn[i] = down ? 0x80 : 0;
    if (g_mouse.acquired && !g_mouse.real) q_push(&g_mouse.q, 12 + (DWORD)i, g_btn[i]);
}

void sdlin_ev_wheel(float dy)
{
    LONG z = (LONG)lrintf(dy * 120.0f);
    if (!z) return;
    g_mz += (float)z;
    if (g_mouse.acquired && !g_mouse.real) q_push(&g_mouse.q, 8, (DWORD)z);
}

static void mouse_mode(void);
void sdlin_ev_focus(int on)
{
    if (g_focus == on) return;
    g_focus = on;
    d9log("sdl input: focus %s", on ? "gained" : "lost");
    if (!on) {                                    /* nothing stays held while another window has the keyboard */
        for (int k = 0; k < 256; k++) if (g_keys[k]) { g_keys[k] = 0; if (g_kbd.acquired) q_push(&g_kbd.q, (DWORD)k, 0); }
        for (int i = 0; i < 4; i++) if (g_btn[i]) { g_btn[i] = 0; if (g_mouse.acquired) q_push(&g_mouse.q, 12 + (DWORD)i, 0); }
        g_px = g_py = -1;
    }
    mouse_mode();
}

static void attach_now(void);
static char g_be_path[MAX_PATH * 2];
static LONG g_mouse_reads;
static void pump(void)
{
    /* attach from the game loop only: the mouse is being read, so ISInitialize is done and gISMouse is set */
    if (g_attached < 0 && g_hwnd && g_mouse.acquired && g_mouse_reads > 1) attach_now();
    if (g_attached != 1) return;
    EnterCriticalSection(&g_cs);
    g_be->pump(GetCurrentThreadId() == g_wnd_tid);
    LeaveCriticalSection(&g_cs);
}

/* ------------------------------------------------------------------ real DirectInput fallback */
static void *g_real_di;
static void *real_di(void)
{
    if (!g_real_di && o_create) o_create(GetModuleHandleA(NULL), 0x700, &g_real_di, NULL);
    return g_real_di;
}
#define RVT(d) (*(void ***)(d)->real)
static int to_real(FakeDev *d)
{
    if (d->real) return 1;
    void *di = real_di();
    static const GUID kbd = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    static const GUID mouse = {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    void *r = NULL;
    if (!di || ((long (__stdcall *)(void *, const GUID *, void **, void *))(*(void ***)di)[3])(di, d->type == 3 ? &kbd : &mouse, &r, NULL) < 0 || !r) {
        d9log("sdl input: no real DirectInput device to fall back to");
        return 0;
    }
    d->real = r;
    if (d->fmt) ((long (__stdcall *)(void *, const void *))RVT(d)[11])(r, d->fmt);
    DWORD prop[5] = {0x14, 0x10, 0, 0, 256};
    ((long (__stdcall *)(void *, const GUID *, void *))RVT(d)[6])(r, (const GUID *)1, prop);   /* DIPROP_BUFFERSIZE */
    if (d->hwnd) ((long (__stdcall *)(void *, HWND, DWORD))RVT(d)[13])(r, d->hwnd, d->coop);
    d9log("sdl input: %s falls back to real DirectInput", d->type == 3 ? "keyboard" : "mouse");
    return 1;
}

/* ------------------------------------------------------------------ IDirectInputDeviceA stand-in */
static long __stdcall dev_qi(FakeDev *d, const GUID *iid, void **out)
{
    if (d->real) return ((long (__stdcall *)(void *, const GUID *, void **))RVT(d)[0])(d->real, iid, out);
    d9log("sdl input: device QueryInterface %08lx", iid ? iid->Data1 : 0);
    static const GUID unk = {0, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};
    static const GUID dev_a = {0x5944E680, 0xC92E, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    if (iid && (!memcmp(iid, &unk, sizeof unk) || !memcmp(iid, &dev_a, sizeof dev_a))) { InterlockedIncrement(&d->ref); *out = d; return 0; }
    *out = NULL;
    return DIERR_NOINTERFACE_;
}
static ULONG __stdcall dev_addref(FakeDev *d) { return (ULONG)InterlockedIncrement(&d->ref); }
static ULONG __stdcall dev_release(FakeDev *d)
{
    LONG r = InterlockedDecrement(&d->ref);
    if (r <= 0) {                                 /* static object: just stop delivering */
        d->acquired = 0; d->ref = 0;
        if (d->real) { ((ULONG (__stdcall *)(void *))RVT(d)[2])(d->real); d->real = NULL; }
    }
    return (ULONG)(r < 0 ? 0 : r);
}
static long __stdcall dev_getcaps(FakeDev *d, DWORD *caps)
{
    if (d->real) return ((long (__stdcall *)(void *, DWORD *))RVT(d)[3])(d->real, caps);
    if (!caps || caps[0] < 24) return DIERR_INVALIDPARAM_;
    DWORD sz = caps[0];
    memset(caps, 0, sz);
    caps[0] = sz;
    caps[1] = 1;                                  /* DIDC_ATTACHED */
    caps[2] = d->type == 2 ? (2 | 1 << 8) : (3 | 4 << 8);   /* DIDEVTYPE_MOUSE / KEYBOARD, PC enhanced */
    caps[3] = d->type == 2 ? 3 : 0;               /* axes */
    caps[4] = d->type == 2 ? 4 : 256;             /* buttons */
    return 0;
}
static long __stdcall dev_enumobjects(FakeDev *d, void *cb, void *ref, DWORD flags)
{
    if (d->real) return ((long (__stdcall *)(void *, void *, void *, DWORD))RVT(d)[4])(d->real, cb, ref, flags);
    return 0;
}
static long __stdcall dev_getprop(FakeDev *d, const GUID *p, DWORD *ph)
{
    if (d->real) return ((long (__stdcall *)(void *, const GUID *, DWORD *))RVT(d)[5])(d->real, p, ph);
    if ((uintptr_t)p == 1 && ph && ph[0] >= 0x14) { ph[4] = d->q.cap; return 0; }   /* DIPROP_BUFFERSIZE */
    return DIERR_UNSUPPORTED_;
}
static long __stdcall dev_setprop(FakeDev *d, const GUID *p, const DWORD *ph)
{
    if (d->real) return ((long (__stdcall *)(void *, const GUID *, const DWORD *))RVT(d)[6])(d->real, p, ph);
    if ((uintptr_t)p == 1 && ph && ph[0] >= 0x14) { d->q.cap = ph[4] > 256 ? 256 : ph[4]; return 0; }
    return 0;
}
static void mouse_mode(void)
{
    if (g_attached != 1) return;
    /* no relative mode, fullscreen either: under Wine SDL's raw relative input came in late one-count bursts and
     * then stopped (slow, then frozen mouse). The game's cursor follows the system pointer instead (place_cursor),
     * which in fullscreen is kept inside the window while the game has focus. */
    if (g_relative) { g_relative = 0; g_be->set_relative(0); }
    static int clipped;
    int want_clip = g_mouse.acquired && g_focus && !d9_windowed();
    if (want_clip) {
        RECT r; POINT o = {0, 0};
        if (GetClientRect(g_hwnd, &r) && ClientToScreen(g_hwnd, &o)) { OffsetRect(&r, o.x, o.y); ClipCursor(&r); if (!clipped) d9log("sdl input: pointer kept in the game window"); clipped = 1; }
    } else if (clipped) { ClipCursor(NULL); clipped = 0; }
    int want_hidden = g_mouse.acquired;           /* the game draws its own cursor */
    if (want_hidden != g_cursor_hidden) { g_cursor_hidden = want_hidden; g_be->show_cursor(!want_hidden); }
}
static long __stdcall dev_acquire(FakeDev *d)
{
    if (d->real) return ((long (__stdcall *)(void *))RVT(d)[7])(d->real);
    if (d->acquired) return 1;                    /* S_FALSE: already acquired */
    d->acquired = 1;
    d->q.n = 0; d->q.overflow = 0;
    if (d->type == 2) { g_mx = g_my = g_mz = 0; mouse_mode(); }
    return 0;
}
static long __stdcall dev_unacquire(FakeDev *d)
{
    if (d->real) return ((long (__stdcall *)(void *))RVT(d)[8])(d->real);
    if (!d->acquired) return 1;
    d->acquired = 0;
    if (d->type == 2) mouse_mode();
    return 0;
}

/* windowed: put the game's cursor where the system pointer is, scaled to the back buffer.
 * The game moves its cursor by (count / smallest count ever seen) * (speed + 0.0625) * 4 pixels per mouse count
 * (EXE 0x51b3cc), several pixels per count, so steering it with counts overshoots and jitters on slow moves.
 * Instead the position is written into the game's cursor object (EXE global 0x931924: floats x +4, y +8, kept in
 * [+0x18, +0x1c) x [+0x20, +0x14) by 0x51b31c), and no movement is reported. */
int input_busy(void);
/* the game's cursor object (floats: x +4, y +8, bounds bottom +0x14, left +0x18, right +0x1c, top +0x20), or NULL */
static float *cursor_obj(void)
{
    uint8_t **slot = (uint8_t **)((uint8_t *)GetModuleHandleA(NULL) + (0x931924 - 0x400000));
    float *f = (float *)*slot;
    if (!f || IsBadWritePtr(f, 0x24)) return NULL;
    float bottom = f[0x14 / 4], left = f[0x18 / 4], right = f[0x1c / 4], top = f[0x20 / 4];
    if (!(right > left && bottom > top && right - left <= 16384 && bottom - top <= 16384)) return NULL;
    return f;
}
static void cursor_put(float *f, float x, float y)
{
    float bottom = f[0x14 / 4], left = f[0x18 / 4], right = f[0x1c / 4], top = f[0x20 / 4];
    if (x < left) x = left; else if (x >= right) x = right - 1;
    if (y < top) y = top; else if (y >= bottom) y = bottom - 1;
    f[1] = x; f[2] = y;
}
/* D9R_CTL moves on the stand-in: move the game's cursor by (dx, dy) directly, as the real pointer does; counts
 * would be scaled by the game (see place_cursor). 0 when the stand-in isn't in use. */
int sdlin_nudge_cursor(LONG dx, LONG dy)
{
    if (!g_be || g_attached != 1 || g_mouse.real) return 0;
    float *f = cursor_obj();
    if (!f) return 0;
    cursor_put(f, f[1] + (float)dx, f[2] + (float)dy);
    g_mx = g_my = 0;
    return 1;
}
static int place_cursor(void)
{
    if (!g_focus || g_px < 0 || input_busy()) return 0;
    static DWORD placed_at;                       /* only after the pointer moved: a still pointer doesn't pin the
                                                   * cursor (D9R_CTL moves it between pointer moves) */
    float *f = cursor_obj();
    if (!f) return 0;
    static int logged;
    if (!logged++) d9log("sdl input: cursor placed directly (cursor object %p, bounds %.0f,%.0f-%.0f,%.0f)", (void *)f, f[6], f[8], f[7], f[5]);
    if (placed_at == g_ptime) return 1;
    placed_at = g_ptime;
    cursor_put(f, g_px * scale_x(), g_py * scale_y());
    g_mx = g_my = 0;
    return 1;
}

/* fallback when the cursor object isn't usable: steer with counts, half the error per frame, at most 96 */
static int track(LONG *dx, LONG *dy)
{
    if (!g_focus || g_px < 0 || g_cursor_x < 0) return 0;
    static DWORD last_frame, frame_seen_at;
    static LONG sx, sy;
    DWORD now = GetTickCount();
    if (g_cursor_frame != last_frame) {
        last_frame = g_cursor_frame; frame_seen_at = now;
        LONG tx = (LONG)lrintf(g_px * scale_x()), ty = (LONG)lrintf(g_py * scale_y());
        LONG ex = tx - g_cursor_x, ey = ty - g_cursor_y;
        sx = abs(ex) <= 24 ? ex : ex / 2; sy = abs(ey) <= 24 ? ey : ey / 2;
        if (sx > 96) sx = 96; else if (sx < -96) sx = -96;
        if (sy > 96) sy = 96; else if (sy < -96) sy = -96;
    }
    if (now - frame_seen_at > 250) return 0;      /* no cursor drawn lately (movie, load): plain deltas */
    *dx = sx; *dy = sy;                           /* every call until the next frame: the game keeps the last */
    return 1;
}

static long __stdcall dev_getstate(FakeDev *d, DWORD cb, void *data)
{
    if (d->real) return ((long (__stdcall *)(void *, DWORD, void *))RVT(d)[9])(d->real, cb, data);
    pump();
    if (!data) return DIERR_INVALIDPARAM_;
    if (!d->acquired) return DIERR_NOTACQUIRED_;
    EnterCriticalSection(&g_cs);
    memset(data, 0, cb);
    if (d->type == 3 && cb >= 256) memcpy(data, g_keys, 256);
    else if (d->type == 2 && cb >= 16) {
        LONG *m = data, dx = (LONG)g_mx, dy = (LONG)g_my;   /* keep the fraction for next time */
        g_mx -= (float)dx; g_my -= (float)dy;
        LONG tx, ty;
        if (place_cursor()) dx = dy = 0;
        else if (track(&tx, &ty)) { dx = tx; dy = ty; }
        m[0] = dx; m[1] = dy; m[2] = (LONG)g_mz; g_mz = 0;
        memcpy((uint8_t *)data + 12, g_btn, 4);
    }
    LeaveCriticalSection(&g_cs);
    return 0;
}

static long __stdcall dev_getdata(FakeDev *d, DWORD cbobj, void *rgdod, DWORD *inout, DWORD flags)
{
    if (d->type == 2 && !d->real) g_mouse_reads++;
    if (d->real) return ((long (__stdcall *)(void *, DWORD, void *, DWORD *, DWORD))RVT(d)[10])(d->real, cbobj, rgdod, inout, flags);
    pump();
    if (!inout) return DIERR_INVALIDPARAM_;
    if (!d->acquired) { *inout = 0; return DIERR_NOTACQUIRED_; }
    EnterCriticalSection(&g_cs);
    Queue *q = &d->q;
    LONG tx, ty;                                  /* the windowed cursor steering moves the mouse as well */
    if (d->type == 2 && place_cursor()) {}
    else if (d->type == 2 && q->n == 0 && track(&tx, &ty) && (tx || ty)) { if (tx) q_push(q, 0, (DWORD)tx); if (ty) q_push(q, 4, (DWORD)ty); }
    DWORD n = q->n < *inout ? q->n : *inout;
    if (rgdod && cbobj >= 16)
        for (DWORD i = 0; i < n; i++) {
            uint8_t *o = (uint8_t *)rgdod + i * cbobj;
            memset(o, 0, cbobj);
            memcpy(o, &q->q[(q->head + i) % 256], 16);
        }
    if (!(flags & DIGDD_PEEK_)) { q->head = (q->head + n) % 256; q->n -= n; }
    *inout = n;
    long hr = q->overflow ? DI_BUFFEROVERFLOW_ : DI_OK_;
    if (!(flags & DIGDD_PEEK_)) q->overflow = 0;
    LeaveCriticalSection(&g_cs);
    return hr;
}

static long __stdcall dev_setformat(FakeDev *d, const void *fmt)
{
    d->fmt = fmt;
    if (d->real) return ((long (__stdcall *)(void *, const void *))RVT(d)[11])(d->real, fmt);
    return 0;
}
static long __stdcall dev_setevent(FakeDev *d, HANDLE e)
{
    if (d->real) return ((long (__stdcall *)(void *, HANDLE))RVT(d)[12])(d->real, e);
    return 0;
}
/* SDL wraps the window on the first poll from the game loop, not in SetCooperativeLevel: ISInitialize sets the
 * keyboard's level before the mouse exists, and SDL2's wrapping sends the window a message that the game's
 * window procedure handles with gISMouse still NULL (crash at EXE 0x67819f) */
static void attach_now(void)
{
    if (g_attached >= 0 || !g_hwnd) return;
    g_wnd_tid = GetWindowThreadProcessId(g_hwnd, NULL);
    if (g_be->load(g_be_path)) { d9log("sdl input: using %s %s", g_be->name, g_be->version()); g_attached = g_be->attach(g_hwnd); }
    else { d9log("sdl input: %s could not be loaded", g_be_path); g_attached = 0; }
    g_focus = GetForegroundWindow() == g_hwnd;
    d9log("sdl input: %s %s window %p (window thread %lu, this thread %lu)", g_be->name,
          g_attached == 1 ? "wraps" : "could not wrap", (void *)g_hwnd, g_wnd_tid, GetCurrentThreadId());
    if (g_attached == 1) { mouse_mode(); return; }
    FakeDev *devs[2] = {&g_kbd, &g_mouse};          /* SDL can't take the window: real DirectInput devices */
    for (int i = 0; i < 2; i++)
        if (devs[i]->ref > 0 && to_real(devs[i]) && devs[i]->acquired) ((long (__stdcall *)(void *))(*(void ***)devs[i]->real)[7])(devs[i]->real);
}
static long __stdcall dev_setcoop(FakeDev *d, HWND hwnd, DWORD flags)
{
    d->hwnd = hwnd; d->coop = flags;
    if (d->real) return ((long (__stdcall *)(void *, HWND, DWORD))RVT(d)[13])(d->real, hwnd, flags);
    if (hwnd && !g_hwnd) g_hwnd = hwnd;
    return 0;
}
static long __stdcall dev_getobjinfo(FakeDev *d, void *oi, DWORD obj, DWORD how)
{
    if (d->real) return ((long (__stdcall *)(void *, void *, DWORD, DWORD))RVT(d)[14])(d->real, oi, obj, how);
    return DIERR_UNSUPPORTED_;
}
static long __stdcall dev_getdevinfo(FakeDev *d, void *di)
{
    if (d->real) return ((long (__stdcall *)(void *, void *))RVT(d)[15])(d->real, di);
    return DIERR_UNSUPPORTED_;
}
static long __stdcall dev_cpl(FakeDev *d, HWND h, DWORD f) { return 0; }
static long __stdcall dev_init(FakeDev *d, HINSTANCE h, DWORD v, const GUID *g) { return 0; }

static void *g_dev_vt[18] = {
    dev_qi, dev_addref, dev_release, dev_getcaps, dev_enumobjects, dev_getprop, dev_setprop, dev_acquire,
    dev_unacquire, dev_getstate, dev_getdata, dev_setformat, dev_setevent, dev_setcoop, dev_getobjinfo,
    dev_getdevinfo, dev_cpl, dev_init,
};

/* ------------------------------------------------------------------ IDirectInputA stand-in */
typedef struct { void **vt; LONG ref; } FakeDI;
static FakeDI g_di;
static long __stdcall di_qi(FakeDI *d, const GUID *iid, void **out) { InterlockedIncrement(&d->ref); *out = d; return 0; }
static ULONG __stdcall di_addref(FakeDI *d) { return (ULONG)InterlockedIncrement(&d->ref); }
static ULONG __stdcall di_release(FakeDI *d) { LONG r = InterlockedDecrement(&d->ref); return (ULONG)(r < 0 ? 0 : r); }
static long __stdcall di_createdev(FakeDI *d, const GUID *g, void **out, void *outer)
{
    static const GUID kbd = {0x6F1D2B61, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    static const GUID mouse = {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    if (!g || !out) return DIERR_INVALIDPARAM_;
    FakeDev *dev = !memcmp(g, &kbd, sizeof kbd) ? &g_kbd : !memcmp(g, &mouse, sizeof mouse) ? &g_mouse : NULL;
    if (!dev) {                                   /* not one of ours (no caller seen): real DirectInput */
        void *di = real_di();
        d9log("sdl input: CreateDevice %08lx passed to real DirectInput", g->Data1);
        return di ? ((long (__stdcall *)(void *, const GUID *, void **, void *))(*(void ***)di)[3])(di, g, out, outer) : DIERR_DEVICENOTREG_;
    }
    dev->vt = g_dev_vt;
    InterlockedIncrement(&dev->ref);
    *out = dev;
    d9log("sdl input: %s created", dev->type == 3 ? "keyboard" : "mouse");
    return 0;
}
static long __stdcall di_enumdevices(FakeDI *d, DWORD type, void *cb, void *ref, DWORD flags) { return 0; }
static long __stdcall di_status(FakeDI *d, const GUID *g) { return 0; }
static long __stdcall di_cpl(FakeDI *d, HWND h, DWORD f) { return 0; }
static long __stdcall di_init(FakeDI *d, HINSTANCE h, DWORD v) { return 0; }
static void *g_di_vt[8] = { di_qi, di_addref, di_release, di_createdev, di_enumdevices, di_status, di_cpl, di_init };

/* ------------------------------------------------------------------ backend choice and hook */
static int pick_backend(void)
{
    char want[16] = "";
    GetEnvironmentVariableA("D9R_INPUT", want, sizeof want);
    const SdlBackend *list[2];
    int n = 0;
#ifdef D9R_HAVE_SDL3
    if (!want[0] || !lstrcmpiA(want, "sdl3") || !lstrcmpiA(want, "sdl")) list[n++] = &sdl3_backend;
#endif
#ifdef D9R_HAVE_SDL2
    if (!want[0] || !lstrcmpiA(want, "sdl2") || !lstrcmpiA(want, "sdl")) list[n++] = &sdl2_backend;
#endif
    /* only find the DLL here; it is loaded on the game loop's first poll (attach_now): loading SDL2.dll during
     * ISInitialize leaves window messages that the game handles with gISMouse still NULL (crash at EXE 0x67819f) */
    for (int i = 0; i < n; i++) {
        char dll[64], path[MAX_PATH * 2];
        snprintf(dll, sizeof dll, "%s.dll", list[i]->name);
        snprintf(path, sizeof path, "%s\\d3d9-renderer\\%s", g_dir, dll);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES && !SearchPathA(NULL, dll, NULL, sizeof path, path, NULL)) continue;
        g_be = list[i];
        lstrcpynA(g_be_path, path, sizeof g_be_path);
        d9log("sdl input: will use %s (%s)", g_be->name, path);
        return 1;
    }
    d9log("sdl input: %s, keeping DirectInput", n ? "no SDL3 or SDL2 could be loaded" : "not selected (D9R_INPUT) or not built in");
    return 0;
}

static long __stdcall h_create(HINSTANCE hi, DWORD ver, void **out, void *outer)
{
    static int tried, ok;
    if (!tried) { tried = 1; ok = pick_backend(); }
    if (!ok) return o_create(hi, ver, out, outer);
    if (!out) return DIERR_INVALIDPARAM_;
    g_di.vt = g_di_vt;
    InterlockedIncrement(&g_di.ref);
    *out = &g_di;
    d9log("sdl input: DirectInputCreateA(%#lx) -> stand-in", ver);
    return 0;
}

void **sdlin_device_vtable(void) { return g_be ? g_dev_vt : NULL; }

void sdlin_install(void)
{
    static int done;
    if (done) return;
    done = 1;
    InitializeCriticalSection(&g_cs);
    char want[16] = "";
    GetEnvironmentVariableA("D9R_INPUT", want, sizeof want);
    if (!lstrcmpiA(want, "dinput")) { d9log("sdl input: D9R_INPUT=dinput, DirectInput kept"); return; }
    HMODULE lle = GetModuleHandleA("Low-Level Engine.dll"), di = GetModuleHandleA("dinput.dll");
    void *target = di ? (void *)GetProcAddress(di, "DirectInputCreateA") : NULL;
    if (!lle || !target) { d9log("sdl input: Low-Level Engine.dll or dinput.dll not loaded, DirectInput kept"); return; }
    uint8_t *b = (uint8_t *)lle;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR *id = (void *)(b + dd->VirtualAddress); dd->VirtualAddress && id->Name; id++) {
        if (lstrcmpiA((char *)(b + id->Name), "dinput.dll")) continue;
        for (void **slot = (void **)(b + id->FirstThunk); *slot; slot++) {
            if (*slot != target) continue;
            DWORD old;
            if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) continue;
            o_create = (Create_t)*slot;
            *slot = (void *)h_create;
            VirtualProtect(slot, sizeof *slot, old, &old);
            d9log("sdl input: Low-Level Engine.dll's DirectInputCreateA hooked");
            return;
        }
    }
    d9log("sdl input: DirectInputCreateA import not found, DirectInput kept");
}
