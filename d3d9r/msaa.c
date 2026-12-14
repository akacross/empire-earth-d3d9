/* Off-screen draw target: multisample antialiasing and render scale.
 *
 * The engine treats the back buffer as memory: it locks it, takes DCs on it, copies from it (the cursor
 * save-under) and relies on its contents persisting across frames (D3DSWAPEFFECT_COPY). A multisampled
 * surface can't be locked, and a differently sized one would move every interface coordinate, so the swap
 * chain stays the game's size and drawing goes to ms_rt instead. Two flags keep the pair consistent:
 *   ms_dirty:   ms_rt has drawing the back buffer lacks; resolved (StretchRect) before any read or Present
 *   back_dirty: the back buffer was written by the CPU; copied up into ms_rt before the next draw
 * At most one is set. With antialiasing off and render scale 100, ms_rt is never created and nothing here runs.
 * Render scale (g_opt_scale, percent, 100 = the game's size) makes ms_rt that fraction of the back buffer.
 * Coordinates the engine passes stay in back-buffer pixels; viewports and pre-transformed vertices are scaled
 * on the way to the device (rs_size / rs_rect). A size change is stretched with LINEAR. A multisampled target
 * of a different size is resolved to ms_resolve first: StretchRect cannot stretch and resolve in one call. */
#include "d9r.h"

int g_msaa_want;

DevState *ms_back_dev(const void *backsurf)
{
    for (int i = 0; i < MAX_SCREENS; i++) if (g_ras.st[i].dev && g_ras.st[i].back == backsurf) return &g_ras.st[i];
    return NULL;
}

void rs_size(const DevState *s, unsigned *w, unsigned *h)
{
    if (s->ms_rt) {
        D3DSURFACE_DESC d;
        if (SUCCEEDED(IDirect3DSurface9_GetDesc(s->ms_rt, &d)) && d.Width && d.Height) { *w = d.Width; *h = d.Height; return; }
    }
    *w = s->bbw; *h = s->bbh;
}

void rs_rect(const DevState *s, RECT *r)
{
    unsigned w, h;
    rs_size(s, &w, &h);
    if (!s->bbw || !s->bbh || (w == s->bbw && h == s->bbh)) return;
    r->left = (LONG)((int64_t)r->left * (int)w / (int)s->bbw);
    r->top = (LONG)((int64_t)r->top * (int)h / (int)s->bbh);
    r->right = (LONG)((int64_t)r->right * (int)w / (int)s->bbw);
    r->bottom = (LONG)((int64_t)r->bottom * (int)h / (int)s->bbh);
}

static D3DTEXTUREFILTERTYPE rs_filter(const DevState *s)
{
    unsigned w, h;
    rs_size(s, &w, &h);
    return (w == s->bbw && h == s->bbh) ? D3DTEXF_NONE : D3DTEXF_LINEAR;
}

/* A surface StretchRect can scale. A multisampled target has to be resolved to its own size first. */
IDirect3DSurface9 *rs_sample(DevState *s)
{
    if (!s->ms_rt) return s->back ? s->back->d3dsurf : NULL;
    D3DSURFACE_DESC d;
    if (FAILED(IDirect3DSurface9_GetDesc(s->ms_rt, &d)) || d.MultiSampleType == D3DMULTISAMPLE_NONE) return s->ms_rt;
    if (!s->ms_resolve) {
        HRESULT hr = IDirect3DDevice9_CreateRenderTarget(s->dev, d.Width, d.Height, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &s->ms_resolve, NULL);
        if (FAILED(hr)) { static int bad; if (!bad++) d9log("render scale: resolve surface failed %08lx", hr); return s->ms_rt; }
    }
    if (FAILED(IDirect3DDevice9_StretchRect(s->dev, s->ms_rt, NULL, s->ms_resolve, NULL, D3DTEXF_NONE))) return s->ms_rt;
    return s->ms_resolve;
}

void ms_gpu_(DevState *s)
{
    if (s->back_dirty) {
        HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, s->back->d3dsurf, NULL, s->ms_rt, NULL, rs_filter(s));
        static unsigned n, bad;
        if (FAILED(hr) && !bad++) d9log("msaa: copying the back buffer up failed %08lx", hr);
        if (++n == 1 || n % 5000 == 0) d9log("msaa: %u back buffer -> draw target copies", n);
        s->back_dirty = 0;
    }
    s->ms_dirty = 1;
}

void ms_read_(DevState *s)
{
    IDirect3DSurface9 *src = rs_sample(s);
    HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, src, NULL, s->back->d3dsurf, NULL, rs_filter(s));
    static unsigned n, bad;
    if (FAILED(hr) && !bad++) d9log("msaa: resolve failed %08lx", hr);
    if (++n == 1 || n % 5000 == 0) d9log("msaa: %u resolves", n);
    s->ms_dirty = 0;
}

