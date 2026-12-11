/* D9R_DX7=1: hand the engine the real DX7 renderer (rasterizer-stub\DX7HRTnLDisplay.dll, loaded as it is) under
 * this plug-in's name. The registry's "Rasterizer Name" keeps selecting this DLL, so DX7 and D3D9 can be compared
 * on the same save, in the same session setup, without touching the registry or the original DLL.
 *
 * The test hooks keep working on DX7:
 *   - DX7's ShowScene (rasterizer slot 66) runs the D9R_CTL hook first: clicks, keys, waits, and "shot", which
 *     reads DX7's render target (IDirect3DDevice7::GetRenderTarget, then Lock) before the flip;
 *   - DX7Surface::CopyTo (surface slot 4) reports the cursor's 32x32 save-under, which "move"/"click" steer by.
 * DX7's rasterizer object is renamed to this plug-in's name, so the game keeps saving this plug-in as its choice.
 * With D9R_WINDOWED=1 DX7 runs its own windowed path (as when the engine asks for a window), so it needs no
 * focus: Capture is told "not fullscreen" (cooperative level DDSCL_NORMAL instead of exclusive), SetMode only
 * records the mode index (DX7 changes the display mode only when exclusive), ActivateScreen gets the window's
 * size set to the current mode (DX7 sizes its offscreen back buffer from it) and the main window is restyled
 * like D3D9's test window. DX7's present blits the back buffer to the client area, scaled.
 * The vtables are patched in memory only. The logging stub (DX7HRTnLLogger.dll), if present, patches the same
 * vtables with counting thunks; whichever goes second calls the other, so both keep working. */
#include "d9r.h"
#include <stdio.h>
#include <string.h>

void ctl_hook(DevState *s);
extern void (*g_ctl_shot)(const char *path);
extern volatile LONG g_cursor_x, g_cursor_y;
extern volatile DWORD g_cursor_frame;

static HMODULE g_real;
static void *g_rast;
static void *orig_showscene, *orig_copyto, *orig_capture, *orig_setmode, *orig_createwindow, *orig_activate;
int d9_windowed(void);
void d9_make_test_window(HWND hwnd, unsigned long w, unsigned long h);
void sdlin_set_game_size(unsigned w, unsigned h);
static DevState g_fake;                          /* only .hwnd is used by the ctl hook here */

int dx7pass_on(void)
{
    static int on = -1;
    if (on < 0) { char e[4] = ""; GetEnvironmentVariableA("D9R_DX7", e, sizeof e); on = e[0] == '1'; }
    return on;
}

static void patch(void **vt, int slot, void *fn, void **orig)
{
    DWORD old;
    VirtualProtect(&vt[slot], sizeof(void *), PAGE_READWRITE, &old);
    *orig = vt[slot];
    vt[slot] = fn;
    VirtualProtect(&vt[slot], sizeof(void *), old, &old);
}

/* "shot PATH": DX7's render target as a top-down 32-bit BMP */
static void dx7_shot(const char *path)
{
    uint8_t **recs = *(uint8_t ***)((uint8_t *)g_rast + 0x6c);
    void *dev = recs && recs[0] ? *(void **)(recs[0] + 0x1c) : NULL;
    if (!dev) { d9log("D9R_DX7 shot: no device"); return; }
    void *rt = NULL;
    HRESULT hr = ((HRESULT (WINAPI *)(void *, void **))(*(void ***)dev)[9])(dev, &rt);   /* GetRenderTarget */
    if (FAILED(hr) || !rt) { d9log("D9R_DX7 shot: GetRenderTarget %08lx", hr); return; }
    uint8_t d[0x7c] = {0};
    *(DWORD *)d = sizeof d;
    hr = ((HRESULT (WINAPI *)(void *, RECT *, void *, DWORD, HANDLE))(*(void ***)rt)[25])(rt, NULL, d, 0x1 | 0x10, NULL);
    if (SUCCEEDED(hr)) {
        DWORD h = *(DWORD *)(d + 0x08), w = *(DWORD *)(d + 0x0c), bpp = *(DWORD *)(d + 0x54);
        LONG pitch = *(LONG *)(d + 0x10);
        DWORD rm = *(DWORD *)(d + 0x58), gm = *(DWORD *)(d + 0x5c);
        const uint8_t *bits = *(uint8_t **)(d + 0x24);
        uint32_t *row = malloc(w * 4);
        HANDLE f = row ? CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL) : INVALID_HANDLE_VALUE;
        if (f != INVALID_HANDLE_VALUE) {
            DWORD wr, sz = w * 4 * h;
            BITMAPFILEHEADER fh = {0x4d42, (DWORD)(sizeof fh + sizeof(BITMAPINFOHEADER) + sz), 0, 0,
                                   sizeof fh + sizeof(BITMAPINFOHEADER)};
            BITMAPINFOHEADER ih = {sizeof ih, (LONG)w, -(LONG)h, 1, 32, BI_RGB, sz, 0, 0, 0, 0};
            WriteFile(f, &fh, sizeof fh, &wr, NULL);
            WriteFile(f, &ih, sizeof ih, &wr, NULL);
            for (DWORD y = 0; y < h; y++) {
                const uint8_t *s = bits + y * pitch;
                if (bpp == 32) memcpy(row, s, w * 4);
                else for (DWORD x = 0; x < w; x++) {
                    uint32_t p = ((const uint16_t *)s)[x], r, g, b;
                    if (rm == 0xf800 && gm == 0x07e0) { r = p >> 11; g = (p >> 5) & 63; b = p & 31; g = g * 255 / 63; }
                    else { r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31; g = g * 255 / 31; }
                    row[x] = 0xff000000 | (r * 255 / 31) << 16 | g << 8 | (b * 255 / 31);
                }
                WriteFile(f, row, w * 4, &wr, NULL);
            }
            CloseHandle(f);
            d9log("shot %s (DX7 render target %lux%lu, %lu bpp)", path, w, h, bpp);
        }
        free(row);
        ((HRESULT (WINAPI *)(void *, RECT *))(*(void ***)rt)[32])(rt, NULL);                /* Unlock */
    } else d9log("D9R_DX7 shot: Lock %08lx", hr);
    ((ULONG (WINAPI *)(void *))(*(void ***)rt)[2])(rt);                                     /* Release */
}

