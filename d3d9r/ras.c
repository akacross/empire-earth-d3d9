/* The rasterizer: device, frame loop, render states, 2D drawing. Transcribed from the DX7
 * renderer's behaviour (see analysis/layouts.md) onto D3D9. 3D world drawing is left to the
 * generated defaults (they log and return success). */
#include "d9r.h"
#include <dxgi.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#define R ((Ras *)self)
#define VT(obj) (*(void ***)(obj))
typedef void (TC *set2_t)(void *, unsigned long, unsigned long);

Screen *screen_new(Ras *r, UINT adapter);

static void surf_unref(Surf *s)
{
    if (s && --s->base.refcount <= 0) ((void *(TC *)(void *, unsigned))VT(s)[0])(s, 1);
}

static void xpose(D3DMATRIX *out, const float *m)
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) out->m[i][j] = m[j * 4 + i];
}
static const D3DMATRIX IDENT = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};

/* ---------------------------------------------------------------- 2D / 3D transform sets */
/* DX7's 2D transform set (0x1000af11) is an orthographic projection built from the viewport size that
 * SetViewport stored (per-screen +0x8/+0xc): x' = 2x / vp.w - 1, y' = 1 - 2y / vp.h. So 2D coordinates are
 * relative to the viewport's top-left corner, and the viewport scales them by exactly 1. We used the back
 * buffer size instead, which squeezed everything drawn under a narrowed viewport (the minimap's camera box
 * and flares, EE-AOC.exe 0x675ba1) into the viewport's top-left corner. The projection is rebuilt whenever
 * the viewport size changes. */
static void set2d_size(DevState *s, DWORD w, DWORD h);
static void set2d(Ras *r, unsigned long id)
{
    DevState *s = dst(r, id);
    if (!s->dev) return;
    d7_rs(s, 136, TRUE);                          /* CLIPPING */
    set2d_size(s, s->vpw > 0 ? (DWORD)s->vpw : (s->bbw ? s->bbw : 1), s->vph > 0 ? (DWORD)s->vph : (s->bbh ? s->bbh : 1));
}
/* our own back-buffer overlays (text, blits) use back-buffer pixels under a full-screen viewport */
static void set2d_full(Ras *r, unsigned long id)
{
    DevState *s = dst(r, id);
    if (!s->dev) return;
    d7_rs(s, 136, TRUE);
    set2d_size(s, s->bbw ? s->bbw : 1, s->bbh ? s->bbh : 1);
}
static void set2d_size(DevState *s, DWORD w, DWORD h)
{
    if (s->mode2d && s->vp2d[0] == w && s->vp2d[1] == h) return;
    D3DMATRIX p = IDENT;
    p._11 = 2.0f / (float)w;
    p._22 = -2.0f / (float)h;
    p._41 = -1.0f; p._42 = 1.0f;
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_WORLD, &IDENT);
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_VIEW, &IDENT);
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_PROJECTION, &p);
    s->vp2d[0] = w; s->vp2d[1] = h;
    s->mode2d = 1; s->mode3d = 0;
}

static void set3d(Ras *r, unsigned long id)
{
    DevState *s = dst(r, id);
    GEScreenRecord *rc = rec(r, id);
    if (!s->dev) return;
    GEXform m = {{1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1}}, out = {{0}};
    E.Xform_Apply(&m, rc->viewport + 0xf0, &out);
    D3DMATRIX v, p;
    xpose(&v, out.m);
    xpose(&p, (const float *)(rc->viewport + (rc->projection_mode == 1 ? 0x1f0 : 0x1b0)));
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_VIEW, &v);
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_PROJECTION, &p);
    s->mode2d = 0; s->mode3d = 1;
}
void ras_set3d(Ras *r, unsigned long id) { set3d(r, id); }
void ras_camview(GEScreenRecord *rc, D3DMATRIX *v)   /* the VIEW set3d loads (water3.c) */
{
    GEXform m = {{1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1}}, out = {{0}};
    E.Xform_Apply(&m, rc->viewport + 0xf0, &out);
    xpose(v, out.m);
}
void ras_set2d(Ras *r, unsigned long id) { set2d(r, id); }

/* ---------------------------------------------------------------- rasterizer setup */
long TC SLOT(ras, 70)(void *self)                         /* ActivateRasterizer */
{
    *E.Ras_sActive = self;
    if (!R->d3d) R->d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!R->d3d) { d9log("Direct3DCreate9 failed"); return GE_FAIL; }
    UINT n = IDirect3D9_GetAdapterCount(R->d3d);
    d9log("ActivateRasterizer: %u adapter(s)", n);
    for (UINT a = 0; a < n && a < MAX_SCREENS; a++) {
        Screen *sc = screen_new(R, a);
        if (!sc) continue;
        if (((unsigned char (TC *)(void *, void *))VT(self)[78])(self, sc))
            ((long (TC *)(void *, void *))VT(self)[3])(self, sc);
        else
            ((void *(TC *)(void *, unsigned))VT(sc)[19])(sc, 1);
    }
    return GE_OK;
}

unsigned char TC SLOT(ras, 78)(void *self, Screen *sc) { (void)self; return sc && sc->nmodes > 0; }

long TC SLOT(ras, 3)(void *self, Screen *sc)              /* AddValidScreen */
{
    long rv = E.Ras_AddValidScreen(self, sc);
    if (rv == 0) d7compat_screen_added(R, (unsigned long)(R->base.screens.last - R->base.screens.first) - 1, sc);
    d9log("AddValidScreen(%p adapter %u) -> %ld, screens now %u", (void *)sc, sc->adapter, rv,
          (unsigned)(R->base.screens.last - R->base.screens.first));
    return rv;
}

long TC SLOT(ras, 12)(void *self)                         /* Deactivate */
{
    unsigned n = (unsigned)(R->base.screens.last - R->base.screens.first);
    for (unsigned i = 0; i < n && i < MAX_SCREENS; i++) {
        DevState *s = &R->st[i];
        GEScreenRecord *rc = rec(R, i);
        ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, NULL, i);
        if (s->dev) {
            /* DX7 0x1000ab8c: RemoveAllLights before the device goes, which also frees the light slots */
            ((long (TC *)(void *, unsigned long))VT(self)[35])(self, i);
            if (rc->render_target) { surf_unref(rc->render_target); rc->render_target = NULL; }
            if (s->back && s->back->d3dsurf) { IDirect3DSurface9_Release(s->back->d3dsurf); s->back->d3dsurf = NULL; }
            if (s->null_tex) IDirect3DTexture9_Release(s->null_tex);
            if (s->txt_tex) IDirect3DTexture9_Release(s->txt_tex);
            surf_drop_rts();
            IDirect3DDevice9_Release(s->dev);
            d9log("device %u released", i);
        }
        if (rc->screen) ((void *(TC *)(void *, unsigned))VT(rc->screen)[19])(rc->screen, 1);
        memset(s, 0, sizeof *s);
        memset(&R->d7[i], 0, sizeof R->d7[i]);
        R->d7_ptrs[i] = NULL;
    }
    R->d7_last = R->d7_first;
    return E.Ras_Deactivate(self);
}

void *TC SLOT(ras, 69)(void *self, unsigned flags) { (void)flags; return self; }   /* static object */

static void fill_pp(D3DPRESENT_PARAMETERS *pp, DevState *s, int zbuf, int vsync)
{
    memset(pp, 0, sizeof *pp);
    pp->BackBufferWidth = s->bbw;
    pp->BackBufferHeight = s->bbh;
    pp->BackBufferFormat = D3DFMT_X8R8G8B8;
    pp->BackBufferCount = 1;
    pp->SwapEffect = D3DSWAPEFFECT_COPY;          /* the engine expects back buffer contents to persist */
    pp->hDeviceWindow = s->hwnd;
    pp->Windowed = TRUE;
    pp->EnableAutoDepthStencil = zbuf;
    pp->AutoDepthStencilFormat = D3DFMT_D24S8;
    pp->Flags = D3DPRESENTFLAG_LOCKABLE_BACKBUFFER;
    pp->PresentationInterval = vsync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
    s->vsync_cur = vsync != 0;
}

static GESurfDesc mkdesc(uint32_t type, uint32_t fmt, uint32_t w, uint32_t h, uint32_t depth)
{
    GESurfDesc d = {0};
    d.type = type; d.fmt = fmt; d.width = w; d.height = h; d.depth = depth; d.renderable3d = 1;
    return d;
}

/* device creation shared by ActivateScreen and ActivateRenderingSurface (DX7 did it in slot 71) */
static long create_dev(Ras *r, unsigned long id, Screen *sc, int zbuf, int vsync)
{
    DevState *s = dst(r, id);
    D3DPRESENT_PARAMETERS pp;
    fill_pp(&pp, s, zbuf, vsync);
    HRESULT hr = IDirect3D9_CreateDevice(r->d3d, sc->adapter, D3DDEVTYPE_HAL, s->hwnd,
                                         D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_MULTITHREADED,
                                         &pp, &s->dev);
    if (FAILED(hr))
        hr = IDirect3D9_CreateDevice(r->d3d, sc->adapter, D3DDEVTYPE_HAL, s->hwnd,
                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE | D3DCREATE_MULTITHREADED,
                                     &pp, &s->dev);
    if (FAILED(hr)) { d9log("CreateDevice failed %08lx", hr); s->dev = NULL; return GE_FAIL; }
    d9log("device %p created", (void *)s->dev);
    opt_device_reset();
    d7compat_device(r, id);
    return GE_OK;
}

