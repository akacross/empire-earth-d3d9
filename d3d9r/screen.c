/* Screens (one per D3D9 adapter): video modes, the game window, the surface factory. */
#include "d9r.h"
#include <stdlib.h>
#include <string.h>

#define SC ((Screen *)self)

static BOOL CALLBACK mon_cb(HMONITOR m, HDC dc, LPRECT r, LPARAM p) { (void)m; (void)dc; (void)r; (void)p; return TRUE; }

static int mode_cmp(const void *a, const void *b)
{
    const GEVideoMode *x = a, *y = b;
    if (x->bpp != y->bpp) return (int)x->bpp - (int)y->bpp;
    if (x->width != y->width) return (int)x->width - (int)y->width;
    if (x->height != y->height) return (int)x->height - (int)y->height;
    return (int)x->refresh - (int)y->refresh;
}

/* What implements the d3d9.dll in use, from that module itself: "DXVK", "WineD3D", another product's name, or NULL
 * for Microsoft's own. Shown after the adapter's name in the game's Video Card list (asked for by the user). */
static const char *d3d9_impl(void)
{
    static char impl[48];
    static int done;
    if (done) return impl[0] ? impl : NULL;
    done = 1;
    HMODULE h = GetModuleHandleA("d3d9.dll");
    if (!h) return NULL;
    if (!memcmp((const char *)h + 0x40, "Wine builtin DLL", 16)) { strcpy(impl, "WineD3D"); return impl; }
    /* ProductName from the version resource: a String entry is wLength, wValueLength, wType, key, padding to
     * 4 bytes, value */
    HRSRC rs = FindResourceA(h, MAKEINTRESOURCEA(1), (LPCSTR)RT_VERSION);
    HGLOBAL g = rs ? LoadResource(h, rs) : NULL;
    const uint8_t *v = g ? LockResource(g) : NULL;
    DWORD n = rs ? SizeofResource(h, rs) : 0;
    static const WCHAR key[] = L"ProductName";
    for (DWORD i = 0; v && i + sizeof key + 4 <= n; i += 2) {
        if (memcmp(v + i, key, sizeof key)) continue;
        DWORD j = (i + sizeof key + 3) & ~3u, k = 0;
        while (j + 1 < n && k < sizeof impl - 1) {
            WCHAR c = *(const WCHAR *)(v + j);
            if (!c) break;
            impl[k++] = c < 0x80 ? (char)c : '?';
            j += 2;
        }
        impl[k] = 0;
        break;
    }
    if (!strcmp(impl, "Wine")) strcpy(impl, "WineD3D");
    if (strstr(impl, "Microsoft")) impl[0] = 0;
    d9log("d3d9.dll: %s", impl[0] ? impl : "Microsoft's own (or unknown)");
    return impl[0] ? impl : NULL;
}

