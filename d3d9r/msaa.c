/* Multisample antialiasing, a renderer option (DX7 never had it on: SetAntiAliasing was never called).
 *
 * The engine treats the back buffer as memory: it locks it, takes DCs on it, copies from it (the cursor
 * save-under) and relies on its contents persisting across frames (D3DSWAPEFFECT_COPY). A multisampled back
 * buffer can't be locked, so the swap chain stays as it is and drawing goes to a separate multisampled
 * target instead. Two flags keep the pair consistent:
 *   ms_dirty:   ms_rt has drawing the back buffer lacks; resolved (StretchRect) before any read or Present
 *   back_dirty: the back buffer was written by the CPU; copied up into ms_rt before the next draw
 * At most one is set. Off (g_msaa_want 0) nothing here runs and the renderer is as before. */
#include "d9r.h"

int g_msaa_want;

DevState *ms_back_dev(const void *backsurf)
{
    for (int i = 0; i < MAX_SCREENS; i++) if (g_ras.st[i].dev && g_ras.st[i].back == backsurf) return &g_ras.st[i];
    return NULL;
}

void ms_gpu_(DevState *s)
{
    if (s->back_dirty) {
        HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, s->back->d3dsurf, NULL, s->ms_rt, NULL, D3DTEXF_NONE);
        static unsigned n, bad;
        if (FAILED(hr) && !bad++) d9log("msaa: copying the back buffer up failed %08lx", hr);
        if (++n == 1 || n % 5000 == 0) d9log("msaa: %u back buffer -> MSAA copies", n);
        s->back_dirty = 0;
    }
    s->ms_dirty = 1;
}

void ms_read_(DevState *s)
{
    HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, s->ms_rt, NULL, s->back->d3dsurf, NULL, D3DTEXF_NONE);
    static unsigned n, bad;
    if (FAILED(hr) && !bad++) d9log("msaa: resolve failed %08lx", hr);
    if (++n == 1 || n % 5000 == 0) d9log("msaa: %u resolves", n);
    s->ms_dirty = 0;
}

void ms_drop(DevState *s)
{
    if (!s->ms_rt) return;
    ms_read(s);
    if (s->back && s->back->d3dsurf) IDirect3DDevice9_SetRenderTarget(s->dev, 0, s->back->d3dsurf);
    if (s->auto_z) { IDirect3DDevice9_SetDepthStencilSurface(s->dev, s->auto_z); IDirect3DSurface9_Release(s->auto_z); s->auto_z = NULL; }
    if (s->ms_z) { IDirect3DSurface9_Release(s->ms_z); s->ms_z = NULL; }
    IDirect3DSurface9_Release(s->ms_rt); s->ms_rt = NULL;
    s->ms_n = 0; s->ms_dirty = s->back_dirty = 0;
}

static int ms_make(DevState *s, int n)
{
    D3DDEVICE_CREATION_PARAMETERS cp;
    if (FAILED(IDirect3DDevice9_GetCreationParameters(s->dev, &cp))) return 0;
    D3DMULTISAMPLE_TYPE t = (D3DMULTISAMPLE_TYPE)n;
    for (; t >= D3DMULTISAMPLE_2_SAMPLES; t--)
        if (SUCCEEDED(IDirect3D9_CheckDeviceMultiSampleType(g_ras.d3d, cp.AdapterOrdinal, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, t, NULL)) &&
            SUCCEEDED(IDirect3D9_CheckDeviceMultiSampleType(g_ras.d3d, cp.AdapterOrdinal, D3DDEVTYPE_HAL, D3DFMT_D24S8, TRUE, t, NULL))) break;
    if (t < D3DMULTISAMPLE_2_SAMPLES) { d9log("msaa: %dx not supported", n); return 0; }
    HRESULT hr = IDirect3DDevice9_CreateRenderTarget(s->dev, s->bbw, s->bbh, D3DFMT_X8R8G8B8, t, 0, FALSE, &s->ms_rt, NULL);
    if (FAILED(hr)) { d9log("msaa: CreateRenderTarget %ux%u %dx failed %08lx", s->bbw, s->bbh, (int)t, hr); s->ms_rt = NULL; return 0; }
    if (s->zbuf) {
        hr = IDirect3DDevice9_CreateDepthStencilSurface(s->dev, s->bbw, s->bbh, D3DFMT_D24S8, t, 0, FALSE, &s->ms_z, NULL);
        if (FAILED(hr)) { d9log("msaa: CreateDepthStencilSurface failed %08lx", hr); s->ms_z = NULL; ms_drop(s); return 0; }
        IDirect3DDevice9_GetDepthStencilSurface(s->dev, &s->auto_z);
    }
    /* the first copy up tells whether this device can StretchRect into a multisampled target */
    hr = IDirect3DDevice9_StretchRect(s->dev, s->back->d3dsurf, NULL, s->ms_rt, NULL, D3DTEXF_NONE);
    if (FAILED(hr)) { d9log("msaa: StretchRect into the MSAA target failed %08lx: left off", hr); ms_drop(s); return 0; }
    IDirect3DDevice9_SetRenderTarget(s->dev, 0, s->ms_rt);
    if (s->ms_z) {
        IDirect3DDevice9_SetDepthStencilSurface(s->dev, s->ms_z);
        IDirect3DDevice9_Clear(s->dev, 0, NULL, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0);
    }
    s->ms_n = n; s->ms_dirty = s->back_dirty = 0;
    d9log("msaa: on, %dx, %ux%u", (int)t, s->bbw, s->bbh);
    return 1;
}

/* at Present: switch on, off or to a new size between frames */
void ms_frame(DevState *s)
{
    if (!s->dev || !s->back || !s->back->d3dsurf) return;
    static int failed_n = -1;
    if (s->ms_rt) {
        D3DSURFACE_DESC d;
        IDirect3DSurface9_GetDesc(s->ms_rt, &d);
        if (s->ms_n == g_msaa_want && d.Width == s->bbw && d.Height == s->bbh) return;
        ms_drop(s);
        if (!g_msaa_want) d9log("msaa: off");
    }
    if (g_msaa_want > 1 && g_msaa_want != failed_n && !ms_make(s, g_msaa_want)) failed_n = g_msaa_want;
}