/* the rest of activation: record fields, texture manager, then the state DX7's device setup left */
static long finish_activate(void *self, unsigned long id, void *texmgr, GEWindow *win, Surf *front, Surf *back, Surf *zb)
{
    GEScreenRecord *rc = rec(R, id);
    DevState *s = dst(R, id);
    Screen *sc = rc->screen;
    s->zbuf = zb;
    s->front = front; s->back = back;
    d7_reset_cache(s);
    s->mode2d = s->mode3d = 0;

    sc->base.texture_manager = texmgr;
    if (texmgr) ((void **)texmgr)[0x14 / 4] = sc;
    rc->primary = front;
    rc->secondary = back;
    rc->render_target = NULL;
    rc->current_texture = NULL;
    rc->window = win;
    rc->screen_activated = 1;
    ((void (TC *)(void *, void *, unsigned long))VT(self)[77])(self, back, id);
    back->base.refcount++;

    /* fixed state D3D7 had by default or that DX7 set at device creation */
    IDirect3DDevice9_SetRenderState(s->dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    /* set by DX7 when it creates the device (0x1000a1b9): no specular, normalised normals for
       scaled model transforms, no local viewer, linear vertex fog, specular/emissive from material */
    d7_rs(s, 29, FALSE);                          /* SPECULARENABLE */
    d7_rs(s, 136, FALSE);                         /* CLIPPING: off until a 3D draw or Set2DMode turns it on */
    d7_rs(s, 143, TRUE);                          /* NORMALIZENORMALS */
    d7_rs(s, 142, FALSE);                         /* LOCALVIEWER */
    d7_rs(s, 140, D3DFOG_LINEAR);                 /* FOGVERTEXMODE */
    d7_rs(s, 146, D3DMCS_MATERIAL);               /* SPECULARMATERIALSOURCE */
    d7_rs(s, 148, D3DMCS_MATERIAL);               /* EMISSIVEMATERIALSOURCE */

    uint32_t *st = &rc->alpha_testing;
    for (uint32_t *p = st; p <= &rc->zcompare; p++) *p = 0xfffffff0;
    *(uint32_t *)&rc->alpha_ref = 0x4f800000;     /* 2^32: forces the first SetAlphaTestingRefValue */
    R->base.culling = 0xfffffff0;
    void **vt = VT(self);
    ((set2_t)vt[37])(self, 0, id);
    ((set2_t)vt[38])(self, 0, id);
    ((void (TC *)(void *, float, unsigned long))vt[39])(self, 0.0f, id);
    ((set2_t)vt[42])(self, 0, id);
    ((void (TC *)(void *, unsigned long, unsigned long, unsigned long))vt[43])(self, 1, 0, id);
    ((set2_t)vt[44])(self, 0, id);
    ((void (TC *)(void *, unsigned long))vt[45])(self, 0);
    ((set2_t)vt[49])(self, 0, id);
    ((set2_t)vt[50])(self, 0, id);
    ((set2_t)vt[51])(self, 0, id);
    ((set2_t)vt[56])(self, 0, id);
    ((set2_t)vt[57])(self, 1, id);
    ((set2_t)vt[58])(self, 1, id);
    ((set2_t)vt[59])(self, 1, id);
    ((set2_t)vt[60])(self, 0, id);
    ((set2_t)vt[64])(self, 0, id);
    ((set2_t)vt[65])(self, 0, id);
    set3d(R, id);
    return GE_OK;
}

/* ActivateScreen(id, texmgr, window, backbuffers, zbuffer, zfmt) */
long TC SLOT(ras, 0)(void *self, unsigned long id, void *texmgr, GEWindow *win, unsigned long bbcount,
                     unsigned char zbuf, unsigned long zfmt)
{
    GEScreenRecord *rc = rec(R, id);
    DevState *s = dst(R, id);
    Screen *sc = rc->screen;
    if (!sc || !win) return GE_FAIL;
    const GEVideoMode *mode = &sc->modes[sc->cur];
    s->hwnd = win->hwnd;
    if (sc->fullscreen) { s->bbw = mode->width; s->bbh = mode->height; }
    else { s->bbw = win->width; s->bbh = win->height; }
    d9log("ActivateScreen id %lu: hwnd %p %ux%u (%s, mode %ux%u), bb %lu, z %d fmt %lu", id, win->hwnd,
          s->bbw, s->bbh, sc->fullscreen ? "fullscreen" : "windowed", mode->width, mode->height, bbcount, zbuf, zfmt);
    int d9_windowed(void);
    if (sc->fullscreen && !d9_windowed()) {       /* borderless window covering the mode size at 0,0 */
        SetWindowPos(s->hwnd, HWND_TOP, 0, 0, s->bbw, s->bbh, SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    if (create_dev(R, id, sc, zbuf, rc->wait_vsync) != GE_OK) return GE_FAIL;
    void sdlin_set_game_size(unsigned w, unsigned h);
    sdlin_set_game_size(s->bbw, s->bbh);

    /* descriptions as DX7 0x10009b21 asks CreateSurface for them: fullscreen, a flip chain whose back buffer
       gets the same description with type 7 (CreateSurface rewrites it); windowed, a primary without back
       buffers and a separate offscreen surface of the window's size */
    int flip = sc->fullscreen && bbcount;
    Surf *front = surf_new(sc, &(GESurfDesc){0}, SK_FRONT);
    GESurfDesc bd = mkdesc(flip ? 7 : 1, 1, s->bbw, s->bbh, 32);
    bd.backbuffers = flip ? bbcount : 0;
    Surf *back = surf_new(sc, &bd, SK_BACK);
    front->desc = mkdesc(flip ? 2 : 0, 1, s->bbw, s->bbh, 32);
    front->desc.backbuffers = sc->fullscreen ? bbcount : 0;
    IDirect3DDevice9_GetBackBuffer(s->dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &back->d3dsurf);
    if (sc->fullscreen && bbcount) {
        front->attached = back;
        front->att_first = &front->attached; front->att_last = front->att_end = front->att_first + 1;
    }
    if (zbuf) {                                   /* DX7: depth 32 for format 9, else 16; CreateSurface then picks the
                                                     format (12: D16 first, 13: D32 first) and keeps that depth */
        GESurfDesc zd = mkdesc(3, zfmt == 12 ? 11 : zfmt == 13 ? 9 : zfmt, s->bbw, s->bbh, zfmt == 9 ? 32 : 16);
        s->zbuf = surf_new(sc, &zd, SK_ZBUF);
    }
    return finish_activate(self, id, texmgr, win, front, back, s->zbuf);
}

/* ActivateRenderingSurface(id, texmgr, window, width, height), DX7 0x100098e3: activates the screen
 * with a single offscreen surface (type 1, current mode's format, width x height, 3D-renderable) as both
 * primary and secondary and no z-buffer, then the same device setup as ActivateScreen (DX7 slot 71 with
 * front == back). DX7 retried with a 16-bit mode if the 32-bit surface or device failed; the D3D9
 * back buffer is always X8R8G8B8, so there is nothing to retry with. Not called by the game so far. */
long TC SLOT(ras, 1)(void *self, unsigned long id, void *texmgr, GEWindow *win, unsigned long w, unsigned long h)
{
    GEScreenRecord *rc = rec(R, id);
    DevState *s = dst(R, id);
    Screen *sc = rc->screen;
    if (!sc || !win || !w || !h) return GE_FAIL;
    const GEVideoMode *mode = &sc->modes[sc->cur];
    d9log("ActivateRenderingSurface id %lu: hwnd %p %lux%lu (mode %ux%u %u bpp fmt %u)", id, win->hwnd, w, h,
          mode->width, mode->height, mode->bpp, mode->fmt);
    s->hwnd = win->hwnd;
    s->bbw = w; s->bbh = h;
    if (create_dev(R, id, sc, 0, rc->wait_vsync) != GE_OK) return GE_FAIL;
    GESurfDesc d = mkdesc(1, mode->bpp == 32 ? mode->fmt : 1, w, h, 32);
    Surf *surf = surf_new(sc, &d, SK_BACK);
    IDirect3DDevice9_GetBackBuffer(s->dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &surf->d3dsurf);
    return finish_activate(self, id, texmgr, win, surf, surf, NULL);
}

long TC SLOT(ras, 71)(void *self, unsigned long id, void *a, void *b, void *c, void *d)
{ (void)self; (void)id; (void)a; (void)b; (void)c; (void)d; return GE_OK; }
long TC SLOT(ras, 79)(void *self, unsigned long id) { (void)self; (void)id; return GE_OK; }

/* ---------------------------------------------------------------- frame */
/* applies a viewport to the device: clipped to the target (Wine's D3D7 SetViewport would refuse one that sticks out
   and keep the old one; never seen) with the z range kept within 0..1 */
static void apply_viewport(DevState *s, int x, int y, int w, int h, float zn, float zf)
{
    if (!s->dev) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)s->bbw) w = s->bbw - x;
    if (y + h > (int)s->bbh) h = s->bbh - y;
    if (w <= 0 || h <= 0) return;
    if (!(zn >= 0.0f)) zn = 0.0f; else if (zn > 1.0f) zn = 1.0f;
    if (!(zf >= 0.0f)) zf = 0.0f; else if (zf > 1.0f) zf = 1.0f;
    if (zf < zn) zf = zn;
    static float lzn = -1, lzf = -1; static int nlog;
    if ((zn != lzn || zf != lzf) && nlog < 8) { nlog++; d9log("SetViewport: z range %.2f..%.2f", zn, zf); lzn = zn; lzf = zf; }
    unsigned tw = (unsigned)w, th = (unsigned)h;
    if (s->ms_rt) rs_size(s, &tw, &th);
    D3DVIEWPORT9 v;
    if (s->ms_rt && s->bbw && s->bbh && (tw != s->bbw || th != s->bbh)) {
        v.X = (DWORD)((uint64_t)x * tw / s->bbw);
        v.Y = (DWORD)((uint64_t)y * th / s->bbh);
        v.Width = (DWORD)((uint64_t)w * tw / s->bbw);
        v.Height = (DWORD)((uint64_t)h * th / s->bbh);
        if (!v.Width) v.Width = 1;
        if (!v.Height) v.Height = 1;
        if (v.X >= tw) v.X = tw - 1;
        if (v.Y >= th) v.Y = th - 1;
        if (v.X + v.Width > tw) v.Width = tw - v.X;
        if (v.Y + v.Height > th) v.Height = th - v.Y;
    } else v = (D3DVIEWPORT9){ (DWORD)x, (DWORD)y, (DWORD)w, (DWORD)h, 0, 0 };
    v.MinZ = zn; v.MaxZ = zf;
    HRESULT vhr = IDirect3DDevice9_SetViewport(s->dev, &v);
    { extern int g_w3trace; if (g_w3trace == 2) { D3DVIEWPORT9 g; IDirect3DDevice9_GetViewport(s->dev, &g);
        d9log("trace: viewport z %.2f..%.2f hr %08lx, device has %.4f..%.4f", zn, zf, vhr, g.MinZ, g.MaxZ); } }
}
/* The engine sets the viewport when it changes, not when we swap in a larger draw target. A 1920x1080
   viewport left on a 3840x2160 target draws only the top-left quarter (the rest stays uninitialized). */
void rs_viewport_to_target(DevState *s)
{
    if (!s->dev || !s->ms_rt || !s->bbw || !s->bbh || s->vpw <= 0 || s->vph <= 0) return;
    unsigned tw, th;
    rs_size(s, &tw, &th);
    if (tw == s->bbw && th == s->bbh) return;
    D3DVIEWPORT9 cur;
    float zn = 0, zf = 1;
    if (SUCCEEDED(IDirect3DDevice9_GetViewport(s->dev, &cur))) { zn = cur.MinZ; zf = cur.MaxZ; }
    apply_viewport(s, s->vpx, s->vpy, s->vpw, s->vph, zn, zf);
}
void TC SLOT(ras, 62)(void *self, const uint8_t *vp, unsigned long id)   /* SetViewport */
{
    E.Ras_SetViewport(self, vp, id);
    DevState *s = dst(R, id);
    const GERect *g = (const GERect *)(vp + 0x10);
    int x = (int)floorf(g->left), y = (int)floorf(g->top);
    int w = (int)floorf(g->right - g->left), h = (int)floorf(g->bottom - g->top);
    /* DX7 0x1000c6a1 takes dvMinZ/dvMaxZ from GEViewport +0x280/+0x284. The world render sets 1..1 for the
     * sky (EE-AOC 0x5131a4) and 0..0 for the overlays drawn after the terrain (selection rings, grid
     * lines, area rings), so those always pass the depth test; 0..1 for everything else. */
    float zn = *(const float *)(vp + 0x280), zf = *(const float *)(vp + 0x284);
    s->vpx = x; s->vpy = y; s->vpw = w; s->vph = h;
    if (id < MAX_SCREENS) {                       /* DX7 keeps what it applied in its D3DVIEWPORT7 and sets +0x6d */
        D7ScreenState *d = &R->d7[id];
        d->vpx = (uint32_t)x; d->vpy = (uint32_t)y; d->rtw = (uint32_t)w; d->rth = (uint32_t)h;
        d->vpminz = zn; d->vpmaxz = zf;
        d->mode3d = 1;
    }
    apply_viewport(s, x, y, w, h, zn, zf);
}

void TC SLOT(ras, 77)(void *self, Surf *surf, unsigned long id)          /* SetRenderTarget */
{
    GEScreenRecord *rc = rec(R, id);
    DevState *s = dst(R, id);
    /* DX7 0x1000bbd3 does everything only when the target changes (BeginScene calls this every frame) */
    if (rc->render_target == surf) return;
    if (surf) surf->base.refcount++;
    surf_unref(rc->render_target);
    rc->render_target = surf;
    if (!surf || !s->dev) return;
    if (surf->kind != SK_BACK) {
        static int warned;
        if (!warned++) d9log("SetRenderTarget: non-back-buffer target %p (type %u) not supported", (void *)surf, surf->desc.type);
        return;
    }
    if (surf->d3dsurf) IDirect3DDevice9_SetRenderTarget(s->dev, 0, s->ms_rt ? s->ms_rt : surf->d3dsurf);
    if (s->bbw != surf->desc.width || s->bbh != surf->desc.height) s->mode2d = 0;
    s->bbw = surf->desc.width; s->bbh = surf->desc.height;
    /* DX7 0x1000bbd3: the last applied viewport keeps its x, y and z range, takes the target's size and is
       applied as it is: no base SetViewport, no dirty flag. At activation that is {0, 0, w, h, 0, 1}. */
    if (id < MAX_SCREENS) {
        D7ScreenState *d = &R->d7[id];
        d->rtw = s->bbw; d->rth = s->bbh;
        s->vpx = (int)d->vpx; s->vpy = (int)d->vpy; s->vpw = (int)s->bbw; s->vph = (int)s->bbh;
        apply_viewport(s, (int)d->vpx, (int)d->vpy, (int)s->bbw, (int)s->bbh, d->vpminz, d->vpmaxz);
    }
}

long TC SLOT(ras, 4)(void *self, Surf *surf, unsigned long id)           /* BeginScene */
{
    DevState *s = dst(R, id);
    ((void (TC *)(void *, void *, unsigned long))VT(self)[77])(self, surf, id);
    if (!s->dev) return GE_LOST;
    EnterCriticalSection(&R->cs);                 /* the cursor thread checks frame_open under the lock */
    s->frame_open = 1;
    LeaveCriticalSection(&R->cs);
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    /* DX7 BeginScene (0x1000a6bb) only sets the render target and calls the device's BeginScene: no clear.
     * In a match the engine clears the z-buffer itself (ClearZBuffer, twice a frame) and never the colour
     * buffer; the terrain and the interface cover the screen. */
    return GE_OK;
}

long TC SLOT(ras, 28)(void *self, unsigned long id)                      /* EndScene */
{
    DevState *s = dst(R, id);
    if (s->dev && s->in_scene) { IDirect3DDevice9_EndScene(s->dev); s->in_scene = 0; }
    return GE_OK;
}

static D3DRECT d3drect(const GERect *g)
{
    D3DRECT r = { (LONG)floorf(g->left), (LONG)floorf(g->top), (LONG)floorf(g->right), (LONG)floorf(g->bottom) };
    return r;
}

long TC SLOT(ras, 6)(void *self, const GEColor *c, const GERect *rect, unsigned long id)   /* Clear */
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    D3DRECT r = d3drect(rect);
    D3DCOLOR col = D3DCOLOR_COLORVALUE(c->r, c->g, c->b, 1.0f);
    if (r.x2 <= r.x1 || r.y2 <= r.y1) {          /* DX7 passes the rectangle as is: an empty one clears nothing */
        static int n;
        if (!n++) d9log("Clear with an empty rectangle %ld,%ld-%ld,%ld: nothing cleared, as DX7", r.x1, r.y1, r.x2, r.y2);
        return GE_OK;
    }
    LONGLONG t0 = prof_now();
    ms_gpu(s);
    IDirect3DDevice9_Clear(s->dev, 1, &r, D3DCLEAR_TARGET, col, 1.0f, 0);
    prof_add(P_CLEAR, t0, (uint32_t)((r.x2 - r.x1) * (r.y2 - r.y1)));
    return GE_OK;
}

long TC SLOT(ras, 7)(void *self, float z, const GERect *rect, unsigned long id)            /* ClearZBuffer */
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    if (!s->zbuf) return GE_OK;
    D3DRECT r = d3drect(rect);
    if (r.x2 <= r.x1 || r.y2 <= r.y1) {          /* DX7 passes the rectangle as is: an empty one clears nothing */
        static int n;
        if (!n++) d9log("ClearZBuffer with an empty rectangle %ld,%ld-%ld,%ld: nothing cleared, as DX7", r.x1, r.y1, r.x2, r.y2);
        return GE_OK;
    }
    LONGLONG t0 = prof_now();
    IDirect3DDevice9_Clear(s->dev, 1, &r, D3DCLEAR_ZBUFFER, 0, z, 0);
    prof_add(P_ZCLEAR, t0, (uint32_t)((r.x2 - r.x1) * (r.y2 - r.y1)));
    return GE_OK;
}

static void replay_states(DevState *s)
{
    DWORD rs[256]; uint8_t rss[256];
    DWORD tss[2][32]; uint8_t tsss[2][32];
    memcpy(rs, s->rs, sizeof rs); memcpy(rss, s->rs_set, sizeof rss);
    memcpy(tss, s->tss, sizeof tss); memcpy(tsss, s->tss_set, sizeof tsss);
    d7_reset_cache(s);
    for (int i = 0; i < 256; i++) if (rss[i]) d7_rs(s, i, rs[i]);
    for (int st = 0; st < 2; st++)
        for (int i = 0; i < 32; i++) if (tsss[st][i]) d7_tss(s, st, i, tss[st][i]);
    IDirect3DDevice9_SetRenderState(s->dev, D3DRS_LIGHTING, rss[137] ? rs[137] : FALSE);
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    s->mode2d = s->mode3d = 0;
    s->tex_bound = NULL;
}

static int do_reset(Ras *r, unsigned long id);
static int try_reset(Ras *r, unsigned long id)
{
    DevState *s = dst(r, id);
    HRESULT hr = IDirect3DDevice9_TestCooperativeLevel(s->dev);
    if (hr == D3DERR_DEVICELOST) return 0;
    if (hr != D3DERR_DEVICENOTRESET && hr != D3D_OK) return 0;
    return do_reset(r, id);
}
/* RestoreAllSurfaces for a screen (DX7 0x1000de68): TestCooperativeLevel; while the device is lost, sleep 100 ms and
   fail, as DX7 does; once it can be reset, reset it (DX7's IDirectDraw7::RestoreAllSurfaces). */