Screen *screen_new(Ras *r, UINT adapter)
{
    (void)mon_cb;
    Screen *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->base.vt = scr_vtbl;
    s->ras = r;
    s->adapter = adapter;
    s->mon = IDirect3D9_GetAdapterMonitor(r->d3d, adapter);
    D3DADAPTER_IDENTIFIER9 id;
    char name[256] = "Direct3D 9 display";
    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(r->d3d, adapter, 0, &id)))
        lstrcpynA(name, id.Description, sizeof name);
    const char *impl = d3d9_impl();
    if (impl && strlen(name) + strlen(impl) + 4 < sizeof name) { strcat(name, " ("); strcat(name, impl); strcat(name, ")"); }
    E.UString_ctor(s->name, name);
    MONITORINFO mi = {sizeof mi};
    if (GetMonitorInfoA(s->mon, &mi))
        s->desktop = (GERect){(float)mi.rcMonitor.bottom, (float)mi.rcMonitor.left, (float)mi.rcMonitor.right, (float)mi.rcMonitor.top};
    /* modes: X8R8G8B8 as 32-bit (format 1), R5G6B5 as 16-bit (format 7) */
    static const struct { D3DFORMAT f; uint32_t bpp, fmt; } F[2] = {{D3DFMT_R5G6B5, 16, 7}, {D3DFMT_X8R8G8B8, 32, 1}};
    UINT total = 0;
    for (int k = 0; k < 2; k++) total += IDirect3D9_GetAdapterModeCount(r->d3d, adapter, F[k].f);
    s->modes = calloc(total ? total : 1, sizeof *s->modes);
    for (int k = 0; k < 2; k++) {
        UINT n = IDirect3D9_GetAdapterModeCount(r->d3d, adapter, F[k].f);
        for (UINT i = 0; i < n; i++) {
            D3DDISPLAYMODE m;
            if (FAILED(IDirect3D9_EnumAdapterModes(r->d3d, adapter, F[k].f, i, &m))) continue;
            if (m.Width < 640 || m.Height < 480) continue;
            GEVideoMode gm = {m.Width, m.Height, m.RefreshRate, F[k].bpp, F[k].fmt};
            int dup = 0;   /* the engine has no use for refresh variants: keep one per size and depth */
            for (UINT j = 0; j < s->nmodes; j++)
                if (s->modes[j].width == gm.width && s->modes[j].height == gm.height && s->modes[j].bpp == gm.bpp) {
                    if (gm.refresh > s->modes[j].refresh) s->modes[j].refresh = gm.refresh;
                    dup = 1;
                }
            if (!dup) s->modes[s->nmodes++] = gm;
        }
    }
    qsort(s->modes, s->nmodes, sizeof *s->modes, mode_cmp);
    s->modes_last = s->modes + s->nmodes;
    s->modes_end = s->modes + (total ? total : 1);
    s->name_ptr = s->name;
    s->ddraw_obj = (FakeCom){dd7_vtbl, s};
    s->ddraw = &s->ddraw_obj;
    s->attached = s->shares_primary = s->magf = s->minf = s->dev32 = s->tex32 = 1;
    D3DDISPLAYMODE cur;
    IDirect3D9_GetAdapterDisplayMode(r->d3d, adapter, &cur);
    for (UINT j = 0; j < s->nmodes; j++)
        if (s->modes[j].width == cur.Width && s->modes[j].height == cur.Height && s->modes[j].bpp == 32) s->cur = j;
    d9log("screen %p adapter %u '%s': %u modes, desktop %ux%u", (void *)s, adapter, name, s->nmodes, cur.Width, cur.Height);
    return s;
}

long TC SLOT(scr, 0)(void *self, const GEWindow *w, unsigned char fs)    /* Capture */
{
    (void)w;
    SC->fullscreen = fs;
    d9log("Capture(%s)", fs ? "fullscreen" : "windowed");
    return GE_OK;
}

long TC SLOT(scr, 1)(void *self, GESurfDesc *d, Surf **out)               /* CreateSurface */
{
    *out = NULL;
    GESurfDesc orig = *d;                         /* DX7 0x1000d82c copies the caller's description first (local_c0) */
    uint32_t zdepth = 0;
    if (d->type == 3 && (d->fmt == 12 || d->fmt == 13)) {
        /* DX7 tries D16, D24, D32 for 12 and D32, D24, D16 for 13 by calling itself with each format; the
           surface keeps the caller's depth and the first format that works, and only the caller's description
           gets the depth of that format. Every format works here, so the first one is taken. */
        d->fmt = d->fmt == 12 ? 11 : 9;
        zdepth = d->fmt == 11 ? 16 : 32;
    } else if (d->fmt == 12 || d->fmt == 13) {
        d->fmt = d->fmt == 12 ? 10 : 9;           /* not reached: DX7 would index its format table with 12/13 */
    }
    if (d->fmt == 4 || d->fmt == 6) {
        static int w;
        if (!w++) d9log("CreateSurface: format %u (R5G5B5A1/X1) requested, emulated in software", d->fmt);
    }
    SurfKind kind = SK_MEM;
    switch (d->type) {
    case 0: case 2: kind = SK_FRONT; break;
    case 3: kind = SK_ZBUF; break;
    }
    Surf *s = surf_new(SC, d, kind);
    if (!s) { d9log("CreateSurface type %u fmt %u %ux%u: out of memory", d->type, d->fmt, d->width, d->height); return GE_FAIL; }
    if (d->type == 6 && d->mips > 1) {           /* mip chain: attached levels at half size */
        Surf *prev = s;
        uint32_t w = d->width, h = d->height;
        for (uint32_t i = 1; i < d->mips; i++) {
            w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1;
            GESurfDesc ld = *d;
            ld.type = 7; ld.width = w; ld.height = h; ld.mips = 0;
            Surf *l = surf_new(SC, &ld, SK_MEM);
            if (!l) break;
            orig.width >>= 1; orig.height >>= 1;      /* DX7: each level gets the copy with width and height shifted */
            l->rdesc = orig;
            l->parent = s; l->level = i;
            prev->attached = l;
            prev->att_first = &prev->attached; prev->att_last = prev->att_end = prev->att_first + 1;
            prev = l;
        }
    }
    static unsigned logged;
    if (logged++ < 40) d9log("CreateSurface type %u fmt %u %ux%u mips %u ck %u depth %u (asked %u) -> %p", d->type, d->fmt, d->width, d->height, d->mips, d->colorkey, d->depth, orig.depth, (void *)s);
    if (zdepth) d->depth = zdepth;
    *out = s;
    return GE_OK;
}

