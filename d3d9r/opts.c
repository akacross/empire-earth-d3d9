/* Renderer options beyond DX7 (settings.ini [video], set from the Video Settings screen by uiopts.c).
 * Every option's off value leaves the DX7 1:1 path untouched: nothing here runs until an option is turned on.
 *   anisotropy  0 (off) / 2 / 4 / 8 / 16: linear and anisotropic minification become anisotropic at that level
 *   frame_cap   0 (off) / fps: Present waits until 1/cap s after the previous one (on top of vsync, if on)
 *   gamma       100 (off) = 1.0: IDirect3DDevice9::SetGammaRamp. NOT VISIBLE YET: the device is always windowed
 *               and DXVK (like Windows) ignores the ramp for windowed swap chains (measured: desktop capture
 *               mean 0.2858 = back buffer 0.2857 at gamma 1.4). Needs a post pass (pixel shader) instead.
 *   borderless  0 / 1: a captioned (windowed) game window becomes a borderless one covering its monitor,
 *               with the frame scaled on Present */
#include "d9r.h"
#include <math.h>

int g_opt_af, g_opt_cap, g_opt_gamma = 100, g_opt_borderless;

/* ---- anisotropic filtering (d3d7shim.c calls opt_minfilter for stage state 17) */
static int g_af_applied;                          /* level last given to the samplers, 0 = DX7's state */
int opt_minfilter(DevState *s, DWORD stage, DWORD d7v, DWORD *min9)
{
    if (g_opt_af < 2 || (d7v != 2 && d7v != 3)) return 0;
    *min9 = D3DTEXF_ANISOTROPIC;
    IDirect3DDevice9_SetSamplerState(s->dev, stage, D3DSAMP_MAXANISOTROPY, (DWORD)g_opt_af);
    return 1;
}
static void af_frame(DevState *s)
{
    if (g_af_applied == g_opt_af || (g_af_applied < 2 && g_opt_af < 2)) { g_af_applied = g_opt_af; return; }
    for (DWORD st = 0; st < 2; st++) {
        if (s->tss_set[st][17]) d7_tss(s, st, 17, s->tss[st][17]);
        if (g_opt_af < 2) IDirect3DDevice9_SetSamplerState(s->dev, st, D3DSAMP_MAXANISOTROPY, 1);  /* DX7's value */
    }
    d9log("options: anisotropic filtering %d", g_opt_af);
    g_af_applied = g_opt_af;
}

/* ---- frame cap: called just before Present */
void opt_cap_wait(void)
{
    static LARGE_INTEGER f, last;
    if (g_opt_cap <= 0) { last.QuadPart = 0; return; }
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    LONGLONG period = f.QuadPart / g_opt_cap;
    if (last.QuadPart && now.QuadPart - last.QuadPart < period) {
        LONGLONG target = last.QuadPart + period;
        for (;;) {
            QueryPerformanceCounter(&now);
            LONGLONG left = target - now.QuadPart;
            if (left <= 0) break;
            DWORD ms = (DWORD)(left * 1000 / f.QuadPart);
            if (ms > 1) Sleep(ms - 1); else Sleep(0);
        }
        /* keep the schedule unless we fell behind by more than a frame */
        last.QuadPart = now.QuadPart - target < period ? target : now.QuadPart;
    } else last = now;
}

/* ---- gamma */
static int g_gamma_applied = 100;
static void gamma_frame(DevState *s)
{
    if (g_gamma_applied == g_opt_gamma) return;
    D3DGAMMARAMP r;
    double g = g_opt_gamma / 100.0;
    for (int i = 0; i < 256; i++) {
        double v = pow(i / 255.0, 1.0 / g) * 65535.0 + 0.5;
        WORD w = (WORD)(v > 65535 ? 65535 : v);
        r.red[i] = r.green[i] = r.blue[i] = w;
    }
    IDirect3DDevice9_SetGammaRamp(s->dev, 0, D3DSGR_NO_CALIBRATION, &r);
    d9log("options: gamma %.2f", g);
    g_gamma_applied = g_opt_gamma;
}
void opt_device_reset(void) { g_gamma_applied = 100; g_af_applied = 0; }   /* a new device starts at DX7's state */

/* ---- borderless */
void d9_set_window_hold(HWND h, int cx, int cy, int fit);
static int g_bl_applied;
static LONG g_saved_style, g_saved_ex; static RECT g_saved_rect;
static void borderless_frame(DevState *s)
{
    if (g_bl_applied == g_opt_borderless || !s->hwnd) return;
    LONG st = GetWindowLongA(s->hwnd, GWL_STYLE);
    if (g_opt_borderless) {
        if (!(st & WS_CAPTION)) { g_bl_applied = 1; d9log("options: borderless: the window has no caption already"); return; }
        g_saved_style = st; g_saved_ex = GetWindowLongA(s->hwnd, GWL_EXSTYLE);
        GetWindowRect(s->hwnd, &g_saved_rect);
        MONITORINFO mi = {sizeof mi};
        GetMonitorInfoA(MonitorFromWindow(s->hwnd, MONITOR_DEFAULTTONEAREST), &mi);
        d9_set_window_hold(s->hwnd, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, 0);
        SetWindowLongA(s->hwnd, GWL_STYLE, (st & ~(WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) | WS_POPUP);
        SetWindowPos(s->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        d9log("options: borderless window %ldx%ld", mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);
    } else if (g_saved_style) {
        d9_set_window_hold(s->hwnd, g_saved_rect.right - g_saved_rect.left, g_saved_rect.bottom - g_saved_rect.top, 0);
        SetWindowLongA(s->hwnd, GWL_STYLE, g_saved_style);
        SetWindowLongA(s->hwnd, GWL_EXSTYLE, g_saved_ex);
        SetWindowPos(s->hwnd, HWND_NOTOPMOST, g_saved_rect.left, g_saved_rect.top, g_saved_rect.right - g_saved_rect.left,
                     g_saved_rect.bottom - g_saved_rect.top, SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        g_saved_style = 0;
        d9log("options: window frame restored");
    }
    g_bl_applied = g_opt_borderless;
}

/* after Present, between frames */
void opt_frame(DevState *s)
{
    if (!s->dev) return;
    af_frame(s);
    gamma_frame(s);
    borderless_frame(s);
}