long ras_restore_screen(Ras *r, Screen *sc)
{
    unsigned long n = (unsigned long)(r->base.screens.last - r->base.screens.first);
    for (unsigned long id = 0; id < n && id < MAX_SCREENS; id++) {
        DevState *s = dst(r, id);
        if (rec(r, id)->screen != sc || !s->dev) continue;
        HRESULT hr = IDirect3DDevice9_TestCooperativeLevel(s->dev);
        if (hr == D3DERR_DEVICELOST) { Sleep(100); return GE_FAIL; }
        if (hr == D3DERR_DEVICENOTRESET && !do_reset(r, id)) return GE_FAIL;
    }
    return GE_OK;
}
static int do_reset_locked(Ras *r, unsigned long id);
/* The whole reset runs under the lock: the game's cursor thread (ras_front_begin) draws into the back buffer
   and presents from its own thread, and a Reset that outlasts its 50 ms grace after a Present would otherwise
   let it use the released back-buffer surface or present while the swap chain is rebuilt. One start-up run
   died with a native "double free or corruption" right at the vsync reset (2026-12-13, 1 run in 68). */
static int do_reset(Ras *r, unsigned long id)
{
    EnterCriticalSection(&r->cs);
    int ok = do_reset_locked(r, id);
    LeaveCriticalSection(&r->cs);
    return ok;
}
static int do_reset_locked(Ras *r, unsigned long id)
{
    DevState *s = dst(r, id);
    if (!s->dev || !s->back) return 0;
    /* Reset fails while a scene is open, and the back buffer is released just below. The cursor thread can
       leave one open when it only reads the front buffer (it presents, and ends the scene, only on a draw). */
    if (s->in_scene) { IDirect3DDevice9_EndScene(s->dev); s->in_scene = 0; }
    ms_drop(s);
    gamma_device_gone(); water_device_gone(); textblend_device_gone(); text_cache_flush();   /* their DEFAULT-pool textures must go before Reset */
    if (s->back->d3dsurf) { IDirect3DSurface9_Release(s->back->d3dsurf); s->back->d3dsurf = NULL; }
    if (s->txt_tex) { IDirect3DTexture9_Release(s->txt_tex); s->txt_tex = NULL; s->txt_w = s->txt_h = 0; }
    surf_drop_rts();
    int prev_vsync = s->vsync_cur;             /* fill_pp records the interval before Reset has applied it */
    D3DPRESENT_PARAMETERS pp;
    fill_pp(&pp, s, s->zbuf != NULL, rec(r, id)->wait_vsync);
    HRESULT hr = IDirect3DDevice9_Reset(s->dev, &pp);
    IDirect3DSurface9 *bb = NULL;
    HRESULT ghr = FAILED(hr) ? hr : IDirect3DDevice9_GetBackBuffer(s->dev, 0, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    d9log("device reset -> %08lx (back buffer %08lx)", hr, ghr);
    if (FAILED(hr) || FAILED(ghr) || !bb) {
        if (bb) IDirect3DSurface9_Release(bb);
        s->vsync_cur = prev_vsync;             /* the swap chain still has the old interval: try again next frame */
        return 0;
    }
    s->back->d3dsurf = bb;
    IDirect3DDevice9_SetRenderTarget(s->dev, 0, s->back->d3dsurf);
    replay_states(s);
    return 1;
}

void movie_test_hook(unsigned long id);
/* test hook: D9R_SHOTDIR=<windows dir> writes the back buffer as shotNNN.bmp every D9R_SHOTEVERY
 * seconds (default 10), so a run can be checked when the desktop can't be captured */
static void write_shot(DevState *s, const char *path)
{
    D3DLOCKED_RECT lr;
    ms_read(s);
    if (FAILED(IDirect3DSurface9_LockRect(s->back->d3dsurf, &lr, NULL, D3DLOCK_READONLY))) return;
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD w = s->bbw, h = s->bbh, row = w * 4, wr;
        BITMAPFILEHEADER fh = {0x4d42, (DWORD)(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + row * h), 0, 0,
                               sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER)};
        BITMAPINFOHEADER ih = {sizeof ih, (LONG)w, -(LONG)h, 1, 32, BI_RGB, row * h, 0, 0, 0, 0};
        WriteFile(f, &fh, sizeof fh, &wr, NULL);
        WriteFile(f, &ih, sizeof ih, &wr, NULL);
        for (DWORD y = 0; y < h; y++) WriteFile(f, (uint8_t *)lr.pBits + y * lr.Pitch, row, &wr, NULL);
        CloseHandle(f);
        d9log("shot %s", path);
    }
    IDirect3DSurface9_UnlockRect(s->back->d3dsurf);
}

static void shot_hook(DevState *s)
{
    static int state; static char dir[MAX_PATH]; static DWORD every, t0, next;
    if (state == 2 || !s->dev || !s->back || !s->back->d3dsurf) return;
    DWORD now = GetTickCount();
    if (state == 0) {
        DWORD n = GetEnvironmentVariableA("D9R_SHOTDIR", dir, sizeof dir);
        if (!n || n >= sizeof dir) { state = 2; return; }
        char e[16] = "";
        GetEnvironmentVariableA("D9R_SHOTEVERY", e, sizeof e);
        every = atoi(e) > 0 ? (DWORD)atoi(e) * 1000 : 10000;
        t0 = now; next = every; state = 1;
    }
    if (now - t0 < next) return;
    unsigned sec = (now - t0) / 1000;
    next += every;
    char path[MAX_PATH + 32];
    snprintf(path, sizeof path, "%s\\shot%03u.bmp", dir, sec);
    write_shot(s, path);
}

/* test hook: D9R_CTL=<windows path of a command file>. The file is read and deleted every 100 ms; each line is
 *   move X Y | rel DX DY | click X Y | rclick X Y | drag X0 Y0 X1 Y1 | key DIK | wait MS | probe | shot PATH(.bmp)
 * (probe logs every copy and blit of the next frame)
 * Input goes in through the DirectInput hook in input.c. The game draws its own cursor from mouse deltas and
 * keeps only part of them, so "move" steers by where the cursor's save-under is taken (its top-left corner). */