/* Test switch D9R_WINDOWED=1: the game's main window becomes a normal captioned window (client area the mode
 * size, not topmost) instead of a borderless one covering the screen, and loss of focus is hidden from the
 * game, so it keeps running and taking ctl commands while other windows are in front. The engine still
 * sees a fullscreen screen; only the window differs. */
int d9_windowed(void)
{
    static int on = -1;
    if (on < 0) { char e[4] = ""; GetEnvironmentVariableA("D9R_WINDOWED", e, sizeof e); on = e[0] == '1'; }
    return on;
}
static WNDPROC g_game_proc;
/* After the window manager has placed and decorated the window, make sure the client area ends above the
 * taskbar: the WM's title bar can be taller than the frame Wine assumed, or the WM may move the window. Checked
 * a few times on a timer; the window is shrunk (aspect kept) and its top left where the WM put it. */
#define D9_FIT_TIMER 0xD9F1
static int g_want_cx, g_want_cy;              /* the test window's outer size */
/* the borderless option (opts.c) resizes the test window: the size it holds the window to follows; 0 stops the fit timer */
void d9_set_window_hold(HWND h, int cx, int cy, int fit) { g_want_cx = cx; g_want_cy = cy; if (!fit) KillTimer(h, D9_FIT_TIMER); }
static void d9_fit_check(HWND h)
{
    static int ticks;
    RECT wa, cr; POINT o = {0, 0};
    if (++ticks > 6 || !SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0) || !GetClientRect(h, &cr) || !ClientToScreen(h, &o) || cr.bottom <= 0) {
        KillTimer(h, D9_FIT_TIMER); return;
    }
    LONG over = o.y + cr.bottom - wa.bottom;
    if (over <= 0) return;
    LONG ch = cr.bottom - over, cw = (LONG)((double)cr.right * ch / cr.bottom + 0.5);
    if (ch < 120) { KillTimer(h, D9_FIT_TIMER); return; }
    RECT wr; GetWindowRect(h, &wr);
    g_want_cx = (wr.right - wr.left) - (cr.right - cw); g_want_cy = (wr.bottom - wr.top) - over;
    SetWindowPos(h, NULL, 0, 0, g_want_cx, g_want_cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    d9log("D9R_WINDOWED: client at %ld,%ld %ldx%ld reached %ld px past the work area (bottom %ld): now %ldx%ld", o.x, o.y, cr.right, cr.bottom, over, wa.bottom, cw, ch);
}
static LRESULT CALLBACK keep_active_proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_TIMER: if (wp == D9_FIT_TIMER) { d9_fit_check(h); return 0; } break;
    /* the game's window procedure holds its window at the mode size (minimum and maximum track size, and every
     * size change reset to it); a window manager then clips that to the screen, under the taskbar */
    case WM_GETMINMAXINFO: return DefWindowProcA(h, m, wp, lp);
    case WM_WINDOWPOSCHANGING: {
        LRESULT r = CallWindowProcA(g_game_proc, h, m, wp, lp);
        WINDOWPOS *p = (WINDOWPOS *)lp;
        if (!(p->flags & SWP_NOSIZE) && g_want_cx > 0) { p->cx = g_want_cx; p->cy = g_want_cy; }
        return r; }
    case WM_ACTIVATEAPP: if (!wp) wp = TRUE; break;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE) wp = WA_ACTIVE; break;
    case WM_NCACTIVATE: if (!wp) return DefWindowProcA(h, m, wp, lp);   /* caption drawn inactive, game not told */
                        break;
    case WM_KILLFOCUS: return 0;
    case WM_SYSCOMMAND: if ((wp & 0xfff0) == SC_MINIMIZE) return 0; break;
    }
    return CallWindowProcA(g_game_proc, h, m, wp, lp);
}