static BOOL CALLBACK find_wnd(HWND w, LPARAM lp)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) return TRUE;
    RECT r; GetWindowRect(w, &r);
    HWND *best = (HWND *)lp;
    RECT b = {0, 0, 0, 0};
    if (*best) GetWindowRect(*best, &b);
    if ((r.right - r.left) * (r.bottom - r.top) > (b.right - b.left) * (b.bottom - b.top)) *best = w;
    return TRUE;
}

static long TC dx7_showscene(void *self, unsigned long id)
{
    if (id == 0) {
        if (!g_fake.hwnd || !IsWindow(g_fake.hwnd)) { HWND w = NULL; EnumWindows(find_wnd, (LPARAM)&w); g_fake.hwnd = w; }
        ctl_hook(&g_fake);
    }
    return ((long (TC *)(void *, unsigned long))orig_showscene)(self, id);
}

/* the cursor's save-under: a copy of at most 32x32 from a screen-sized surface into a 32x32 one */
static long TC dx7_copyto(void *self, void *dst, GERect *sr, GERect *dr, unsigned char ck)
{
    if (dst && sr && dr) {
        unsigned long dw = ((unsigned long (TC *)(void *))(*(void ***)dst)[25])(dst);
        unsigned long dh = ((unsigned long (TC *)(void *))(*(void ***)dst)[12])(dst);
        unsigned long sw = ((unsigned long (TC *)(void *))(*(void ***)self)[25])(self);
        LONG w = (LONG)(sr->right - sr->left), h = (LONG)(sr->bottom - sr->top);
        if (dw == 32 && dh == 32 && sw >= 640 && w > 0 && h > 0 && w <= 32 && h <= 32 && (w == 32 || h == 32)) {
            g_cursor_x = (LONG)sr->left - (LONG)dr->left;
            g_cursor_y = (LONG)sr->top - (LONG)dr->top;
            g_cursor_frame++;
        }
    }
    return ((long (TC *)(void *, void *, GERect *, GERect *, unsigned char))orig_copyto)(self, dst, sr, dr, ck);
}

/* DX7Screen::Capture(window, fullscreen), screen slot 0 */
static long TC dx7_capture(void *self, GEWindow *win, unsigned char fs)
{
    if (fs) d9log("D9R_DX7: Capture asked for fullscreen, DX7 runs windowed (D9R_WINDOWED)");
    return ((long (TC *)(void *, GEWindow *, unsigned char))orig_capture)(self, win, 0);
}

/* DX7Screen::SetMode(index), screen slot 18: DX7 records +0x38 and changes the display mode only when captured
 * fullscreen; record the index so the engine and ActivateScreen see the mode it asked for */
static long TC dx7_setmode(void *self, unsigned long i)
{
    *(uint32_t *)((uint8_t *)self + 0x38) = (uint32_t)i;
    const GEVideoMode *m = *(GEVideoMode **)((uint8_t *)self + 0x10) + i;
    d9log("D9R_DX7: SetMode(%lu) = %ux%u %u bpp fmt %u recorded, display mode left alone", i, m->width, m->height, m->bpp, m->fmt);
    return 0;
}