int input_hook_install(void);
void input_move(LONG dx, LONG dy);
void input_button(int i, int down);
void input_key(int dik, int down);
void input_set_pos(LONG x, LONG y);
int input_busy(void);
int sdlin_nudge_cursor(LONG dx, LONG dy);
void sdlin_synthetic(DWORD ms);
extern volatile LONG g_cursor_x, g_cursor_y;
extern volatile DWORD g_cursor_frame;
void (*g_ctl_shot)(const char *path);           /* set by dx7pass.c: shots from DX7's render target */
void ctl_hook(DevState *s)
{
    static int state; static char path[MAX_PATH]; static char q[8192]; static size_t qlen, qpos;
    static DWORD resume, last_poll;
    if (state == 2) return;
    if (state == 0) {
        DWORD n = GetEnvironmentVariableA("D9R_CTL", path, sizeof path);
        if (!n || n >= sizeof path) { state = 2; return; }
        state = 1;
        input_hook_install();
    }
    DWORD now = GetTickCount();
    if ((LONG)(now - resume) < 0 || input_busy()) return;
    if (qpos >= qlen) {                                   /* queue empty: look for a new command file */
        if (now - last_poll < 100) return;
        last_poll = now;
        HANDLE f = CreateFileA(path, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (f == INVALID_HANDLE_VALUE) return;
        DWORD rd = 0;
        ReadFile(f, q + 1024, sizeof q - 1025, &rd, NULL);   /* headroom in front for follow-up commands */
        CloseHandle(f);
        DeleteFileA(path);
        qpos = 1024; qlen = qpos + rd; q[qlen] = 0;
        d9log("ctl: %lu bytes of commands", rd);
    }
    while (qpos < qlen) {
        char line[512]; size_t i = 0;
        while (qpos < qlen && q[qpos] != '\n' && i < sizeof line - 1) line[i++] = q[qpos++];
        while (qpos < qlen && q[qpos] != '\n') qpos++;
        if (qpos < qlen) qpos++;
        while (i && (line[i - 1] == '\r' || line[i - 1] == ' ')) i--;
        line[i] = 0;
        if (!line[0] || line[0] == '#') continue;
        char cmd[16] = "", arg[MAX_PATH] = ""; int a = 0, b = 0;
        sscanf(line, "%15s %i %i", cmd, &a, &b);
        if (cmd[0] != '_') d9log("ctl: %s", line);
        char follow[64] = "";                     /* commands to run next, on later frames */
        if (!strcmp(cmd, "move") || !strcmp(cmd, "__goto")) {
            /* steer by where the cursor is drawn (its save-under), until within 2 px or 6 s */
            static DWORD t_start, last_frame;
            if (cmd[0] == 'm') { t_start = now; last_frame = g_cursor_frame; snprintf(follow, sizeof follow, "__goto %d %d\n", a, b); }
            else if (g_cursor_x >= 0 && g_cursor_frame != last_frame) {
                last_frame = g_cursor_frame;
                LONG ex = a - g_cursor_x, ey = b - g_cursor_y;
                if ((ex > 2 || ex < -2 || ey > 2 || ey < -2) && now - t_start < 6000) {
                    /* half the error per step, at most 64 px: the game scales large deltas, and one big jump
                     * overshot into a screen edge and scrolled the camera before the cursor settled */
                    LONG sx = ex / 2, sy = ey / 2;
                    if (!sx) sx = ex;
                    if (!sy) sy = ey;
                    if (sx > 64) sx = 64; else if (sx < -64) sx = -64;
                    if (sy > 64) sy = 64; else if (sy < -64) sy = -64;
                    if (!sdlin_nudge_cursor(ex, ey)) input_move(sx, sy);   /* SDL input: the whole error at once */
                    snprintf(follow, sizeof follow, "__goto %d %d\n", a, b);
                } else d9log("ctl: cursor at %ld,%ld (wanted %d,%d)", g_cursor_x, g_cursor_y, a, b);
            } else if (now - t_start < 6000) snprintf(follow, sizeof follow, "__goto %d %d\n", a, b);
            else d9log("ctl: no cursor position seen");
            resume = now + 30;
        }
        else if (!strcmp(cmd, "rel")) { if (!sdlin_nudge_cursor(a, b)) input_move(a, b); resume = now + 80; }
        else if (!strcmp(cmd, "click") || !strcmp(cmd, "rclick")) {
            snprintf(follow, sizeof follow, "move %d %d\n__down %d\n__up %d\n", a, b, cmd[0] == 'r', cmd[0] == 'r');
        }
        else if (!strcmp(cmd, "__down") || !strcmp(cmd, "__up")) {
            /* DirectInput for the menus, window messages as well (at the cursor's save-under corner) */
            int down = cmd[2] == 'd';
            input_button(a, down);
            sdlin_synthetic(400);
            LPARAM lp = MAKELPARAM(g_cursor_x < 0 ? 0 : g_cursor_x, g_cursor_y < 0 ? 0 : g_cursor_y);
            WPARAM wp = down ? (a ? MK_RBUTTON : MK_LBUTTON) : 0;
            PostMessageA(s->hwnd, WM_MOUSEMOVE, wp, lp);
            PostMessageA(s->hwnd, a ? (down ? WM_RBUTTONDOWN : WM_RBUTTONUP) : (down ? WM_LBUTTONDOWN : WM_LBUTTONUP), wp, lp);
            resume = now + 150;
        }
        else if (!strcmp(cmd, "key")) { input_key(a, 1); snprintf(follow, sizeof follow, "__kup %d\n", a); resume = now + 150; }
        else if (!strcmp(cmd, "__kup")) { input_key(a, 0); resume = now + 150; }
        else if (!strcmp(cmd, "msaa")) { g_msaa_want = (int)a; continue; }   /* test: switch MSAA without the menu */
        else if (!strncmp(cmd, "w3", 2) && cmd[2] == '_') { water3_ctl(cmd + 3, (int)a); continue; }
        else if (!strcmp(cmd, "water")) { g_opt_water = (int)a; d9log("ctl: water %d", g_opt_water); continue; }   /* test: water mode, not saved */
        else if (!strcmp(cmd, "scale")) { g_opt_scale = (int)a; d9log("ctl: scale %d", g_opt_scale); continue; }   /* test: render scale percent, not saved */
        else if (!strcmp(cmd, "textblend")) { extern int g_textblend; g_textblend = (int)a; d9log("ctl: textblend %d", g_textblend); continue; }   /* test: GDI text blend on/off */
        else if (!strcmp(cmd, "ui")) { extern int uiopts_apply(void); uiopts_apply(); continue; }
        else if (!strcmp(cmd, "char")) { PostMessageA(s->hwnd, WM_CHAR, (WPARAM)a, 1); resume = now + 60; }   /* text fields */
        else if (!strcmp(cmd, "wait")) resume = now + (DWORD)a;
        else if (!strcmp(cmd, "fpu")) {               /* the game thread's x87 control word (precision bits 8-9: 0 = 24-bit, 2 = 53, 3 = 64) */
            unsigned short cw; __asm__ volatile ("fnstcw %0" : "=m"(cw));
            d9log("ctl: fpu control word %04x (precision %s, rounding %d)", cw,
                  ((cw >> 8) & 3) == 0 ? "24-bit" : ((cw >> 8) & 3) == 2 ? "53-bit" : ((cw >> 8) & 3) == 3 ? "64-bit" : "?", (cw >> 10) & 3);
            continue;
        }
        else if (!strcmp(cmd, "probe")) { extern int g_probe; g_probe = 1; snprintf(follow, sizeof follow, "__probe_off\n"); resume = now + 1; }
        else if (!strcmp(cmd, "__probe_off")) { extern int g_probe; g_probe = 0; continue; }
        else if (!strcmp(cmd, "drag")) {             /* drag X0 Y0 X1 Y1: box select */
            int c = 0, d = 0;
            sscanf(line, "%15s %i %i %i %i", cmd, &a, &b, &c, &d);
            snprintf(follow, sizeof follow, "move %d %d\n__down 0\nmove %d %d\n__up 0\n", a, b, c, d);
        }
        else if (!strcmp(cmd, "shot") && sscanf(line, "%15s %259[^\n]", cmd, arg) == 2) {
            if (g_ctl_shot) g_ctl_shot(arg);
            else if (s->dev && s->back && s->back->d3dsurf) write_shot(s, arg);
            continue;
        }
        else { d9log("ctl: unknown command"); continue; }
        size_t fl = strlen(follow);
        if (fl && qpos >= fl) { qpos -= fl; memcpy(q + qpos, follow, fl); }
        return;

    }
}

long TC SLOT(ras, 66)(void *self, unsigned long id)                      /* ShowScene */
{
    movie_test_hook(id);
    GEScreenRecord *rc = rec(R, id);
    DevState *s = dst(R, id);
    rc->frames++;
    prof_frame();
    static unsigned total;
    total++;
    /* statistics as DX7 0x1000ca0b: every 12 frames, then the counters (frames included) restart */
    if (rc->frames == 12) {
        const float k = 1.0f / 12.0f;
        unsigned long now = E.TMGetTime();
        float ms = (float)(now - rc->stats_time);
        rc->poly_area_per_frame = rc->poly_area_accum * k;
        rc->polys_per_frame = rc->drawn_polys * k;
        rc->scene_polys_per_frame = rc->scene_polys * k;
        rc->tex_changes_per_frame = rc->tex_changes * k;
        if (ms <= 0.0f) {
            rc->poly_area_per_sec = rc->polys_per_sec = rc->fps = rc->scene_polys_per_sec = 0;
        } else {
            rc->poly_area_per_sec = rc->poly_area_accum * 1000.0f / ms;
            rc->polys_per_sec = rc->drawn_polys * 1000.0f / ms;
            rc->fps = rc->frames * 1000.0f / ms;
            rc->scene_polys_per_sec = rc->scene_polys * 1000.0f / ms;
        }
        rc->stats_time = now;
        rc->poly_area_accum = 0;
        rc->drawn_polys = rc->frames = rc->scene_polys = rc->tex_changes = 0;
        static unsigned logged;
        if (logged < 20 || total % 1200 < 12) {
            logged++;
            d9log("frame %u: %.1f fps", total, rc->fps);
        }
    }
    if (!s->dev) return GE_LOST;
    if (s->in_scene) wrec_flush(s);
    if (s->in_scene) { IDirect3DDevice9_EndScene(s->dev); s->in_scene = 0; }
    wrec_frame();
    shot_hook(s);
    ctl_hook(s);
    LONGLONG t0 = prof_now();
    { extern void uiopts_frame(void); uiopts_frame(); }
    EnterCriticalSection(&R->cs);
    ms_read(s);
    opt_cap_wait();
    gamma_pre_present(s);
    HRESULT hr = IDirect3DDevice9_Present(s->dev, NULL, NULL, NULL, NULL);
    gamma_post_present(s);
    ms_frame(s);
    opt_frame(s);
    s->frame_open = 0;
    s->last_present = GetTickCount();
    LeaveCriticalSection(&R->cs);
    prof_add(P_PRESENT, t0, 0);
    if (hr == D3DERR_DEVICELOST) {
        static int n;
        if (n++ < 5) d9log("Present: device lost");
        return try_reset(R, id) ? GE_OK : GE_LOST;
    }
    /* DX7 Flip (0x1000fa5e) reads rec+0x33e on every frame (NOVSYNC when it is clear). The engine sets it after
       ActivateScreen and the intro forces it on, so a change is applied here: the next frame uses it. */
    if (SUCCEEDED(hr) && (rc->wait_vsync != 0) != s->vsync_cur) {
        d9log("vsync %s: resetting the device for the new present interval", rc->wait_vsync ? "on" : "off");
        if (!do_reset(R, id)) return GE_LOST;
    }
    return GE_OK;
}

/* ---------------------------------------------------------------- the front surface
 * The game's cursor thread (EE-AOC.exe 0x51b66d, every 25 ms while enabled by message 0x404: at start-up and
 * during loads, when the main loop isn't presenting) restores, saves and draws its cursor directly on the
 * DX7 primary. The swap chain is D3DSWAPEFFECT_COPY, so until the next BeginScene the back buffer still holds
 * what is on screen: those copies go to the back buffer and a keyed draw is presented, as the DX7 primary
 * write would show at once. While a frame is open, or the main loop presented in the last 50 ms, the copy is
 * dropped: its frames draw their own cursor, and an extra vsync'd Present would stall it. */
DevState *ras_front_begin(Surf *front)
{
    for (int i = 0; i < MAX_SCREENS; i++) {
        DevState *s = &g_ras.st[i];
        if (!s->dev || !s->back || !s->front || (s->front != front && s->front->screen != front->screen)) continue;
        static unsigned done, open, running;
        EnterCriticalSection(&g_ras.cs);
        if (!s->back->d3dsurf) {                   /* reset released it, or the new one could not be fetched */
            static int n;
            if (!n++) d9log("front: back buffer surface is gone; cursor copy skipped");
            LeaveCriticalSection(&g_ras.cs);
            return NULL;
        }
        int why = s->frame_open || s->back->textlocked ? 1 : GetTickCount() - s->last_present < 50 ? 2 : 0;
        unsigned *c = why == 1 ? &open : why == 2 ? &running : &done;
        if (++*c == 1 || *c % 500 == 0)
            d9log("front: %u copies done on the back buffer, %u skipped (frame open), %u skipped (main loop presenting)", done, open, running);
        if (!why) return s;
        LeaveCriticalSection(&g_ras.cs);
        return NULL;
    }
    return NULL;
}

void ras_front_end(DevState *s, int present)
{
    if (present) {
        if (s->in_scene) { IDirect3DDevice9_EndScene(s->dev); s->in_scene = 0; }
        ms_read(s);
        HRESULT hr = IDirect3DDevice9_Present(s->dev, NULL, NULL, NULL, NULL);
        static unsigned n;
        if (++n == 1 || n % 1000 == 0) d9log("front: cursor drawn on the front surface and presented (%u times), hr %08lx", n, hr);
    }
    LeaveCriticalSection(&g_ras.cs);
}

/* ---------------------------------------------------------------- textures */
static const DWORD TOP_MAP[4][3] = {           /* GE mode -> op, arg1, arg2 (D3DTA_*) */
    {D3DTOP_SELECTARG2, D3DTA_TEXTURE, D3DTA_DIFFUSE},
    {D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_DIFFUSE},
    {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_DIFFUSE},
    {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_CURRENT},
};

static Surf *tex_surface(void *tex)
{
    uint8_t *a = *(uint8_t **)((uint8_t *)tex + 0xc);
    if (!a) return NULL;
    uint8_t *b = *(uint8_t **)(a + 0x3c);
    if (!b) return NULL;
    return *(Surf **)(b + 0x38);
}

void TC SLOT(ras, 61)(void *self, uint8_t *tex, unsigned long id)        /* SetTexture */
{
    GEScreenRecord *rc = rec(R, id);
    DevState *s = dst(R, id);
    s->d7tex = NULL;
    if (tex != rc->current_texture || (tex && tex[0x6a])) {
        rc->unk_33c = tex != NULL;
        if (rc->current_texture) E.Tex_Dereference(rc->current_texture);
        rc->current_texture = tex;
        if (tex) { ((int32_t *)tex)[1]++; E.Tex_Promote(tex); }
        rc->tex_changes++;
    }
    if (!s->dev) return;
    if (!tex) {
        IDirect3DDevice9_SetTexture(s->dev, 0, NULL);
        s->tex_bound = NULL;
        d7_tss(s, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG2); d7_tss(s, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        d7_tss(s, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2); d7_tss(s, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        d7_tss(s, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        d7_apply_colorkey(s, 0);
        return;
    }
    Surf *surf = tex_surface(tex);
    IDirect3DTexture9 *t = surf ? surf_texture(surf, s->dev) : NULL;
    if ((void *)t != s->tex_bound) { IDirect3DDevice9_SetTexture(s->dev, 0, (IDirect3DBaseTexture9 *)t); s->tex_bound = t; }
    uint32_t *f = (uint32_t *)tex;
    uint32_t cm = f[0x10 / 4] & 3, am = f[0x14 / 4] & 3;
    d7_tss(s, 0, D3DTSS_COLOROP, TOP_MAP[cm][0]);
    d7_tss(s, 0, D3DTSS_COLORARG1, TOP_MAP[cm][1]);
    d7_tss(s, 0, D3DTSS_COLORARG2, TOP_MAP[cm][2]);
    d7_tss(s, 0, D3DTSS_ALPHAOP, TOP_MAP[am][0]);
    d7_tss(s, 0, D3DTSS_ALPHAARG1, TOP_MAP[am][1]);
    d7_tss(s, 0, D3DTSS_ALPHAARG2, TOP_MAP[am][2]);
    static const DWORD addr[3] = {3, 2, 1};       /* GE clamp/mirror/wrap -> D3D7 address values */
    uint32_t ad = f[0x18 / 4];
    d7_tss(s, 0, 12, addr[ad < 3 ? ad : 2]);
    uint32_t mn = f[0x1c / 4], mg = f[0x20 / 4], mp = f[0x24 / 4];
    d7_tss(s, 0, 17, mn < 3 ? mn + 1 : 2);
    d7_tss(s, 0, 16, mg < 3 ? mg + 1 : 2);
    d7_tss(s, 0, 18, mp < 3 ? mp + 1 : 1);
    d7_tss(s, 0, 19, f[0x28 / 4]);
    d7_tss(s, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d7_tss(s, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    Surf *top = surf ? (surf->parent ? surf->parent : surf) : NULL;
    if (top && top->has_ck) {                     /* the bound keyed texture, for ck_probe's log */
        int lv = 1; for (Surf *l = top->attached; l && l->parent == top; l = l->attached) lv++;
        g_ckinfo[0] = top->desc.fmt; g_ckinfo[1] = top->desc.width; g_ckinfo[2] = top->desc.height; g_ckinfo[3] = lv;
        g_ckinfo[4] = mn; g_ckinfo[5] = mg; g_ckinfo[6] = mp; g_ckinfo[7] = cm << 4 | am; g_ckinfo[8] = top->ckpacked;
    }
    d7_apply_colorkey(s, top && top->has_ck);
    tex[0x6a] = 0;                                /* DX7 0x1000bf2d: the texture's states are applied */
}

long TC SLOT(ras, 72)(void *self, void *t) { (void)self; (void)t; return GE_OK; }
long TC SLOT(ras, 73)(void *self, void *t) { (void)self; (void)t; return GE_OK; }
long TC SLOT(ras, 76)(void *self, void *t) { (void)self; (void)t; return GE_OK; }
void TC SLOT(ras, 74)(void *self, void *t) { (void)self; (void)t; }

/* ---------------------------------------------------------------- render state setters */
static const DWORD CMP[8] = {1, 2, 4, 3, 6, 7, 5, 8};
#define CMPV(v) CMP[(v) & 7]

void TC SLOT(ras, 37)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetAlphaTesting(self, v, id); d7_rs(dst(R, id), 15, v != 0); }
/* DX7 0x1000b2d9 returns early when the value equals the record's alpha_testing field (0x2e8) rather
 * than alpha_compare: at activation SetAlphaTesting(0) then SetAlphaTestingCompareState(0) leaves
 * ALPHAFUNC at its default (ALWAYS) and the record's compare field at 0xfffffff0. The engine itself
 * only ever passes 6 (GREATER), so this matters only there. Kept as DX7 had it. */
void TC SLOT(ras, 38)(void *self, unsigned long v, unsigned long id)
{
    if (v == rec(R, id)->alpha_testing) return;
    E.Ras_SetAlphaTestingCompareState(self, v, id); d7_rs(dst(R, id), 25, CMPV(v));
}
/* DX7 0x1000b367: value * 255, truncated (__ftol), not rounded: the engine passes 0.9, 0.5, 0.03 */
void TC SLOT(ras, 39)(void *self, float v, unsigned long id)
{ E.Ras_SetAlphaTestingRefValue(self, v, id); d7_rs(dst(R, id), 24, (DWORD)(long)(v * 255.0f)); }
void TC SLOT(ras, 42)(void *self, unsigned long v, unsigned long id)        /* SetAntiAliasing */
{
    static unsigned long last = ~0ul;
    if (v != last) { d9log("SetAntiAliasing(%lu, id %lu): DX7 sets ANTIALIAS %s; not mapped", v, id, v == 1 ? "SORTINDEPENDENT" : "NONE"); last = v; }
    E.Ras_SetAntiAliasing(self, v, id);
}
void TC SLOT(ras, 43)(void *self, unsigned long src, unsigned long dstf, unsigned long id)
{
    E.Ras_SetBlending(self, src, dstf, id);
    static const DWORD B[13] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13};
    DevState *s = dst(R, id);
    d7_rs(s, 27, !(src == 1 && dstf == 0));
    d7_rs(s, 19, B[src < 13 ? src : 1]);
    d7_rs(s, 20, B[dstf < 13 ? dstf : 0]);
}
void TC SLOT(ras, 44)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetColorKeying(self, v, id); d7_rs(dst(R, id), 41, v == 1); }
void TC SLOT(ras, 45)(void *self, unsigned long v)
{
    E.Ras_SetCulling(self, v);
    for (int i = 0; i < MAX_SCREENS; i++)
        if (R->st[i].dev) d7_rs(&R->st[i], 22, v == 1 ? 2 : v == 2 ? 3 : 1);
}
void TC SLOT(ras, 47)(void *self, unsigned char v, unsigned long id) { E.Ras_SetDisplayNoTextureMode(self, v, id); }
void TC SLOT(ras, 48)(void *self, unsigned char v, unsigned long id) { E.Ras_SetDisplayOverdrawMode(self, v, id); }
void TC SLOT(ras, 49)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetDithering(self, v, id); d7_rs(dst(R, id), 26, v == 1); }
void TC SLOT(ras, 50)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetDrawStyle(self, v, id); d7_rs(dst(R, id), 8, v == 1 ? 2 : v == 2 ? 1 : 3); }
void TC SLOT(ras, 51)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetFog(self, v, id); d7_rs(dst(R, id), 28, v == 1); }
/* DX7 0x1000ba27: each component fmul 255.0f then __ftol (truncates), packed ((r | 0xffffff00) << 8 | g) << 8 | b
   with no clamp or mask, as DX7 does */
static uint32_t ftol255(float f) { return (uint32_t)(int32_t)(f * 255.0f); }
void TC SLOT(ras, 52)(void *self, const GEColor *c, unsigned long id)   /* SetFogColor: FOGCOLOR */
{
    d7_rs(dst(R, id), 34, ((ftol255(c->r) | 0xffffff00u) << 8 | ftol255(c->g)) << 8 | ftol255(c->b));
    E.Ras_SetFogColor(self, c, id);
}
void TC SLOT(ras, 53)(void *self, float a, float b, unsigned long id)   /* SetFogRange: FOGSTART/FOGEND */
{
    DevState *s = dst(R, id);
    d7_rs(s, 36, *(DWORD *)&a);
    d7_rs(s, 37, *(DWORD *)&b);
    E.Ras_SetFogRange(self, a, b, id);
}
void TC SLOT(ras, 54)(void *self, unsigned long v, unsigned long id) { E.Ras_SetFogType(self, v, id); }
void TC SLOT(ras, 55)(void *self, float v, unsigned long id) { E.Ras_SetFogValue(self, v, id); }
void TC SLOT(ras, 56)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetLighting(self, v, id); d7_rs(dst(R, id), 137, v == 1); }
void TC SLOT(ras, 58)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetShading(self, v, id); d7_rs(dst(R, id), 9, v == 1 ? 2 : 1); }
/* SetShadingColorSource (0x1000bd6a): 0 = lit colour from the material, otherwise from the vertex
   colour (with a white material) */