void ms_drop(DevState *s)
{
    if (!s->ms_rt && !s->ms_resolve) return;
    if (s->ms_rt) ms_read(s);
    if (s->back && s->back->d3dsurf) IDirect3DDevice9_SetRenderTarget(s->dev, 0, s->back->d3dsurf);
    if (s->auto_z) { IDirect3DDevice9_SetDepthStencilSurface(s->dev, s->auto_z); IDirect3DSurface9_Release(s->auto_z); s->auto_z = NULL; }
    if (s->ms_z) { IDirect3DSurface9_Release(s->ms_z); s->ms_z = NULL; }
    if (s->ms_rt) { IDirect3DSurface9_Release(s->ms_rt); s->ms_rt = NULL; }
    if (s->ms_resolve) { IDirect3DSurface9_Release(s->ms_resolve); s->ms_resolve = NULL; }
    s->ms_n = 0; s->ms_dirty = s->back_dirty = 0;
}

/* n is the multisample count, or 0 for a plain target (render scale alone). w,h is its size. */
static int ms_make(DevState *s, int n, UINT w, UINT h)
{
    D3DDEVICE_CREATION_PARAMETERS cp;
    if (FAILED(IDirect3DDevice9_GetCreationParameters(s->dev, &cp))) return 0;
    D3DMULTISAMPLE_TYPE t = D3DMULTISAMPLE_NONE;
    if (n > 1) {
        t = (D3DMULTISAMPLE_TYPE)n;
        for (; t >= D3DMULTISAMPLE_2_SAMPLES; t--)
            if (SUCCEEDED(IDirect3D9_CheckDeviceMultiSampleType(g_ras.d3d, cp.AdapterOrdinal, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, TRUE, t, NULL)) &&
                SUCCEEDED(IDirect3D9_CheckDeviceMultiSampleType(g_ras.d3d, cp.AdapterOrdinal, D3DDEVTYPE_HAL, D3DFMT_D24S8, TRUE, t, NULL))) break;
        if (t < D3DMULTISAMPLE_2_SAMPLES) { d9log("msaa: %dx not supported", n); return 0; }
    }
    HRESULT hr = IDirect3DDevice9_CreateRenderTarget(s->dev, w, h, D3DFMT_X8R8G8B8, t, 0, FALSE, &s->ms_rt, NULL);
    if (FAILED(hr)) { d9log("msaa: CreateRenderTarget %ux%u %dx failed %08lx", w, h, (int)t, hr); s->ms_rt = NULL; return 0; }
    if (s->zbuf) {
        hr = IDirect3DDevice9_CreateDepthStencilSurface(s->dev, w, h, D3DFMT_D24S8, t, 0, FALSE, &s->ms_z, NULL);
        if (FAILED(hr)) { d9log("msaa: CreateDepthStencilSurface failed %08lx", hr); s->ms_z = NULL; ms_drop(s); return 0; }
        IDirect3DDevice9_GetDepthStencilSurface(s->dev, &s->auto_z);
    }
    /* the first copy up tells whether this device can StretchRect into the target */
    D3DTEXTUREFILTERTYPE f = (w == s->bbw && h == s->bbh) ? D3DTEXF_NONE : D3DTEXF_LINEAR;
    hr = IDirect3DDevice9_StretchRect(s->dev, s->back->d3dsurf, NULL, s->ms_rt, NULL, f);
    if (FAILED(hr)) { d9log("msaa: StretchRect into the draw target failed %08lx: left off", hr); ms_drop(s); return 0; }
    IDirect3DDevice9_SetRenderTarget(s->dev, 0, s->ms_rt);
    rs_viewport_to_target(s);
    if (s->ms_z) {
        IDirect3DDevice9_SetDepthStencilSurface(s->dev, s->ms_z);
        IDirect3DDevice9_Clear(s->dev, 0, NULL, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1.0f, 0);
    }
    s->ms_n = n > 1 ? n : 0; s->ms_dirty = s->back_dirty = 0;
    d9log("draw target: %ux%u (back buffer %ux%u)%s", w, h, s->bbw, s->bbh, n > 1 ? ", multisampled" : "");
    return 1;
}

static int scale_percent(void)
{
    int p = g_opt_scale;
    if (p < 25 || p > 200) return 100;
    return p;
}

/* at Present: switch on, off or to a new size between frames */
void ms_frame(DevState *s)
{
    if (!s->dev || !s->back || !s->back->d3dsurf) return;
    int pct = scale_percent();
    UINT w = (s->bbw * (UINT)pct + 50) / 100, h = (s->bbh * (UINT)pct + 50) / 100;
    if (!w) w = 1;
    if (!h) h = 1;
    int samples = g_msaa_want > 1 ? g_msaa_want : 0;
    int want = samples || pct != 100;
    static int failed_key = -1;
    if (s->ms_rt) {
        D3DSURFACE_DESC d;
        IDirect3DSurface9_GetDesc(s->ms_rt, &d);
        if (want && s->ms_n == samples && d.Width == w && d.Height == h) {
            rs_viewport_to_target(s);   /* the engine does not re-send the viewport when only our target changed size */
            return;
        }
        ms_drop(s);
        if (!want) d9log("draw target: off");
    }
    if (!want) return;
    int key = samples * 1000003 + pct;
    if (key == failed_key) return;
    if (ms_make(s, samples, w, h)) return;
    if (samples && pct != 100 && ms_make(s, 0, w, h)) {
        d9log("render scale: multisampling at %u%% failed, scaling without it", pct);
        return;
    }
    failed_key = key;
}