/* DX7Screen::CreateAWindow, screen slot 2: DX7's own window, then restyled as the test window */
static long TC dx7_createwindow(void *self, const GE2DPoint *pos, unsigned long w, unsigned long h, void *cls,
                                void *title, GEWindow **out, unsigned long style, GEWindow *parent)
{
    long r = ((long (TC *)(void *, const GE2DPoint *, unsigned long, unsigned long, void *, void *, GEWindow **,
                           unsigned long, GEWindow *))orig_createwindow)(self, pos, w, h, cls, title, out, style, parent);
    if (r == 0 && out && *out && style == 0 && !parent) d9_make_test_window((HWND)(*out)->hwnd, w, h);
    return r;
}

/* DX7Rasterizer::ActivateScreen(id, texmgr, window, backbuffers, zbuffer, zfmt), rasterizer slot 0: windowed DX7
 * sizes its back buffer and z-buffer from the window (+0x0c, +0x10); make that the current mode */
static long TC dx7_activate(void *self, unsigned long id, void *texmgr, GEWindow *win, unsigned long bb,
                            unsigned char z, unsigned long zfmt)
{
    uint8_t **recs = *(uint8_t ***)((uint8_t *)self + 0x20);
    uint8_t *sc = recs && recs[id] ? *(uint8_t **)(recs[id] + 0x2a8) : NULL;
    if (sc && win) {
        const GEVideoMode *m = *(GEVideoMode **)(sc + 0x10) + *(uint32_t *)(sc + 0x38);
        win->width = m->width; win->height = m->height;
        sdlin_set_game_size(m->width, m->height);
        d9log("D9R_DX7: ActivateScreen id %lu windowed, back buffer %ux%u", id, m->width, m->height);
    }
    return ((long (TC *)(void *, unsigned long, void *, GEWindow *, unsigned long, unsigned char, unsigned long))
            orig_activate)(self, id, texmgr, win, bb, z, zfmt);
}

static int load_real(void)
{
    if (g_real) return 1;
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s\\rasterizer-stub\\DX7HRTnLDisplay.dll", g_dir);
    g_real = LoadLibraryA(path);
    if (!g_real) { d9log("D9R_DX7: could not load %s (%lu)", path, GetLastError()); return 0; }
    d9log("D9R_DX7: real DX7 renderer %s at %p", path, (void *)g_real);
    return 1;
}

unsigned char dx7pass_is_valid(void)
{
    if (!load_real()) return 0;
    unsigned char (*f)(void) = (unsigned char (*)(void))GetProcAddress(g_real, "PIMIsValid");
    unsigned char ok = f ? f() : 0;
    d9log("D9R_DX7: PIMIsValid -> %d", ok);
    return ok;
}

void *dx7pass_rasterizer(const char *name)
{
    if (g_rast) return g_rast;
    if (!load_real()) return NULL;
    void *(*rpim)(void) = (void *(*)(void))GetProcAddress(g_real, "RPIMGetRasterizer");
    g_rast = rpim ? rpim() : NULL;
    if (!g_rast) { d9log("D9R_DX7: no rasterizer"); return NULL; }
    /* The game saves the active rasterizer's name (GERasterizer +0x54) as the registry's "Rasterizer Name" and
     * picks the plug-in by it on the next start. DX7's object says "Direct3D Hardware TnL", which would switch
     * later normal starts to the DX7 plug-in: give it this plug-in's name. */
    E.UString_assign((uint8_t *)g_rast + 0x54, name);
    patch(*(void ***)g_rast, 66, (void *)dx7_showscene, &orig_showscene);
    void **svt = (void **)GetProcAddress(g_real, "??_7DX7Surface@@6B@");
    if (svt) patch(svt, 4, (void *)dx7_copyto, &orig_copyto);
    else d9log("D9R_DX7: DX7Surface vtable not exported; cursor steering won't work");
    if (d9_windowed()) {
        void **scvt = (void **)GetProcAddress(g_real, "??_7DX7Screen@@6B@");
        if (scvt) {
            patch(scvt, 0, (void *)dx7_capture, &orig_capture);
            patch(scvt, 2, (void *)dx7_createwindow, &orig_createwindow);
            patch(scvt, 18, (void *)dx7_setmode, &orig_setmode);
            patch(*(void ***)g_rast, 0, (void *)dx7_activate, &orig_activate);
            d9log("D9R_DX7: windowed (Capture, CreateAWindow, SetMode, ActivateScreen hooked)");
        } else d9log("D9R_DX7: DX7Screen vtable not exported; DX7 stays fullscreen");
    }
    g_ctl_shot = dx7_shot;
    d9log("D9R_DX7: rasterizer %p, ShowScene and CopyTo hooked", g_rast);
    return g_rast;
}