void TC SLOT(ras, 59)(void *self, unsigned long v, unsigned long id)
{
    DevState *s = dst(R, id);
    if (s->dev) {
        if (v) {
            D3DMATERIAL9 m; memset(&m, 0, sizeof m);
            m.Diffuse = m.Ambient = (D3DCOLORVALUE){1, 1, 1, 1};
            IDirect3DDevice9_SetMaterial(s->dev, &m);
        }
        d7_rs(s, 141, v != 0);                    /* COLORVERTEX */
        d7_rs(s, 147, v ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);   /* AMBIENTMATERIALSOURCE */
        d7_rs(s, 145, v ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);   /* DIFFUSEMATERIALSOURCE */
    }
    E.Ras_SetShadingColorSource(self, v, id);
}
void TC SLOT(ras, 60)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetSpecular(self, v, id); d7_rs(dst(R, id), 29, v == 1); }
void TC SLOT(ras, 63)(void *self, unsigned char v, unsigned long id) { E.Ras_SetWaitForVSync(self, v, id); }
void TC SLOT(ras, 64)(void *self, unsigned long v, unsigned long id)
{
    E.Ras_SetZBuffer(self, v, id);
    DevState *s = dst(R, id);
    d7_rs(s, 7, (v & 3) != 0 && s->zbuf);
    d7_rs(s, 14, (v & 1) != 0);
}
void TC SLOT(ras, 65)(void *self, unsigned long v, unsigned long id)
{ E.Ras_SetZCompare(self, v, id); d7_rs(dst(R, id), 23, CMPV(v)); }

/* ---------------------------------------------------------------- queries */
/* CanDoCurrentState (DX7 0x1000a71c): binds the texture through SetTexture (a side effect the engine
 * sees: current texture, texture-change count), then asks the device whether it can draw in one pass */
unsigned char TC SLOT(ras, 5)(void *self, void *t, unsigned long id)
{
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, t, id);
    DevState *s = dst(R, id);
    DWORD passes = 0;
    HRESULT hr = s->dev ? IDirect3DDevice9_ValidateDevice(s->dev, &passes) : E_FAIL;
    static int n;
    if (n < 3) { n++; d9log("CanDoCurrentState(%p) -> %08lx, %lu pass(es)", t, hr, passes); }
    return SUCCEEDED(hr);
}
unsigned long TC SLOT(ras, 31)(void *self, unsigned long id, unsigned long cap) { (void)self; (void)id; (void)cap; return 0; }
unsigned char TC SLOT(ras, 32)(void *self, unsigned long id) { (void)self; (void)id; return 1; }
unsigned char TC SLOT(ras, 33)(void *self, unsigned long id) { (void)self; (void)id; return 0; }
/* DX7 0x1000adb4 asks the screen's DirectDraw object (GetAvailableVidMem, DDSCAPS_VIDEOMEMORY); on Wine that is the
   adapter's video memory clamped to 32 bits, and the free figure is its texture memory left. The nearest before any
   device exists is DXGI's dedicated memory for the same adapter (matched by vendor and device id). The engine reads
   only the total, once, to leave out video modes whose 3 buffers would not fit (EE-AOC.exe 0x548631). */
static unsigned long adapter_vram(Screen *sc)
{
    static unsigned long cache[8]; static uint8_t done[8];
    UINT ai = sc ? sc->adapter : 0, slot = ai < 8 ? ai : 7;
    if (done[slot]) return cache[slot];
    done[slot] = 1;
    D3DADAPTER_IDENTIFIER9 id9 = {0};
    if (g_ras.d3d) IDirect3D9_GetAdapterIdentifier(g_ras.d3d, ai, 0, &id9);
    HMODULE m = LoadLibraryA("dxgi.dll");
    HRESULT (WINAPI *create)(REFIID, void **) = m ? (HRESULT (WINAPI *)(REFIID, void **))(void *)GetProcAddress(m, "CreateDXGIFactory1") : NULL;
    IDXGIFactory1 *f = NULL;
    if (create && SUCCEEDED(create(&IID_IDXGIFactory1, (void **)&f))) {
        IDXGIAdapter1 *a;
        unsigned long first = 0, match = 0;
        for (UINT i = 0; !match && IDXGIFactory1_EnumAdapters1(f, i, &a) == S_OK; i++) {
            DXGI_ADAPTER_DESC1 d;
            if (SUCCEEDED(IDXGIAdapter1_GetDesc1(a, &d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                unsigned long long b = d.DedicatedVideoMemory ? d.DedicatedVideoMemory : d.SharedSystemMemory;
                unsigned long v = b > 0xffffffffull ? 0xffffffffu : (unsigned long)b;
                if (!first) first = v;
                if (d.VendorId == id9.VendorId && d.DeviceId == id9.DeviceId) match = v;
            }
            IDXGIAdapter1_Release(a);
        }
        IDXGIFactory1_Release(f);
        cache[slot] = match ? match : first;
    }
    if (!cache[slot]) cache[slot] = 256u << 20;
    d9log("video memory for adapter %u (%04lx:%04lx): %lu MB%s", ai, id9.VendorId, id9.DeviceId, cache[slot] >> 20,
          f ? "" : " (DXGI unavailable, a fixed figure)");
    return cache[slot];
}
long TC SLOT(ras, 81)(void *self, unsigned long id, unsigned long *a, unsigned long *b)
{
    GEScreenRecord *rc = id < (unsigned long)(R->base.screens.last - R->base.screens.first) ? rec(R, id) : NULL;
    unsigned long total = adapter_vram(rc ? rc->screen : NULL), avail = total;
    DevState *s = dst(R, id);
    if (s->dev) { UINT t = IDirect3DDevice9_GetAvailableTextureMem(s->dev); if (t && t < total) avail = t; }
    if (!total) return GE_LOST;                        /* DX7: 0xd when the total is 0 */
    *a = total;
    *b = avail;
    return GE_OK;
}
/* DX7 0x1000ac85 / 0x1000ad84: through slot 81 */
long TC SLOT(ras, 29)(void *self, unsigned long id, unsigned long *o)
{
    unsigned long t = 0, f = 0;
    long rv = ((long (TC *)(void *, unsigned long, unsigned long *, unsigned long *))VT(self)[81])(self, id, &t, &f);
    if (rv == GE_OK) *o = f;
    return rv;
}
long TC SLOT(ras, 30)(void *self, unsigned long id, unsigned long *o)
{
    unsigned long t = 0, f = 0;
    long rv = ((long (TC *)(void *, unsigned long, unsigned long *, unsigned long *))VT(self)[81])(self, id, &t, &f);
    if (rv == GE_OK) *o = t;
    return rv;
}

/* ---------------------------------------------------------------- objects */
extern void *va_new(unsigned long type, unsigned long n);
extern void *pa_new(unsigned long n);
void *TC SLOT(ras, 10)(void *self, unsigned long n) { (void)self; return pa_new(n); }
void *TC SLOT(ras, 11)(void *self, unsigned long type, unsigned long n) { (void)self; return va_new(type, n); }

/* ---------------------------------------------------------------- drawing */
static void draw_tris(DevState *s, const uint16_t *idx, UINT nidx, const Vtx *v, UINT nv)
{
    if (!s->in_scene) {                           /* drawing outside Begin/EndScene: open one */
        if (SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    }
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    if (wdefer(s, D3DPT_TRIANGLELIST, v, nv, idx, nidx / 3)) return;   /* Source water: an on-top overlay, after the water */
    ck_probe(s, "polygons");
    ms_gpu(s);
    IDirect3DDevice9_DrawIndexedPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, 0, nv, nidx / 3, idx, D3DFMT_INDEX16, v, sizeof(Vtx));
}

extern int g_probe;
void surf_dump(Surf *s, const char *path);
/* debug (ctl "probe"): what each bitmap quad samples, and a dump of each texture page it uses */
static void probe_bitmap(DevState *s, uint8_t *tex, const Vtx *v, float scale)
{
    static void *dumped[32]; static int ndumped;
    Surf *sf = tex_surface(tex);
    Surf *top = sf ? (sf->parent ? sf->parent : sf) : NULL;
    d9log("probe: bitmap tex %p surf %p %ux%u fmt %u ck %d gpu %d scale %.4f off %.4f,%.4f | xy %.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f | uv %.4f,%.4f %.4f,%.4f %.4f,%.4f %.4f,%.4f | col %08lx",
          (void *)tex, (void *)top, top ? top->desc.width : 0, top ? top->desc.height : 0, top ? top->desc.fmt : 0,
          top ? top->has_ck : 0, top ? top->gpu_valid : 0, scale, *(float *)(tex + 0x2c), *(float *)(tex + 0x30),
          v[0].x, v[0].y, v[1].x, v[1].y, v[2].x, v[2].y, v[3].x, v[3].y,
          v[0].u, v[0].v, v[1].u, v[1].v, v[2].u, v[2].v, v[3].u, v[3].v, (unsigned long)v[0].color);
    {
        DWORD ab = 0, at = 0, af = 0, ar = 0, sb = 0, db = 0, aop = 0, aa1 = 0, aa2 = 0, cop = 0;
        IDirect3DDevice9 *d = s->dev;
        IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHABLENDENABLE, &ab); IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHATESTENABLE, &at);
        IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHAFUNC, &af); IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHAREF, &ar);
        IDirect3DDevice9_GetRenderState(d, D3DRS_SRCBLEND, &sb); IDirect3DDevice9_GetRenderState(d, D3DRS_DESTBLEND, &db);
        IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_COLOROP, &cop); IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAOP, &aop);
        IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAARG1, &aa1); IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAARG2, &aa2);
        d9log("probe:   states blend %lu (%lu,%lu) atest %lu func %lu ref %lu | colorop %lu alphaop %lu args %lu,%lu | d7 rs27 %lu rs15 %lu rs41 %lu | tex modes %lu/%lu",
              ab, sb, db, at, af, ar, cop, aop, aa1, aa2, s->rs[27], s->rs[15], s->rs[41],
              (unsigned long)(((uint32_t *)tex)[4] & 3), (unsigned long)(((uint32_t *)tex)[5] & 3));
    }
    if (!top || ndumped >= 32) return;
    for (int i = 0; i < ndumped; i++) if (dumped[i] == top) return;
    char dir[MAX_PATH], path[MAX_PATH + 32];
    DWORD n = GetEnvironmentVariableA("D9R_CTL", dir, sizeof dir);
    if (!n || n >= sizeof dir) return;
    char *sl = strrchr(dir, '\\'); if (sl) *sl = 0;
    snprintf(path, sizeof path, "%s\\tex-%p.bmp", dir, (void *)top);
    surf_dump(top, path);
    dumped[ndumped++] = top;
    d9log("probe: dumped %s", path);
}

long TC SLOT(ras, 21)(void *self, uint8_t *bmp, unsigned long id)        /* Draw(GEBitmap*) */
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    EnterCriticalSection(&R->cs);
    set2d(R, id);
    uint8_t *tex = (*(uint8_t ***)(bmp + 0x14))[id];
    long rv = GE_OK;
    if (!tex) { rv = GE_NOTEX; goto out; }
    VArray *va = *(VArray **)(bmp + 0x10);
    float scale = *(float *)(tex + 0x4c);
    if (scale != 1.0f) {
        float ou = *(float *)(tex + 0x2c), ov = *(float *)(tex + 0x30);
        GETexCoord tc[4];
        for (int i = 0; i < 4; i++) ((void (TC *)(void *, GETexCoord *, unsigned long))VT(va)[7])(va, &tc[i], i);
        for (int i = 0; i < 4; i++) { tc[i].u = tc[i].u * scale + ou; tc[i].v = tc[i].v * scale + ov; }
        for (int i = 0; i < 4; i++) ((void (TC *)(void *, GETexCoord *, unsigned long))VT(va)[13])(va, &tc[i], i);
    }
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, tex, id);
    static const uint16_t q[6] = {0, 1, 2, 2, 1, 3};
    Vtx v[4];
    if (va->color) memcpy(v, va->data, sizeof v);
    else for (int i = 0; i < 4; i++) {
        const float *p = (const float *)(va->data + i * 32);
        v[i] = (Vtx){p[0], p[1], p[2], p[3], p[4], p[5], 0xffffffff, p[6], p[7]};
    }
    if (g_probe) probe_bitmap(s, tex, v, scale);
    draw_tris(s, q, 6, v, 4);
out:
    LeaveCriticalSection(&R->cs);
    return rv;
}

/* Draw(GEPolygonArray&, npolys, GEVertexArray&, nverts, GETexture*, id, bool) */
long TC SLOT(ras, 13)(void *self, PArray *pa, unsigned long np, VArray *va, unsigned long nv, void *tex,
                      unsigned long id, unsigned char flag)
{
    (void)flag;
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    EnterCriticalSection(&R->cs);
    set3d(R, id);
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_WORLD, &IDENT);
    d7_rs(s, 136, TRUE);
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, tex, id);
    if (!np || !nv) {                              /* DX7 0x10003cca has no early-out: the states above are set, nothing is drawn */
        rec(R, id)->scene_polys += np;
        LeaveCriticalSection(&R->cs);
        return GE_OK;
    }
    Vtx *v = (Vtx *)va->data, *tmp = NULL;
    if (!va->color) {
        tmp = malloc(nv * sizeof(Vtx));
        for (unsigned long i = 0; i < nv; i++) {
            const float *p = (const float *)(va->data + i * 32);
            tmp[i] = (Vtx){p[0], p[1], p[2], p[3], p[4], p[5], 0xffffffff, p[6], p[7]};
        }
        v = tmp;
    }
    { extern int g_w3trace; if (g_w3trace == 2) { DWORD ab = 0; IDirect3DDevice9_GetRenderState(s->dev, D3DRS_ALPHABLENDENABLE, &ab);
        d9log("trace: polyarray %lu polys %lu verts tex %p blend %lu v0 %.1f %.1f %.1f col %08lx", np, nv, tex, ab, v[0].x, v[0].y, v[0].z, (unsigned long)v[0].color); } }
    if (g_opt_water >= 3 && nv <= 0xffff) wrec_draw(s, 1, v, nv, pa->idx, np);   /* battle smoke and the like: reflect it */
    if (!g_w3hide) draw_tris(s, pa->idx, np * 3, v, nv);
    free(tmp);
    rec(R, id)->scene_polys += np;
    LeaveCriticalSection(&R->cs);
    return GE_OK;
}