#define D9_TEST_WS (WS_VISIBLE | WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX)
/* the test window's frame rectangle: the client area is the mode size scaled down to fit the work area with its
 * frame (a window larger than the screen gets clamped by the window manager); the back buffer stays the mode
 * size and Present scales */
/* Window placement for D9R_WINDOWED. At the desktop resolution the window can't fit as-is, so it is scaled to the
 * work area (the screen minus the taskbar), keeping the aspect ratio, and the frame is presented scaled. At any
 * other resolution the client area is the game's size exactly, unscaled, centred in the work area. */
static void d9_test_window_rect(unsigned long w, unsigned long h, int *x, int *y, int *ww, int *hh)
{
    RECT wa = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
    LONG sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    /* Wine may not know the desktop's panels (Wayland, some window managers) and reports the whole screen as
     * the work area: then leave room for a bottom taskbar (D9R_TASKBAR=pixels, default 48) */
    if (wa.left == 0 && wa.top == 0 && wa.right == sw && wa.bottom == sh) {
        char v[16] = ""; int tb = 48;
        if (GetEnvironmentVariableA("D9R_TASKBAR", v, sizeof v)) tb = atoi(v);
        if (tb > 0 && tb < sh / 2) wa.bottom -= tb;
    }
    d9log("D9R_WINDOWED: screen %ldx%ld, work area %ld,%ld-%ld,%ld", sw, sh, wa.left, wa.top, wa.right, wa.bottom);
    LONG aw = wa.right - wa.left, ah = wa.bottom - wa.top;
    RECT fr = {0, 0, 100, 100};
    AdjustWindowRect(&fr, D9_TEST_WS, FALSE);
    LONG fw = fr.right - fr.left - 100, fh = fr.bottom - fr.top - 100;
    float k = 1.0f;
    if (w == (unsigned long)GetSystemMetrics(SM_CXSCREEN) && h == (unsigned long)GetSystemMetrics(SM_CYSCREEN)) {
        float kx = (float)(aw - fw) / (float)w, ky = (float)(ah - fh) / (float)h;
        k = kx < ky ? kx : ky;
        if (k > 1.0f) k = 1.0f;
        if (k < 0.25f) k = 0.25f;
    }
    RECT r = {0, 0, (LONG)(w * k + 0.5f), (LONG)(h * k + 0.5f)};
    AdjustWindowRect(&r, D9_TEST_WS, FALSE);
    *ww = r.right - r.left; *hh = r.bottom - r.top;
    g_want_cx = *ww; g_want_cy = *hh;
    *x = wa.left + (*ww < aw ? (aw - *ww) / 2 : 0);
    *y = wa.top + (*hh < ah ? (ah - *hh) / 2 : 0);
}
static void d9_keep_active(HWND hwnd, unsigned long w, unsigned long h)
{
    g_game_proc = (WNDPROC)SetWindowLongPtrA(hwnd, GWLP_WNDPROC, (LONG_PTR)keep_active_proc);
    SetTimer(hwnd, D9_FIT_TIMER, 500, NULL);
    RECT cr; GetClientRect(hwnd, &cr);
    d9log("D9R_WINDOWED: window %p is captioned, client %ldx%ld (game %lux%lu%s), focus loss hidden from the game",
          (void *)hwnd, cr.right, cr.bottom, w, h, (unsigned long)cr.right == w && (unsigned long)cr.bottom == h ? ", 1:1" : ", scaled on present");
}
/* the same for a window someone else created (D9R_DX7: the real DX7 renderer's CreateAWindow) */
void d9_make_test_window(HWND hwnd, unsigned long w, unsigned long h)
{
    int x, y, ww, hh;
    d9_test_window_rect(w, h, &x, &y, &ww, &hh);
    SetWindowLongPtrA(hwnd, GWL_STYLE, D9_TEST_WS);
    SetWindowLongPtrA(hwnd, GWL_EXSTYLE, 0);
    SetWindowPos(hwnd, HWND_NOTOPMOST, x, y, ww, hh, SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    d9_keep_active(hwnd, w, h);
}

/* CreateAWindow(pos, w, h, class, title, out, style, parent) */
long TC SLOT(scr, 2)(void *self, const GE2DPoint *pos, unsigned long w, unsigned long h, uint8_t *cls, uint8_t *title,
                     GEWindow **out, unsigned long style, GEWindow *parent)
{
    (void)self;
    const char *c = *(const char **)(cls + 4), *t = *(const char **)(title + 4);
    DWORD ws;
    int x = (int)pos->x, y = (int)pos->y, ww = (int)w, hh = (int)h;
    HWND ph = NULL;
    if (style == 1) {
        ws = 0x10cf0000;
        RECT r = {0, 0, (LONG)w, (LONG)h};
        AdjustWindowRect(&r, 0xcf0000, FALSE);
        ww = r.right - r.left; hh = r.bottom - r.top;
    } else if (parent) {
        ws = 0xd0000000;
        ph = parent->hwnd;
    } else {
        ws = 0x90000000;
    }
    DWORD ex = 8;                                 /* WS_EX_TOPMOST */
    int keep_active = 0;
    if (style == 0 && !parent && d9_windowed()) {
        ws = D9_TEST_WS;
        d9_test_window_rect(w, h, &x, &y, &ww, &hh);
        ex = 0;
        keep_active = 1;
    }
    HWND hwnd = CreateWindowExA(ex, c, t, ws, x, y, ww, hh, ph, NULL, *E.GEScreen_sInstance, NULL);
    if (hwnd && keep_active) d9_keep_active(hwnd, w, h);
    d9log("CreateAWindow('%s', '%s', %d,%d %lux%lu style %lu) -> %p", c ? c : "", t ? t : "", x, y, w, h, style, (void *)hwnd);
    if (!hwnd) { *out = NULL; return GE_FAIL; }
    GEWindow *g = calloc(1, sizeof *g);
    g->hwnd = hwnd; g->width = w; g->height = h; g->flags = style; g->flag18 = 1;
    *out = g;
    return GE_OK;
}

unsigned char TC SLOT(scr, 3)(void *self) { (void)self; return 1; }
unsigned char TC SLOT(scr, 4)(void *self) { (void)self; return 1; }
unsigned char TC SLOT(scr, 5)(void *self) { (void)self; return 1; }
unsigned char TC SLOT(scr, 6)(void *self) { (void)self; return 1; }
unsigned char TC SLOT(scr, 7)(void *self) { (void)self; return 1; }
const GEVideoMode *TC SLOT(scr, 8)(void *self) { return &SC->modes[SC->cur]; }
unsigned long TC SLOT(scr, 9)(void *self) { return SC->cur; }
/* DX7 0x1000dd2a re-reads the monitor's rcMonitor on each call (UGetOSType 3 on Wine). The engine reads it once,
   to place the game window when it is created (EE-AOC.exe 0x5447bb), so the start-up value is the same. */
const GERect *TC SLOT(scr, 10)(void *self) { return &SC->desktop; }
unsigned char TC SLOT(scr, 11)(void *self) { return (unsigned char)SC->fullscreen; }
const GEVideoMode *TC SLOT(scr, 12)(void *self, unsigned long i) { return &SC->modes[i < SC->nmodes ? i : 0]; }
unsigned long TC SLOT(scr, 13)(void *self) { return SC->nmodes; }
const void *TC SLOT(scr, 14)(void *self) { return SC->name; }
unsigned char TC SLOT(scr, 15)(void *self) { (void)self; return 1; }
long TC SLOT(scr, 16)(void *self, const GEWindow *w) { (void)w; SC->fullscreen = 0; return GE_OK; }
long TC SLOT(scr, 17)(void *self)
{
    static int n;
    if (n++ < 5) d9log_caller("RestoreAllSurfaces", __builtin_return_address(0));   /* not seen called so far */
    return SC->ras ? ras_restore_screen(SC->ras, SC) : GE_OK;
}
long TC SLOT(scr, 18)(void *self, unsigned long i)
{
    if (i >= SC->nmodes) return GE_FAIL;
    SC->cur = i;
    d9log("SetMode(%lu) = %ux%ux%u", i, SC->modes[i].width, SC->modes[i].height, SC->modes[i].bpp);
    return GE_OK;
}
void *TC SLOT(scr, 19)(void *self, unsigned flags)                        /* deleting destructor */
{
    if (flags & 1) { free(SC->modes); free(self); }
    return self;
}