/* Draw(GERhombus*, id): an untextured 2D quad from the rhombus's 4-vertex array */
long TC SLOT(ras, 17)(void *self, uint8_t *rh, unsigned long id)
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    EnterCriticalSection(&R->cs);
    set2d(R, id);
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, NULL, id);
    VArray *va = *(VArray **)rh;
    Vtx v[4];
    if (va->color) memcpy(v, va->data, sizeof v);
    else for (int i = 0; i < 4; i++) {
        const float *p = (const float *)(va->data + i * 32);
        v[i] = (Vtx){p[0], p[1], p[2], p[3], p[4], p[5], 0xffffffff, p[6], p[7]};
    }
    static const uint16_t q[6] = {0, 1, 2, 2, 1, 3};
    draw_tris(s, q, 6, v, 4);
    LeaveCriticalSection(&R->cs);
    return GE_OK;
}

/* Draw(GELine* lines, n, id): GELine is 12 bytes {GEVertexArray* (2 vertices), GETexture** per screen, ?}.
 * The texture comes from the first line; x and y are nudged by 0.001 like DX7 did. */
long TC SLOT(ras, 20)(void *self, uint8_t *lines, unsigned long n, unsigned long id)
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    if (!n) return GE_OK;
    EnterCriticalSection(&R->cs);
    set2d(R, id);
    uint8_t *tex = (*(uint8_t ***)(lines + 4))[id];
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, tex, id);
    Vtx stackbuf[64], *v = n * 2 <= 64 ? stackbuf : malloc(n * 2 * sizeof(Vtx));
    for (unsigned long i = 0; i < n; i++) {
        VArray *va = *(VArray **)(lines + i * 12);
        if (tex) {
            float scale = *(float *)(tex + 0x4c);
            if (scale != 1.0f) {                 /* DX7 rescales the first vertex's uv only */
                GETexCoord tc;
                ((void (TC *)(void *, GETexCoord *, unsigned long))VT(va)[7])(va, &tc, 0);
                tc.u = tc.u * scale + *(float *)(tex + 0x2c);
                tc.v = tc.v * scale + *(float *)(tex + 0x30);
                ((void (TC *)(void *, GETexCoord *, unsigned long))VT(va)[13])(va, &tc, 0);
            }
        }
        for (int k = 0; k < 2; k++) {
            Vtx *o = &v[i * 2 + k];
            if (va->color) *o = ((Vtx *)va->data)[k];
            else {
                const float *p = (const float *)(va->data + k * 32);
                *o = (Vtx){p[0], p[1], p[2], p[3], p[4], p[5], 0xffffffff, p[6], p[7]};
            }
            o->x += 0.001f; o->y += 0.001f;
        }
    }
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    if (!wdefer(s, D3DPT_LINELIST, v, n * 2, NULL, n)) {
        ms_gpu(s);
        IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_LINELIST, n, v, sizeof(Vtx));
    }
    if (v != stackbuf) free(v);
    LeaveCriticalSection(&R->cs);
    return GE_OK;
}

/* ---------------------------------------------------------------- overlay draws onto the back buffer
 * Quads drawn on top of whatever the engine has set up: save the few states we touch, restore after. */
typedef struct {
    DWORD rs[14], tss[8], samp[5], fvf;
    IDirect3DBaseTexture9 *tex;
    D3DVIEWPORT9 vp; RECT sc;
} Saved;
static const D3DRENDERSTATETYPE SAVE_RS[14] = {
    D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_ALPHATESTENABLE, D3DRS_ALPHAFUNC, D3DRS_ALPHAREF,
    D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_CULLMODE, D3DRS_LIGHTING, D3DRS_FOGENABLE, D3DRS_FILLMODE,
    D3DRS_SCISSORTESTENABLE, D3DRS_CLIPPING};
static const struct { DWORD st; D3DTEXTURESTAGESTATETYPE t; } SAVE_TSS[8] = {
    {0, D3DTSS_COLOROP}, {0, D3DTSS_COLORARG1}, {0, D3DTSS_COLORARG2}, {0, D3DTSS_ALPHAOP},
    {0, D3DTSS_ALPHAARG1}, {0, D3DTSS_ALPHAARG2}, {1, D3DTSS_COLOROP}, {1, D3DTSS_ALPHAOP}};
static const D3DSAMPLERSTATETYPE SAVE_SAMP[5] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};

static void overlay_begin(DevState *s, Saved *sv, IDirect3DTexture9 *t, int blend, int alphatest, int linear)
{
    IDirect3DDevice9 *d = s->dev;
    for (int i = 0; i < 14; i++) IDirect3DDevice9_GetRenderState(d, SAVE_RS[i], &sv->rs[i]);
    for (int i = 0; i < 8; i++) IDirect3DDevice9_GetTextureStageState(d, SAVE_TSS[i].st, SAVE_TSS[i].t, &sv->tss[i]);
    for (int i = 0; i < 5; i++) IDirect3DDevice9_GetSamplerState(d, 0, SAVE_SAMP[i], &sv->samp[i]);
    IDirect3DDevice9_GetFVF(d, &sv->fvf);
    IDirect3DDevice9_GetTexture(d, 0, &sv->tex);
    IDirect3DDevice9_GetViewport(d, &sv->vp);
    IDirect3DDevice9_GetScissorRect(d, &sv->sc);

    IDirect3DDevice9_SetTexture(d, 0, (IDirect3DBaseTexture9 *)t);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    IDirect3DDevice9_SetTextureStageState(d, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice9_SetTextureStageState(d, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    DWORD f = linear ? D3DTEXF_LINEAR : D3DTEXF_POINT;
    IDirect3DDevice9_SetSamplerState(d, 0, D3DSAMP_MINFILTER, f);
    IDirect3DDevice9_SetSamplerState(d, 0, D3DSAMP_MAGFILTER, f);
    IDirect3DDevice9_SetSamplerState(d, 0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(d, 0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(d, 0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHABLENDENABLE, blend);
    IDirect3DDevice9_SetRenderState(d, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(d, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHATESTENABLE, alphatest);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHAFUNC, D3DCMP_GREATER);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHAREF, 0);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ZWRITEENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_FILLMODE, D3DFILL_SOLID);
    IDirect3DDevice9_SetRenderState(d, D3DRS_SCISSORTESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_CLIPPING, TRUE);
    unsigned rw = s->bbw, rh = s->bbh;
    rs_size(s, &rw, &rh);
    D3DVIEWPORT9 vp = {0, 0, rw, rh, 0, 1};
    IDirect3DDevice9_SetViewport(d, &vp);
}

static void overlay_end(DevState *s, Saved *sv)
{
    IDirect3DDevice9 *d = s->dev;
    for (int i = 0; i < 14; i++) IDirect3DDevice9_SetRenderState(d, SAVE_RS[i], sv->rs[i]);
    for (int i = 0; i < 8; i++) IDirect3DDevice9_SetTextureStageState(d, SAVE_TSS[i].st, SAVE_TSS[i].t, sv->tss[i]);
    for (int i = 0; i < 5; i++) IDirect3DDevice9_SetSamplerState(d, 0, SAVE_SAMP[i], sv->samp[i]);
    IDirect3DDevice9_SetFVF(d, sv->fvf);
    IDirect3DDevice9_SetTexture(d, 0, sv->tex);
    if (sv->tex) IDirect3DBaseTexture9_Release(sv->tex);
    IDirect3DDevice9_SetViewport(d, &sv->vp);
    IDirect3DDevice9_SetScissorRect(d, &sv->sc);
}

/* a pixel-exact quad: D3D9 samples texel centres at pixel centres when the quad is shifted by -0.5 */
static void overlay_quad(DevState *s, float x, float y, float w, float h, float u1, float v1)
{
    float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x0 + w, y1 = y0 + h;
    Vtx q[4] = {
        {x0, y0, 0, 0, 0, 0, 0xffffffff, 0, 0}, {x1, y0, 0, 0, 0, 0, 0xffffffff, u1, 0},
        {x0, y1, 0, 0, 0, 0, 0xffffffff, 0, v1}, {x1, y1, 0, 0, 0, 0, 0xffffffff, u1, v1},
    };
    static const uint16_t qi[6] = {0, 1, 2, 2, 1, 3};
    draw_tris(s, qi, 6, q, 4);
}

/* GDI scratch: a top-down 32-bit DIB the text is rasterised into, white on black */
static HDC g_tdc; static HBITMAP g_tdib; static HGDIOBJ g_told; static uint32_t *g_tbits; static int g_tw, g_th;

static int scratch(int w, int h)
{
    if (g_tdib && w <= g_tw && h <= g_th) return 1;
    int nw = w > g_tw ? w + 64 : g_tw, nh = h > g_th ? h + 16 : g_th;
    if (!g_tdc) g_tdc = CreateCompatibleDC(NULL);
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = nw; bi.bmiHeader.biHeight = -nh;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits;
    HBITMAP b = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!b) return 0;
    if (g_tdib) { SelectObject(g_tdc, g_told); DeleteObject(g_tdib); }
    g_told = SelectObject(g_tdc, b);
    g_tdib = b; g_tbits = bits; g_tw = nw; g_th = nh;
    return 1;
}

static int text_tex(DevState *s, int w, int h)
{
    if (s->txt_tex && (int)s->txt_w >= w && (int)s->txt_h >= h) return 1;
    uint32_t tw = s->txt_w ? s->txt_w : 512, th = s->txt_h ? s->txt_h : 64;
    while ((int)tw < w) tw *= 2;
    while ((int)th < h) th *= 2;
    if (s->txt_tex) IDirect3DTexture9_Release(s->txt_tex);
    s->txt_tex = NULL;
    if (FAILED(IDirect3DDevice9_CreateTexture(s->dev, tw, th, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                              &s->txt_tex, NULL))) { d9log("text texture %ux%u failed", tw, th); return 0; }
    s->txt_w = tw; s->txt_h = th;
    return 1;
}

static inline uint32_t over(uint32_t dst, uint32_t rgb, uint32_t a)   /* straight-alpha "src over dst" */
{
    if (!a) return dst;
    uint32_t da = dst >> 24;
    uint32_t oa = a + da * (255 - a) / 255;
    if (!oa) return 0;
    uint32_t out = oa << 24;
    for (int sh = 0; sh <= 16; sh += 8) {
        uint32_t sc = (rgb >> sh) & 255, dc = (dst >> sh) & 255;
        out |= ((sc * a + dc * da * (255 - a) / 255) / oa) << sh;
    }
    return out;
}

int g_textblend = -1;                             /* -1: read D9R_TEXTBLEND; ctl textblend 0|1 */
/* once: gdi_aa_pixel (textblend.c) against what Wine's GDI itself writes over a varied background */
static void text_selftest(HFONT f)
{
    enum { W = 200, H = 18 };
    if (!scratch(W, H)) return;
    HGDIOBJ of = SelectObject(g_tdc, f);
    SetBkMode(g_tdc, TRANSPARENT);
    SetTextAlign(g_tdc, TA_TOP | TA_LEFT);
    static const char str[] = "Wg Test 0123 ABC xyz &%";
    static uint8_t lv[W * H];
    for (int y = 0; y < H; y++) memset(g_tbits + y * g_tw, 0, W * 4);
    SetTextColor(g_tdc, RGB(255, 255, 255));
    ExtTextOutA(g_tdc, 2, 1, 0, NULL, str, sizeof str - 1, NULL);
    GdiFlush();
    int unknown = 0;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        uint32_t c = g_tbits[y * g_tw + x];
        int l = gdi_level((uint8_t)c);
        if (l < 0 || ((c >> 8) & 255) != (c & 255) || ((c >> 16) & 255) != (c & 255)) { unknown++; l = 0; }
        lv[y * W + x] = (uint8_t)l;
    }
    static const COLORREF cols[4] = {RGB(200, 60, 130), RGB(0, 0, 0), RGB(255, 200, 0), RGB(255, 255, 255)};
    int total = 0, bad = 0; char first[160] = "";
    for (int k = 0; k < 4; k++) {
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++)
            g_tbits[y * g_tw + x] = ((x * 37 + y * 11) & 255) << 16 | ((x * 5 + y * 53 + 100) & 255) << 8 | ((x * 91 + y * 7) & 255);
        SetTextColor(g_tdc, cols[k]);
        ExtTextOutA(g_tdc, 2, 1, 0, NULL, str, sizeof str - 1, NULL);
        GdiFlush();
        uint32_t text = (uint32_t)GetRValue(cols[k]) << 16 | (uint32_t)GetGValue(cols[k]) << 8 | GetBValue(cols[k]);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            uint32_t bgp = ((x * 37 + y * 11) & 255) << 16 | ((x * 5 + y * 53 + 100) & 255) << 8 | ((x * 91 + y * 7) & 255);
            uint32_t want = gdi_aa_pixel(bgp, text, lv[y * W + x]), got = g_tbits[y * g_tw + x] & 0xffffff;
            total++;
            if (want != got && !bad++)
                snprintf(first, sizeof first, "; first difference at %d,%d level %d over %06x: Wine %06x, ours %06x",
                         x, y, lv[y * W + x], bgp, got, want);
        }
    }
    SelectObject(g_tdc, of);
    d9log("text self-test: %d of %d pixels as Wine's GDI draws them, %d unexpected levels%s", total - bad, total, unknown, first);
}

/* Glyph levels per pixel, up to two: where glyphs overlap, GDI blends the later glyph over the earlier one. */
static uint8_t *g_l1, *g_l2; static size_t g_lcap;

/* can any glyph of this font reach into its neighbour's cell (negative A or C width)? cached per font */
static struct FontAbc { HFONT f; int have; int16_t a[256], ab[256], c[256]; } g_fabc[16];   /* A, A + B, C */
static struct FontAbc *font_abc(HFONT hf)
{
    static int next;
    for (int k = 0; k < 16; k++) if (g_fabc[k].f == hf) return &g_fabc[k];
    struct FontAbc *c = &g_fabc[next++ & 15];
    c->f = hf; c->have = 0;
    ABC abc[256];
    HGDIOBJ of = SelectObject(g_tdc, hf);
    if (GetCharABCWidthsA(g_tdc, 0, 255, abc)) {
        c->have = 1;
        for (int i = 0; i < 256; i++) {
            c->a[i] = (int16_t)abc[i].abcA; c->ab[i] = (int16_t)(abc[i].abcA + (int)abc[i].abcB); c->c[i] = (int16_t)abc[i].abcC;
        }
    }
    SelectObject(g_tdc, of);
    return c;
}
static int font_overhangs(HFONT hf, const char *str, int len)
{
    struct FontAbc *c = font_abc(hf);
    if (!c->have) return 0;
    for (int i = 0; i < len; i++) {
        uint8_t ch = (uint8_t)str[i];
        if ((c->a[ch] < 0 && i > 0) || (c->c[ch] < 0 && i < len - 1)) return 1;
    }
    return 0;
}

/* levels from the whole-string render in the scratch; 0 if a value isn't a single glyph's level */
static int levels_from_scratch(int w, int h)
{
    for (int yy = 0; yy < h; yy++)
        for (int xx = 0; xx < w; xx++) {
            int l = gdi_level((uint8_t)g_tbits[yy * g_tw + xx]);
            if (l < 0) return 0;
            g_l1[yy * w + xx] = (uint8_t)(l < 2 ? 0 : l);
        }
    memset(g_l2, 0, (size_t)w * h);
    return 1;
}

/* levels glyph by glyph, each at its pen position as ExtTextOut places it; 0 if three glyphs meet on a pixel */
static int levels_per_glyph(HFONT hf, const char *str, int len, int w, int h, int px, int py)
{
    static INT dx[1024];
    if (len > 1024) return 0;
    HGDIOBJ of = SelectObject(g_tdc, hf);
    SIZE tot;
    int ok = GetTextExtentExPointA(g_tdc, str, len, 0, NULL, dx, &tot);
    memset(g_l1, 0, (size_t)w * h); memset(g_l2, 0, (size_t)w * h);
    struct FontAbc *fa = font_abc(hf);
    for (int i = 0; ok && i < len; i++) {
        int pen = px + (i ? dx[i - 1] : 0), x0 = 0, x1 = w;
        if (fa->have) {                                    /* only this glyph's columns, with a margin */
            uint8_t ch = (uint8_t)str[i];
            x0 = pen + (fa->a[ch] < 0 ? fa->a[ch] : 0) - 2;
            x1 = pen + (fa->ab[ch] > dx[i] - (i ? dx[i - 1] : 0) ? fa->ab[ch] : dx[i] - (i ? dx[i - 1] : 0)) + 3;
            if (x0 < 0) x0 = 0;
            if (x1 > w) x1 = w;
        }
        for (int yy = 0; yy < h; yy++) memset(g_tbits + yy * g_tw + x0, 0, (x1 - x0) * 4);
        ExtTextOutA(g_tdc, pen, py, 0, NULL, str + i, 1, NULL);
        GdiFlush();
        for (int yy = 0; ok && yy < h; yy++)
            for (int xx = x0; xx < x1; xx++) {
                uint8_t v = (uint8_t)g_tbits[yy * g_tw + xx];
                if (!v) continue;
                int l = gdi_level(v), j = yy * w + xx;
                if (l < 0) { ok = 0; break; }
                if (l < 2) continue;
                if (!g_l1[j]) g_l1[j] = (uint8_t)l;
                else if (!g_l2[j]) g_l2[j] = (uint8_t)l;
                else { ok = 0; break; }
            }
    }
    SelectObject(g_tdc, of);
    return ok;
}

/* the whole string, white on black, at px,py in the scratch */
static void text_render(HFONT hf, const char *str, int len, int w, int h, int px, int py)
{
    HGDIOBJ of = SelectObject(g_tdc, hf);
    for (int yy = 0; yy < h; yy++) memset(g_tbits + yy * g_tw, 0, w * 4);
    SetBkMode(g_tdc, TRANSPARENT);
    SetTextColor(g_tdc, RGB(255, 255, 255));
    SetTextAlign(g_tdc, TA_TOP | TA_LEFT);
    ExtTextOutA(g_tdc, px, py, 0, NULL, str, len, NULL);
    GdiFlush();
    SelectObject(g_tdc, of);
}

/* The glyph levels of the string in the scratch (rendered white on black at px,py) into g_l1/g_l2: from the scratch
   itself when no glyph can overlap another, else glyph by glyph, checked against the whole-string render.
   0: not possible; the scratch still holds the whole string for the approximate blend. */
static int text_levels(HFONT hf, const char *str, int len, int w, int h, int px, int py)
{
    size_t need = (size_t)w * h;
    if (need > g_lcap) {
        free(g_l1); free(g_l2);
        g_l1 = malloc(need); g_l2 = malloc(need);
        if (!g_l1 || !g_l2) { free(g_l1); free(g_l2); g_l1 = g_l2 = NULL; g_lcap = 0; return 0; }
        g_lcap = need;
    }
    if (!font_overhangs(hf, str, len) && levels_from_scratch(w, h)) return 1;
    static unsigned nglyph; static int nbad;
    static uint8_t *ref; static size_t refcap;
    if (need > refcap) { free(ref); ref = malloc(need); refcap = ref ? need : 0; if (!ref) return 0; }
    for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) ref[yy * w + xx] = (uint8_t)g_tbits[yy * g_tw + xx];
    int ok = levels_per_glyph(hf, str, len, w, h, px, py), bad = 0;
    for (size_t j = 0; ok && j < need; j++)
        if ((uint8_t)gdi_aa_pixel(gdi_aa_pixel(0, 0xffffff, g_l1[j]), 0xffffff, g_l2[j]) != ref[j]) { bad = 1; ok = 0; }
    if (!(nglyph++ % 2000) || (bad && nbad++ < 5))
        d9log("text: %u strings with overlapping glyphs so far (\"%.40s\"%s)", nglyph, str,
              ok ? "" : bad ? ": glyph levels don't add up to GDI's string, approximate" : ": three glyphs on a pixel, approximate");
    if (!ok) for (int yy = 0; yy < h; yy++) for (int xx = 0; xx < w; xx++) g_tbits[yy * g_tw + xx] = ref[yy * w + xx] * 0x010101u;
    return ok;
}

/* levels and extents per (font, string): menus and the HUD draw the same strings every frame */
typedef struct TextLv {
    struct TextLv *next;
    const void *font; HFONT hf; int len, mlen, w, h; SIZE sz, msz;
    uint8_t *l1, *l2; char str[1];
} TextLv;
static TextLv *g_tlv[2048]; static size_t g_tlv_bytes; static unsigned g_tlv_n;
static unsigned tlv_hash(const void *font, HFONT hf, const char *str, int len, int mlen)
{
    uint32_t hsh = 2166136261u ^ (uint32_t)(uintptr_t)font ^ (uint32_t)(uintptr_t)hf * 31u ^ (uint32_t)mlen * 131u;
    for (int i = 0; i < len; i++) hsh = (hsh ^ (uint8_t)str[i]) * 16777619u;
    return hsh & 2047;
}
static void tlv_flush(void)
{
    for (int i = 0; i < 2048; i++) while (g_tlv[i]) { TextLv *n = g_tlv[i]->next; free(g_tlv[i]); g_tlv[i] = n; }
    g_tlv_bytes = 0; g_tlv_n = 0;
}
static TextLv *tlv_find(const void *font, HFONT hf, const char *str, int len, int mlen)
{
    for (TextLv *e = g_tlv[tlv_hash(font, hf, str, len, mlen)]; e; e = e->next)
        if (e->font == font && e->hf == hf && e->len == len && e->mlen == mlen && !memcmp(e->str, str, len)) return e;
    return NULL;
}
static TextLv *tlv_add(const void *font, HFONT hf, const char *str, int len, int mlen, int w, int h, SIZE sz, SIZE msz)
{
    size_t n = (size_t)w * h, bytes = sizeof(TextLv) + len + 2 * n;
    if (g_tlv_bytes + bytes > (16u << 20) || g_tlv_n >= 8192) tlv_flush();   /* the HUD's changing numbers fill it slowly */
    TextLv *e = malloc(bytes);
    if (!e) return NULL;
    e->font = font; e->hf = hf; e->len = len; e->mlen = mlen; e->w = w; e->h = h; e->sz = sz; e->msz = msz;
    memcpy(e->str, str, len);
    e->l1 = (uint8_t *)e->str + len; e->l2 = e->l1 + n;
    memcpy(e->l1, g_l1, n); memcpy(e->l2, g_l2, n);
    unsigned k = tlv_hash(font, hf, str, len, mlen);
    e->next = g_tlv[k]; g_tlv[k] = e;
    g_tlv_bytes += bytes; g_tlv_n++;
    return e;
}
/* fonts can be recreated across a reset: drop everything keyed by font */
void text_cache_flush(void)
{
    tlv_flush();
    memset(g_fabc, 0, sizeof g_fabc);
}
static int textblend_on(void)
{
    if (g_textblend < 0) {
        char e[4] = ""; GetEnvironmentVariableA("D9R_TEXTBLEND", e, sizeof e); g_textblend = e[0] != '0';
        if (!g_textblend) d9log("D9R_TEXTBLEND=0: approximate text edges");
    }
    return g_textblend;
}

/* The string's glyph levels (white on black in the scratch DIB, w x h, the string at px,py) drawn at qx,qy on the
   back buffer with GDI's own blend (textblend.c). 0: not available here, use the approximate blend. */
static int text_gdi_blend(Ras *r, DevState *s, int w, int h, int qx, int qy, int px, int py, SIZE sz,
                          uint32_t fg, uint32_t bg, uint32_t shc, int opaque, int shadow, const GERect *clip,
                          const uint8_t *l1, const uint8_t *l2)
{
    RECT q = {qx, qy, qx + w, qy + h}, cr, v = {0, 0, (LONG)s->bbw, (LONG)s->bbh};
    if (clip) {
        RECT c = { (LONG)floorf(clip->left), (LONG)floorf(clip->top), (LONG)floorf(clip->right), (LONG)floorf(clip->bottom) };
        if (!IntersectRect(&v, &v, &c)) return 1;
    }
    if (!IntersectRect(&cr, &q, &v)) return 1;           /* nothing of it visible */
    IDirect3DVertexShader9 *vs; IDirect3DPixelShader9 *ps; IDirect3DTexture9 *copy; UINT cw, ch;
    if (!textblend_ready(s, cr.right - cr.left, cr.bottom - cr.top, &vs, &ps, &copy, &cw, &ch)) return 0;
    D3DLOCKED_RECT lr;
    if (FAILED(IDirect3DTexture9_LockRect(s->txt_tex, 0, &lr, NULL, D3DLOCK_DISCARD))) return 0;
    for (int yy = 0; yy < h; yy++) {
        uint32_t *o = (uint32_t *)((uint8_t *)lr.pBits + yy * lr.Pitch);
        const uint8_t *a = l1 + yy * w, *b = l2 + yy * w;
        for (int xx = 0; xx < w; xx++)          /* r, g: ramp[l], ramp[16 - l] of the first glyph; b, a: of the second */
            o[xx] = (uint32_t)g_gdi_ramp[16 - b[xx]] << 24 | (uint32_t)g_gdi_ramp[a[xx]] << 16 |
                    (uint32_t)g_gdi_ramp[16 - a[xx]] << 8 | g_gdi_ramp[b[xx]];
    }
    IDirect3DTexture9_UnlockRect(s->txt_tex, 0);

    /* the pixels under the string, as GDI would find them */
    IDirect3DSurface9 *cs = NULL, *src;
    IDirect3DTexture9_GetSurfaceLevel(copy, 0, &cs);
    if (s->ms_rt) { ms_gpu(s); src = s->ms_rt; }
    else src = s->back->d3dsurf;
    RECT to = {0, 0, cr.right - cr.left, cr.bottom - cr.top}, from = cr;
    rs_rect(s, &from);
    LONGLONG tc = prof_now();
    unsigned rtw = s->bbw, rth = s->bbh;
    rs_size(s, &rtw, &rth);
    HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, src, &from, cs, &to,
                                              (rtw == s->bbw && rth == s->bbh) ? D3DTEXF_POINT : D3DTEXF_LINEAR);   /* inside the scene: fine on DXVK */
    prof_add(P_TEXTCOPY, tc, 1);
    IDirect3DSurface9_Release(cs);
    if (FAILED(hr)) { static int n; if (!n++) d9log("text: copy under the string failed %08lx", hr); return 0; }

    IDirect3DDevice9 *d = s->dev;
    Saved sv;
    overlay_begin(s, &sv, s->txt_tex, FALSE, FALSE, FALSE);
    IDirect3DVertexShader9 *ovs = NULL; IDirect3DPixelShader9 *ops = NULL; IDirect3DBaseTexture9 *ot1 = NULL; DWORD os1[5];
    IDirect3DDevice9_GetVertexShader(d, &ovs);
    IDirect3DDevice9_GetPixelShader(d, &ops);
    IDirect3DDevice9_GetTexture(d, 1, &ot1);
    for (int i = 0; i < 5; i++) IDirect3DDevice9_GetSamplerState(d, 1, SAVE_SAMP[i], &os1[i]);
    IDirect3DDevice9_SetTexture(d, 1, (IDirect3DBaseTexture9 *)copy);
    IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_MINFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    IDirect3DDevice9_SetVertexShader(d, vs);
    IDirect3DDevice9_SetPixelShader(d, ps);
    float vc[4] = {2.0f / (float)s->bbw, -2.0f / (float)s->bbh, 0, 0};
    IDirect3DDevice9_SetVertexShaderConstantF(d, 0, vc, 1);
#define C3(c) (float)(((c) >> 16) & 255), (float)(((c) >> 8) & 255), (float)((c) & 255)
    float pc[7][4] = {
        {(float)s->txt_w, (float)s->txt_h, 1.0f / (float)s->txt_w, 1.0f / (float)s->txt_h},
        {(float)(cr.left - qx), (float)(cr.top - qy), 1.0f / (float)cw, 1.0f / (float)ch},
        {C3(fg), (float)opaque}, {C3(bg), (float)shadow}, {C3(shc), 0},
        {(float)px, (float)py, (float)(px + sz.cx), (float)(py + sz.cy)},
        {(float)(px + 1), (float)(py + 1), (float)(px + 1 + sz.cx), (float)(py + 1 + sz.cy)},
    };
#undef C3
    IDirect3DDevice9_SetPixelShaderConstantF(d, 0, pc[0], 7);
    RECT scis = cr;
    rs_rect(s, &scis);
    IDirect3DDevice9_SetScissorRect(d, &scis);               /* only where the copy is, in target pixels */
    IDirect3DDevice9_SetRenderState(d, D3DRS_SCISSORTESTENABLE, TRUE);
    overlay_quad(s, (float)qx, (float)qy, (float)w, (float)h, (float)w / s->txt_w, (float)h / s->txt_h);
    IDirect3DDevice9_SetVertexShader(d, ovs);
    IDirect3DDevice9_SetPixelShader(d, ops);
    if (ovs) IDirect3DVertexShader9_Release(ovs);
    if (ops) IDirect3DPixelShader9_Release(ops);
    IDirect3DDevice9_SetTexture(d, 1, ot1);
    if (ot1) IDirect3DBaseTexture9_Release(ot1);
    for (int i = 0; i < 5; i++) IDirect3DDevice9_SetSamplerState(d, 1, SAVE_SAMP[i], os1[i]);
    overlay_end(s, &sv);
    s->tex_bound = (void *)-1;
    return 1;
}

/* text on the back buffer without touching its DC: GDI into the scratch DIB, then a textured quad */
static long text_overlay(Ras *r, DevState *s, uint8_t *t, const GERect *clip)
{
    float *tf = (float *)t;
    uint8_t *font = *(uint8_t **)(t + 0x44);
    const char *str = *(const char **)(t + 0x34);
    int len = *(int *)(t + 0x38), mlen = *(int *)(t + 0x3c);
    if (!font || !str || len <= 0) return GE_OK;
    if (!scratch(16, 16)) return GE_FAIL;
    static int selftest;
    HFONT hf = *(HFONT *)(font + 0x18);
    if (!selftest) { selftest = 1; text_selftest(hf); }
    const int PX = 4, PY = 1;                      /* room for overhang and the 1-pixel shadow */
    int on = textblend_on(), rendered = 0, w, h;
    SIZE msz = {0}, sz = {0};
    TextLv *e = on ? tlv_find(font, hf, str, len, mlen) : NULL;
    if (e) { sz = e->sz; msz = e->msz; w = e->w; h = e->h; }
    else {
        HGDIOBJ of = SelectObject(g_tdc, hf);
        GetTextExtentPoint32A(g_tdc, str, mlen, &msz);
        GetTextExtentPoint32A(g_tdc, str, len, &sz);
        SelectObject(g_tdc, of);
        w = sz.cx + 2 * PX + 1; h = sz.cy + 2 * PY + 1;
        if (w > 4096) w = 4096;
    }
    if (!scratch(w, h) || !text_tex(s, w, h)) return GE_FAIL;
    if (!e) {
        text_render(hf, str, len, w, h, PX, PY); rendered = 1;
        if (on && text_levels(hf, str, len, w, h, PX, PY)) e = tlv_add(font, hf, str, len, mlen, w, h, sz, msz);
    }
    float x = tf[0], y = tf[1];
    uint32_t al = *(uint32_t *)(t + 0x48);
    if (al == 1) x -= (float)(msz.cx / 2);
    else if (al == 2) x -= (float)msz.cx;

#define T8(x) ((uint32_t)(int)((x) * 255.0f) & 0xff)   /* DX7 0x10003328: __ftol, each byte masked (as RGB() does) */
    uint32_t fg = T8(tf[5]) << 16 | T8(tf[6]) << 8 | T8(tf[7]);
    uint32_t bg = T8(tf[2]) << 16 | T8(tf[3]) << 8 | T8(tf[4]);
#undef T8
    int opaque = !t[0x4c];
    int shadow = (*(uint32_t *)(font + 0x20) & 0x10) != 0;
    uint32_t shc = tf[5] + tf[6] + tf[7] <= 0.1f ? 0xffffff : 0x000000;   /* DX7: white shadow only under near-black text */
    int qx = (int)x - PX, qy = (int)y - PY;       /* DX7: ExtTextOutA at __ftol(x), __ftol(y) */
    if (e && text_gdi_blend(r, s, w, h, qx, qy, PX, PY, sz, fg, bg, shc, opaque, shadow, clip, e->l1, e->l2))
        return GE_OK;
    if (!rendered) text_render(hf, str, len, w, h, PX, PY);

    D3DLOCKED_RECT lr;
    if (FAILED(IDirect3DTexture9_LockRect(s->txt_tex, 0, &lr, NULL, D3DLOCK_DISCARD))) return GE_FAIL;
    for (int yy = 0; yy < h; yy++) {
        uint32_t *o = (uint32_t *)((uint8_t *)lr.pBits + yy * lr.Pitch);
        const uint32_t *m = g_tbits + yy * g_tw, *ms = yy > 0 ? g_tbits + (yy - 1) * g_tw : NULL;
        for (int xx = 0; xx < w; xx++) {
            /* GDI's order under DX7: in OPAQUE mode each ExtTextOut fills its own cell first, so the shadow's
               cell (offset 1,1) gets the background, then the shadow glyphs, then the main string's cell
               covers all of that except a 1-pixel strip on the right and bottom */
            uint32_t px = 0;
            if (shadow) {
                if (opaque && xx >= PX + 1 && xx < PX + 1 + sz.cx && yy >= PY + 1 && yy < PY + 1 + sz.cy) px = 0xff000000 | bg;
                if (ms && xx > 0) {
                    uint32_t c = ms[xx - 1], a = c & 255;
                    if (((c >> 8) & 255) > a) a = (c >> 8) & 255;
                    if (((c >> 16) & 255) > a) a = (c >> 16) & 255;
                    px = over(px, shc, a);
                }
            }
            if (opaque && xx >= PX && xx < PX + sz.cx && yy >= PY && yy < PY + sz.cy) px = 0xff000000 | bg;
            uint32_t c = m[xx], a = c & 255;
            if (((c >> 8) & 255) > a) a = (c >> 8) & 255;
            if (((c >> 16) & 255) > a) a = (c >> 16) & 255;
            o[xx] = over(px, fg, a);
        }
    }
    IDirect3DTexture9_UnlockRect(s->txt_tex, 0);

    unsigned long id = (unsigned long)(s - r->st);
    set2d_full(r, id);
    Saved sv;
    overlay_begin(s, &sv, s->txt_tex, TRUE, FALSE, FALSE);
    if (clip) {
        RECT sc = { (LONG)floorf(clip->left), (LONG)floorf(clip->top), (LONG)floorf(clip->right), (LONG)floorf(clip->bottom) };
        if (sc.left < 0) sc.left = 0;
        if (sc.top < 0) sc.top = 0;
        if (sc.right > (LONG)s->bbw) sc.right = s->bbw;
        if (sc.bottom > (LONG)s->bbh) sc.bottom = s->bbh;
        if (sc.right <= sc.left || sc.bottom <= sc.top) { overlay_end(s, &sv); return GE_OK; }
        rs_rect(s, &sc);
        IDirect3DDevice9_SetScissorRect(s->dev, &sc);
        IDirect3DDevice9_SetRenderState(s->dev, D3DRS_SCISSORTESTENABLE, TRUE);
    }
    overlay_quad(s, (float)qx, (float)qy, (float)w, (float)h, (float)w / s->txt_w, (float)h / s->txt_h);
    overlay_end(s, &sv);
    s->tex_bound = (void *)-1;
    return GE_OK;
}

/* text through GDI on the target surface's DC */
static long draw_text(Ras *r, uint8_t *t, Surf *surf, const GERect *clip)
{
    if (surf->kind == SK_BACK && !surf->textlocked) {
        for (int i = 0; i < MAX_SCREENS; i++)
            if (r->st[i].back == surf && r->st[i].dev) {
                EnterCriticalSection(&r->cs);
                long rv = text_overlay(r, &r->st[i], t, clip);
                LeaveCriticalSection(&r->cs);
                return rv;
            }
    }
    void **svt = VT(surf);
    int locked_here = 0;
    if (!((unsigned char (TC *)(void *))svt[14])(surf)) {
        long e = ((long (TC *)(void *))svt[29])(surf);
        if (e) return e;
        locked_here = 1;
    }
    HDC dc = ((HDC (TC *)(void *))svt[22])(surf);
    long rv = GE_OK;
    if (!dc) { rv = GE_FAIL; goto out; }
    float *tf = (float *)t;
    int oldbkmode = SetBkMode(dc, t[0x4c] ? TRANSPARENT : OPAQUE);
    COLORREF fg = RGB((int)(tf[5] * 255.0f), (int)(tf[6] * 255.0f), (int)(tf[7] * 255.0f));
    COLORREF oldfg = SetTextColor(dc, fg);
    COLORREF oldbg = SetBkColor(dc, RGB((int)(tf[2] * 255.0f), (int)(tf[3] * 255.0f), (int)(tf[4] * 255.0f)));
    uint8_t *font = *(uint8_t **)(t + 0x44);
    ((int32_t *)font)[1]++;
    HGDIOBJ oldfont = SelectObject(dc, *(HFONT *)(font + 0x18));
    const char *str = *(const char **)(t + 0x34);
    int len = *(int *)(t + 0x38), mlen = *(int *)(t + 0x3c);
    float x = tf[0], y = tf[1];
    SIZE sz;
    if (GetTextExtentPoint32A(dc, str, mlen, &sz)) {
        uint32_t al = *(uint32_t *)(t + 0x48);
        if (al == 1) x -= (float)(sz.cx / 2);
        else if (al == 2) x -= (float)sz.cx;
    }
    RECT rc = {0};
    UINT opt = 0;
    if (clip) {
        rc = (RECT){ (LONG)floorf(clip->left), (LONG)floorf(clip->top), (LONG)floorf(clip->right), (LONG)floorf(clip->bottom) };
        opt = ETO_CLIPPED;
    }
    if (*(uint32_t *)(font + 0x20) & 0x10) {
        int white = tf[5] + tf[6] + tf[7] <= 0.1f;    /* DX7 0x10003328: white shadow only under near-black text */
        SetTextColor(dc, white ? RGB(255, 255, 255) : RGB(0, 0, 0));
        ExtTextOutA(dc, (int)x + 1, (int)y + 1, opt, clip ? &rc : NULL, str, len, NULL);
        SetTextColor(dc, fg);
    }
    if (!ExtTextOutA(dc, (int)x, (int)y, opt, clip ? &rc : NULL, str, len, NULL)) rv = GE_FAIL;
    SelectObject(dc, oldfont);
    SetTextColor(dc, oldfg);
    SetBkColor(dc, oldbg);
    SetBkMode(dc, oldbkmode);
    E.URef_Dereference(font);
out:
    if (locked_here) ((long (TC *)(void *))svt[30])(surf);
    return rv;
}

long TC SLOT(ras, 16)(void *self, uint8_t *t, Surf *surf)
{
    if (!surf) return GE_FAIL;
    LONGLONG t0 = prof_now();
    long rv = draw_text(R, t, surf, NULL);
    prof_add(P_TEXT, t0, 1);
    return rv;
}

long TC SLOT(ras, 15)(void *self, uint8_t *t, const GERect *rect, Surf *surf)
{
    uint8_t *font = *(uint8_t **)(t + 0x44);
    void *fb = font ? *(void **)(font + 0x24) : NULL;
    if (fb) return E.FontBitmap_Draw(fb, t, rect, self, 0);
    if (!surf) return GE_FAIL;
    LONGLONG t0 = prof_now();
    long rv = draw_text(R, t, surf, rect);
    prof_add(P_TEXT, t0, 1);
    return rv;
}

/* blits onto the back buffer: textured quad (the back buffer is GPU memory) */
long ras_blit_to_back(Surf *src, const RECT *sr, Surf *dstsurf, const RECT *dr, int use_ck, int linear)
{
    Ras *r = &g_ras;
    DevState *s = NULL;
    for (int i = 0; i < MAX_SCREENS; i++) if (r->st[i].back == dstsurf) s = &r->st[i];
    if (!s || !s->dev) return GE_FAIL;
    if (dstsurf->textlocked) {
        static int w;
        if (!w++) d9log("blit to back buffer while its DC is held: skipped");
        return GE_BADSTATE;
    }
    EnterCriticalSection(&r->cs);
    LONGLONG t0 = prof_now();
    extern int g_probe;
    if (g_probe) d9log("probe: blit to back %p %ux%u %ld,%ld-%ld,%ld -> %ld,%ld-%ld,%ld ck %d", (void *)src, src->desc.width,
                       src->desc.height, sr->left, sr->top, sr->right, sr->bottom, dr->left, dr->top, dr->right, dr->bottom, use_ck);
    IDirect3DTexture9 *t = surf_texture(src, s->dev);
    if (!t) { LeaveCriticalSection(&r->cs); return GE_FAIL; }
    unsigned long id = (unsigned long)(s - r->st);
    set2d_full(r, id);
    Saved sv;
    overlay_begin(s, &sv, t, FALSE, use_ck && src->has_ck, linear);
    float tw = (float)src->desc.width, th = (float)src->desc.height;
    float x0 = dr->left - 0.5f, y0 = dr->top - 0.5f, x1 = dr->right - 0.5f, y1 = dr->bottom - 0.5f;
    float u0 = sr->left / tw, v0 = sr->top / th, u1 = sr->right / tw, v1 = sr->bottom / th;
    Vtx q[4] = {
        {x0, y0, 0, 0, 0, 0, 0xffffffff, u0, v0}, {x1, y0, 0, 0, 0, 0, 0xffffffff, u1, v0},
        {x0, y1, 0, 0, 0, 0, 0xffffffff, u0, v1}, {x1, y1, 0, 0, 0, 0, 0xffffffff, u1, v1},
    };
    static const uint16_t qi[6] = {0, 1, 2, 2, 1, 3};
    draw_tris(s, qi, 6, q, 4);
    overlay_end(s, &sv);
    s->tex_bound = NULL;
    prof_add(P_GPUBLIT, t0, (uint32_t)((dr->right - dr->left) * (dr->bottom - dr->top)));
    LeaveCriticalSection(&r->cs);
    return GE_OK;
}

long ras_fill_back(Surf *dstsurf, const RECT *r0, uint32_t argb)
{
    Ras *r = &g_ras;
    for (int i = 0; i < MAX_SCREENS; i++) {
        DevState *s = &r->st[i];
        if (s->back != dstsurf || !s->dev) continue;
        IDirect3DSurface9 *t = s->ms_rt ? s->ms_rt : dstsurf->d3dsurf;
        ms_gpu(s);
        if (!r0) { IDirect3DDevice9_ColorFill(s->dev, t, NULL, argb); return GE_OK; }
        RECT rr = *r0;
        if (rr.left < 0) rr.left = 0;
        if (rr.top < 0) rr.top = 0;
        if (rr.right > (LONG)s->bbw) rr.right = s->bbw;
        if (rr.bottom > (LONG)s->bbh) rr.bottom = s->bbh;
        if (t == s->ms_rt) rs_rect(s, &rr);
        if (rr.right > rr.left && rr.bottom > rr.top) IDirect3DDevice9_ColorFill(s->dev, t, &rr, argb);
        return GE_OK;
    }
    return GE_FAIL;
}
