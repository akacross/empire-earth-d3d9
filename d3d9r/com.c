/* Stand-in DirectDraw 7 / Direct3D 7 objects.
 *
 * dreXmod (and possibly other mods) read the DX7 renderer's private objects: the IDirectDraw7 at
 * DX7Screen+0x30, the IDirect3DDevice7 at rasterizer+0x6c[id]+0x1c, the IDirectDrawSurface7 at
 * DX7Surface+0x48. These objects sit at those places. The methods seen in use are implemented on top of
 * the D3D9 device; every other method is a generated default (gen.py, comtables.py) that logs its first
 * calls with the caller's address and returns E_NOTIMPL.
 */
#include "d9r.h"
#include <stdio.h>
#include <stdlib.h>

#define COMM(pre, n) pre##_m##n
#define OWN(T) ((T)((FakeCom *)self)->owner)
#define E_NOTIMPL_ 0x80004001
#define E_NOINTERFACE_ 0x80004002
#define E_FAIL_ 0x80004005

extern const char *d9_com_names[3 * 64];
static volatile LONG g_com_calls[3 * 64];

void d9_com_unimpl(int code, void *self, void *caller)
{
    if (code < 0 || code >= 3 * 64) return;
    LONG n = InterlockedIncrement(&g_com_calls[code]);
    if (n <= 3 || n == 100 || n == 10000)
        d9log("COM UNIMPLEMENTED %s (call %ld) this=%p caller=%p", d9_com_names[code] ? d9_com_names[code] : "?", n, self, caller);
}

/* first call of an implemented method, so the log shows what is in use */
#define SEEN(cid, i) do { static int once_; if (!once_++) d9log("COM first call: %s", d9_com_names[(cid) * 64 + (i)]); } while (0)

/* ---------------------------------------------------------------- shared helpers */
void fmt_pf(uint32_t fmt, uint32_t pf[8]);   /* surface.c: DDPIXELFORMAT for a format index */
int fmt_from_pf(const uint32_t pf[8]);
void surf_destroy(Surf *s);

typedef struct {                 /* DDSURFACEDESC2, 0x7c bytes */
    DWORD size, flags, height, width;
    LONG pitch;
    DWORD backbuffers, refresh_or_mips, alphabits, reserved;
    void *surface;
    DWORD ck[8];
    DWORD pf[8];
    DWORD caps[4];
    DWORD texstage;
} DDSD2;
_Static_assert(sizeof(DDSD2) == 0x7c, "DDSURFACEDESC2");

#define DDSD_CAPS 1
#define DDSD_HEIGHT 2
#define DDSD_WIDTH 4
#define DDSD_PITCH 8
#define DDSD_LPSURFACE 0x800
#define DDSD_PIXELFORMAT 0x1000
#define DDSD_REFRESHRATE 0x40000

static HRESULT qi_none(void **ppv) { if (ppv) *ppv = NULL; return E_NOINTERFACE_; }

/* ---------------------------------------------------------------- IDirectDraw7 */
HRESULT WINAPI COMM(dd7, 0)(void *self, const void *riid, void **ppv) { SEEN(0, 0); return qi_none(ppv); }
ULONG WINAPI COMM(dd7, 1)(void *self) { return 2; }
ULONG WINAPI COMM(dd7, 2)(void *self) { return 1; }

/* CreateSurface: dreXmod makes its own textures here (caps TEXTURE, a format from EnumTextureFormats) */
HRESULT WINAPI COMM(dd7, 6)(void *self, DDSD2 *d, FakeCom **out, void *outer)
{
    SEEN(0, 6);
    Screen *sc = OWN(Screen *);
    if (!d || !out) return E_FAIL_;
    *out = NULL;
    DWORD caps = (d->flags & DDSD_CAPS) ? d->caps[0] : 0;
    GESurfDesc g = {0};
    if (caps & 0x200) {                          /* a second primary surface: not something we can hand out */
        d9log("dd7 CreateSurface: primary surface requested (caps %08lx), refused", caps);
        return 0x88760234;                       /* DDERR_PRIMARYSURFACEALREADYEXISTS */
    }
    int fmt = (d->flags & DDSD_PIXELFORMAT) ? fmt_from_pf((const uint32_t *)d->pf) : 1;
    if (fmt < 0) {
        d9log("dd7 CreateSurface: unsupported pixel format flags %08lx bpp %lu masks %08lx %08lx %08lx %08lx",
              d->pf[1], d->pf[3], d->pf[4], d->pf[5], d->pf[6], d->pf[7]);
        return 0x88760091;                       /* DDERR_INVALIDPIXELFORMAT */
    }
    g.fmt = fmt;
    g.width = (d->flags & DDSD_WIDTH) ? d->width : 1;
    g.height = (d->flags & DDSD_HEIGHT) ? d->height : 1;
    g.type = (caps & 0x1000) ? 5 : (caps & 0x800) ? 4 : 1;
    g.depth = fmt == 8 ? 4 : (fmt <= 1 ? 32 : 16);
    if (d->flags & 0x10000) g.colorkey = 1;      /* DDSD_CKSRCBLT */
    Surf *s = surf_new(sc, &g, SK_MEM);
    if (!s) return 0x8007000E;                   /* E_OUTOFMEMORY */
    s->com_ref = 1;
    if (g.colorkey) { s->ckpacked = d->ck[6]; s->has_ck = 1; }
    static int n;
    if (n++ < 20) d9log("dd7 CreateSurface %lux%lu caps %08lx fmt %d -> %p", g.width, g.height, caps, fmt, (void *)s);
    *out = s->dds;
    return 0;
}

HRESULT WINAPI COMM(dd7, 12)(void *self, DDSD2 *d)                      /* GetDisplayMode */
{
    SEEN(0, 12);
    Screen *sc = OWN(Screen *);
    if (!d) return E_FAIL_;
    const GEVideoMode *m = &sc->modes[sc->cur];
    D3DDISPLAYMODE dm;
    UINT w = m->width, h = m->height, rr = m->refresh;
    if (!sc->fullscreen && SUCCEEDED(IDirect3D9_GetAdapterDisplayMode(sc->ras->d3d, sc->adapter, &dm))) {
        w = dm.Width; h = dm.Height; rr = dm.RefreshRate;
    }
    DWORD size = d->size ? d->size : sizeof *d;
    memset(d, 0, size < sizeof *d ? size : sizeof *d);
    d->size = size;
    d->flags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
    d->width = w; d->height = h; d->pitch = w * (m->bpp / 8); d->refresh_or_mips = rr;
    fmt_pf(m->bpp == 16 ? 7 : 1, (uint32_t *)d->pf);
    return 0;
}
HRESULT WINAPI COMM(dd7, 15)(void *self, DWORD *f) { SEEN(0, 15); Screen *sc = OWN(Screen *); if (f) *f = sc->modes[sc->cur].refresh; return 0; }
HRESULT WINAPI COMM(dd7, 23)(void *self, void *caps, DWORD *total, DWORD *freem)
{
    SEEN(0, 23);
    if (total) *total = 256u << 20;
    if (freem) *freem = 256u << 20;
    return 0;
}
HRESULT WINAPI COMM(dd7, 25)(void *self) { SEEN(0, 25); return 0; }
HRESULT WINAPI COMM(dd7, 26)(void *self) { return 0; }

/* ---------------------------------------------------------------- IDirectDrawSurface7 */
#define SV(self) OWN(Surf *)
static void **srfvt(Surf *s) { return *(void ***)s; }

HRESULT WINAPI COMM(dds7, 0)(void *self, const void *riid, void **ppv) { SEEN(1, 0); return qi_none(ppv); }
ULONG WINAPI COMM(dds7, 1)(void *self)
{
    Surf *s = SV(self);
    return s->com_ref ? (ULONG)InterlockedIncrement(&s->com_ref) : 2;
}
ULONG WINAPI COMM(dds7, 2)(void *self)
{
    Surf *s = SV(self);
    if (!s->com_ref) return 1;
    LONG n = InterlockedDecrement(&s->com_ref);
    if (n == 0) surf_destroy(s);
    return (ULONG)n;
}

static DWORD caps_of(Surf *s)
{
    switch (s->desc.type) {
    case 0: return 0x200 | 0x4000 | 0x2000;                  /* primary, video memory, 3D device */
    case 2: return 0x200 | 0x8 | 0x10 | 0x4000 | 0x2000;     /* primary flip chain */
    case 7: return s->parent ? 0x1000 | 0x400000 : 0x4 | 0x4000 | 0x2000;   /* mip level or back buffer */
    case 3: return 0x20000 | 0x4000;
    case 4: return 0x40 | 0x800;
    case 5: return 0x1000;
    case 6: return 0x1000 | 0x400000 | 0x8;
    default: return 0x40 | 0x4000;
    }
}

static int dctrace(void);
static void dclog(Surf *s, const char *what, void *ret);
/* BltFast(x, y, src, srcrect, trans): dreXmod copies between its own textures with it */
HRESULT WINAPI COMM(dds7, 7)(void *self, DWORD x, DWORD y, FakeCom *src, RECT *sr, DWORD trans)
{
    SEEN(1, 7);
    Surf *d = SV(self);
    if (!src || src->vt != dds7_vtbl) return E_FAIL_;
    Surf *s = (Surf *)src->owner;
    RECT r = sr ? *sr : (RECT){0, 0, (LONG)s->desc.width, (LONG)s->desc.height};
    RECT dr = {(LONG)x, (LONG)y, (LONG)x + (r.right - r.left), (LONG)y + (r.bottom - r.top)};
    HRESULT hr = surf_copy(s, &r, d, &dr, (trans & 1) != 0) == GE_OK ? 0 : E_FAIL_;
    if (dctrace() && d->desc.width >= 512) {
        char what[160];
        snprintf(what, sizeof what, "BltFast %ld,%ld-%ld,%ld from %p %ux%u -> %lu,%lu trans %lx hr %08lx", r.left, r.top, r.right, r.bottom,
                 (void *)s, s->desc.width, s->desc.height, x, y, trans, hr);
        dclog(d, what, __builtin_return_address(0));
    }
    return hr;
}
/* Blt(dstrect, src, srcrect, flags, fx): copies (DDBLT_KEYSRC) and colour fills (DDBLT_COLORFILL) */
HRESULT WINAPI COMM(dds7, 5)(void *self, RECT *dr, FakeCom *src, RECT *sr, DWORD flags, DWORD *fx)
{
    SEEN(1, 5);
    Surf *d = SV(self);
    RECT full = {0, 0, (LONG)d->desc.width, (LONG)d->desc.height};
    if (flags & 0x400) return surf_fill_packed(d, dr ? dr : &full, fx ? fx[0x50 / 4] : 0) == GE_OK ? 0 : E_FAIL_;
    if (!src || src->vt != dds7_vtbl) {
        static int n;
        if (n++ < 5) d9log("dds7 Blt: unsupported flags %08lx src %p", flags, (void *)src);
        return E_FAIL_;
    }
    Surf *s = (Surf *)src->owner;
    RECT r = sr ? *sr : (RECT){0, 0, (LONG)s->desc.width, (LONG)s->desc.height};
    return surf_copy(s, &r, d, dr ? dr : &full, (flags & 0x8000) != 0) == GE_OK ? 0 : E_FAIL_;
}

HRESULT WINAPI COMM(dds7, 14)(void *self, DWORD *caps)                  /* GetCaps */
{
    SEEN(1, 14);
    if (!caps) return E_FAIL_;
    caps[0] = caps_of(SV(self)); caps[1] = caps[2] = caps[3] = 0;
    return 0;
}
HRESULT WINAPI COMM(dds7, 16)(void *self, DWORD flags, DWORD *key)       /* GetColorKey */
{
    SEEN(1, 16);
    Surf *s = SV(self);
    if (!s->has_ck) return 0x887600D7;   /* DDERR_NOCOLORKEY */
    if (key) key[0] = key[1] = s->ckpacked;
    return 0;
}
HRESULT WINAPI COMM(dds7, 29)(void *self, DWORD flags, DWORD *key)       /* SetColorKey */
{
    SEEN(1, 29);
    Surf *s = SV(self);
    if (key) { s->ckpacked = key[0]; s->has_ck = 1; } else s->has_ck = 0;
    (s->parent ? s->parent : s)->dirty = 1;
    return 0;
}
/* debug (D9R_SURFTRACE=1): who draws with GDI into which surface, and how many pixels end with alpha 0 */
static unsigned zero_alpha(Surf *s)
{
    if (!s->bits || s->desc.fmt != 0) return 0;
    unsigned n = 0;
    for (uint32_t y = 0; y < s->desc.height; y++)
        for (uint32_t x = 0; x < s->desc.width; x++) n += ((const uint32_t *)(s->bits + y * s->pitch))[x] >> 24 == 0;
    return n;
}
static int dctrace(void)
{
    static int on = -1;
    if (on < 0) { char e[4] = ""; GetEnvironmentVariableA("D9R_SURFTRACE", e, sizeof e); on = e[0] == '1'; }
    return on;
}
static void dclog(Surf *s, const char *what, void *ret)
{
    static unsigned n, nbig;                  /* surfaces of 512 and up (dreXmod's overlay pages) get their own budget */
    if (s->desc.width >= 512 ? nbig++ > 400 : n++ > 300) return;
    HMODULE m = NULL; char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &m))
        GetModuleFileNameA(m, name, sizeof name);
    const char *b = strrchr(name, '\\'); b = b ? b + 1 : name;
    d9log("dctrace %p %ux%u fmt %u kind %d: %s, alpha-0 pixels %u, from %s+0x%lx", (void *)s, s->desc.width, s->desc.height,
          s->desc.fmt, s->kind, what, zero_alpha(s), b, (unsigned long)((char *)ret - (char *)m));
}
HRESULT WINAPI COMM(dds7, 17)(void *self, HDC *dc)                       /* GetDC */
{
    SEEN(1, 17);
    Surf *s = SV(self);
    if (dctrace() && s->kind == SK_MEM) dclog(s, "GetDC", __builtin_return_address(0));
    if (((long (TC *)(void *))srfvt(s)[29])(s) != GE_OK) return E_FAIL_;
    *dc = ((HDC (TC *)(void *))srfvt(s)[22])(s);
    return *dc ? 0 : E_FAIL_;
}
HRESULT WINAPI COMM(dds7, 26)(void *self, HDC dc)                        /* ReleaseDC */
{
    SEEN(1, 26);
    Surf *s = SV(self);
    ((long (TC *)(void *))srfvt(s)[30])(s);
    if (dctrace() && s->kind == SK_MEM) dclog(s, "ReleaseDC", __builtin_return_address(0));
    return 0;
}
HRESULT WINAPI COMM(dds7, 21)(void *self, DWORD *pf) { SEEN(1, 21); if (pf) fmt_pf(SV(self)->desc.fmt, (uint32_t *)pf); return 0; }

static void fill_desc(Surf *s, DDSD2 *d)
{
    DWORD size = d->size ? d->size : sizeof *d;
    memset(d, 0, size < sizeof *d ? size : sizeof *d);
    d->size = size;
    d->flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT;
    d->width = s->desc.width; d->height = s->desc.height;
    d->pitch = s->pitch ? s->pitch : s->desc.width * 4;
    d->backbuffers = s->desc.backbuffers;
    fmt_pf(s->kind == SK_BACK ? 1 : s->desc.fmt, (uint32_t *)d->pf);
    d->caps[0] = caps_of(s);
}
HRESULT WINAPI COMM(dds7, 22)(void *self, DDSD2 *d) { SEEN(1, 22); if (!d) return E_FAIL_; fill_desc(SV(self), d); return 0; }
HRESULT WINAPI COMM(dds7, 24)(void *self) { return 0; }                  /* IsLost */
HRESULT WINAPI COMM(dds7, 27)(void *self) { return 0; }                  /* Restore */
HRESULT WINAPI COMM(dds7, 25)(void *self, RECT *r, DDSD2 *d, DWORD flags, HANDLE ev)   /* Lock */
{
    SEEN(1, 25);
    Surf *s = SV(self);
    if (dctrace() && s->kind == SK_MEM) dclog(s, "Lock", __builtin_return_address(0));
    if (((long (TC *)(void *))srfvt(s)[26])(s) != GE_OK) return E_FAIL_;
    if (d) {
        fill_desc(s, d);
        d->flags |= DDSD_LPSURFACE;
        uint8_t *p = s->bits;
        if (r && p) p += r->top * s->pitch + r->left * (s->bpp / 8);
        d->surface = p;
    }
    return 0;
}
HRESULT WINAPI COMM(dds7, 32)(void *self, RECT *r)                       /* Unlock */
{
    SEEN(1, 32);
    Surf *s = SV(self);
    ((long (TC *)(void *))srfvt(s)[31])(s);
    if (dctrace() && s->kind == SK_MEM) dclog(s, "Unlock", __builtin_return_address(0));
    return 0;
}

/* ---------------------------------------------------------------- IDirect3DDevice7 */
#define DS(self) OWN(DevState *)
#define NODEV(s) if (!(s)->dev) return E_FAIL_

HRESULT WINAPI COMM(d3d7, 0)(void *self, const void *riid, void **ppv) { SEEN(2, 0); return qi_none(ppv); }
ULONG WINAPI COMM(d3d7, 1)(void *self) { return 2; }
ULONG WINAPI COMM(d3d7, 2)(void *self) { return 1; }

HRESULT WINAPI COMM(d3d7, 4)(void *self, HRESULT (WINAPI *cb)(void *pf, void *ctx), void *ctx)   /* EnumTextureFormats */
{
    SEEN(2, 4);
    static const uint32_t fmts[] = {0, 1, 2, 3, 5, 7, 8};
    for (unsigned i = 0; i < sizeof fmts / sizeof *fmts; i++) {
        uint32_t pf[8];
        fmt_pf(fmts[i], pf);
        if (cb(pf, ctx) == 0) break;     /* D3DENUMRET_CANCEL */
    }
    return 0;
}
HRESULT WINAPI COMM(d3d7, 5)(void *self)                                 /* BeginScene */
{
    SEEN(2, 5);
    DevState *s = DS(self); NODEV(s);
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    return 0;
}
HRESULT WINAPI COMM(d3d7, 6)(void *self) { SEEN(2, 6); return 0; }       /* EndScene: ShowScene ends the scene */

HRESULT WINAPI COMM(d3d7, 10)(void *self, DWORD n, const D3DRECT *r, DWORD flags, D3DCOLOR c, float z, DWORD st)
{
    SEEN(2, 10);
    DevState *s = DS(self); NODEV(s);
    if (!s->zbuf) flags &= ~(D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    if (flags & D3DCLEAR_TARGET) ms_gpu(s);
    D3DRECT tmp[32];
    const D3DRECT *rr = r;
    if (n && n <= 32 && r && s->ms_rt) {
        unsigned tw, th;
        rs_size(s, &tw, &th);
        if (tw != s->bbw || th != s->bbh) {
            for (DWORD i = 0; i < n; i++) {
                tmp[i].x1 = (LONG)((int64_t)r[i].x1 * (int)tw / (int)s->bbw);
                tmp[i].y1 = (LONG)((int64_t)r[i].y1 * (int)th / (int)s->bbh);
                tmp[i].x2 = (LONG)((int64_t)r[i].x2 * (int)tw / (int)s->bbw);
                tmp[i].y2 = (LONG)((int64_t)r[i].y2 * (int)th / (int)s->bbh);
            }
            rr = tmp;
        }
    }
    return IDirect3DDevice9_Clear(s->dev, n, rr, flags, c, z, st);
}

static D3DTRANSFORMSTATETYPE xf7(DWORD t) { return t == 1 ? D3DTS_WORLD : t >= 4 && t <= 6 ? D3DTS_WORLDMATRIX(t - 3) : (D3DTRANSFORMSTATETYPE)t; }
HRESULT WINAPI COMM(d3d7, 11)(void *self, DWORD t, const D3DMATRIX *m)
{
    SEEN(2, 11);
    DevState *s = DS(self); NODEV(s);
    s->mode2d = s->mode3d = 0;
    return IDirect3DDevice9_SetTransform(s->dev, xf7(t), m);
}
HRESULT WINAPI COMM(d3d7, 12)(void *self, DWORD t, D3DMATRIX *m)
{
    SEEN(2, 12);
    DevState *s = DS(self); NODEV(s);
    return IDirect3DDevice9_GetTransform(s->dev, xf7(t), m);
}
HRESULT WINAPI COMM(d3d7, 13)(void *self, const D3DVIEWPORT9 *v)
{
    SEEN(2, 13);
    DevState *s = DS(self); NODEV(s);
    D3DVIEWPORT9 sv = *v;
    unsigned tw, th;
    rs_size(s, &tw, &th);
    if (s->bbw && s->bbh && (tw != s->bbw || th != s->bbh)) {
        sv.X = (DWORD)((uint64_t)v->X * tw / s->bbw);
        sv.Y = (DWORD)((uint64_t)v->Y * th / s->bbh);
        sv.Width = (DWORD)((uint64_t)v->Width * tw / s->bbw);
        sv.Height = (DWORD)((uint64_t)v->Height * th / s->bbh);
        if (!sv.Width) sv.Width = 1;
        if (!sv.Height) sv.Height = 1;
    }
    return IDirect3DDevice9_SetViewport(s->dev, &sv);
}
HRESULT WINAPI COMM(d3d7, 15)(void *self, D3DVIEWPORT9 *v)
{
    SEEN(2, 15);
    DevState *s = DS(self); NODEV(s);
    HRESULT hr = IDirect3DDevice9_GetViewport(s->dev, v);
    unsigned tw, th;
    rs_size(s, &tw, &th);
    if (SUCCEEDED(hr) && s->bbw && s->bbh && tw && th && (tw != s->bbw || th != s->bbh)) {
        v->X = (DWORD)((uint64_t)v->X * s->bbw / tw);
        v->Y = (DWORD)((uint64_t)v->Y * s->bbh / th);
        v->Width = (DWORD)((uint64_t)v->Width * s->bbw / tw);
        v->Height = (DWORD)((uint64_t)v->Height * s->bbh / th);
    }
    return hr;
}
HRESULT WINAPI COMM(d3d7, 16)(void *self, const D3DMATERIAL9 *m) { SEEN(2, 16); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_SetMaterial(s->dev, m); }
HRESULT WINAPI COMM(d3d7, 17)(void *self, D3DMATERIAL9 *m) { SEEN(2, 17); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_GetMaterial(s->dev, m); }
HRESULT WINAPI COMM(d3d7, 18)(void *self, DWORD i, const D3DLIGHT9 *l) { SEEN(2, 18); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_SetLight(s->dev, i, l); }
HRESULT WINAPI COMM(d3d7, 19)(void *self, DWORD i, D3DLIGHT9 *l) { SEEN(2, 19); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_GetLight(s->dev, i, l); }
HRESULT WINAPI COMM(d3d7, 44)(void *self, DWORD i, BOOL on) { SEEN(2, 44); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_LightEnable(s->dev, i, on); }
HRESULT WINAPI COMM(d3d7, 45)(void *self, DWORD i, BOOL *on) { SEEN(2, 45); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_GetLightEnable(s->dev, i, on); }

HRESULT WINAPI COMM(d3d7, 20)(void *self, DWORD st, DWORD v) { SEEN(2, 20); DevState *s = DS(self); NODEV(s); d7_rs(s, st, v); return 0; }
HRESULT WINAPI COMM(d3d7, 21)(void *self, DWORD st, DWORD *v) { SEEN(2, 21); DevState *s = DS(self); if (v) *v = st < 256 ? s->rs[st] : 0; return 0; }
HRESULT WINAPI COMM(d3d7, 37)(void *self, DWORD stage, DWORD t, DWORD v) { SEEN(2, 37); DevState *s = DS(self); NODEV(s); d7_tss(s, stage, t, v); return 0; }
HRESULT WINAPI COMM(d3d7, 36)(void *self, DWORD stage, DWORD t, DWORD *v)
{
    SEEN(2, 36);
    DevState *s = DS(self);
    if (v) *v = stage < 2 && t < 32 ? s->tss[stage][t] : 0;
    return 0;
}
HRESULT WINAPI COMM(d3d7, 38)(void *self, DWORD *passes) { SEEN(2, 38); if (passes) *passes = 1; return 0; }

HRESULT WINAPI COMM(d3d7, 35)(void *self, DWORD stage, FakeCom *tex)    /* SetTexture */
{
    SEEN(2, 35);
    DevState *s = DS(self); NODEV(s);
    IDirect3DTexture9 *t = NULL;
    if (tex) {
        if (tex->vt != dds7_vtbl) { d9log("d3d7 SetTexture: foreign surface %p", (void *)tex); return E_FAIL_; }
        t = surf_texture((Surf *)tex->owner, s->dev);
    }
    if (stage < 2) s->d7tex_com[stage] = tex;
    if (stage == 0) { s->tex_bound = (void *)-1; s->d7tex = t; }
    return IDirect3DDevice9_SetTexture(s->dev, stage, (IDirect3DBaseTexture9 *)t);
}

static UINT fvf_stride(DWORD fvf)
{
    UINT n = 0;
    switch (fvf & 0x0e) {
    case 0x02: n = 12; break;          /* XYZ */
    case 0x04: n = 16; break;          /* XYZRHW */
    case 0x06: n = 16; break;          /* XYZB1 */
    case 0x08: n = 20; break;
    case 0x0a: n = 24; break;
    case 0x0c: n = 28; break;
    case 0x0e: n = 32; break;
    }
    if (fvf & 0x10) n += 12;           /* NORMAL */
    if (fvf & 0x40) n += 4;            /* DIFFUSE */
    if (fvf & 0x80) n += 4;            /* SPECULAR */
    UINT ntex = (fvf >> 8) & 15;
    for (UINT i = 0; i < ntex; i++) {
        static const UINT sz[4] = {8, 12, 16, 4};
        n += sz[(fvf >> (16 + i * 2)) & 3];
    }
    return n;
}
static UINT prims(D3DPRIMITIVETYPE t, UINT n)
{
    switch (t) {
    case D3DPT_POINTLIST: return n;
    case D3DPT_LINELIST: return n / 2;
    case D3DPT_LINESTRIP: return n ? n - 1 : 0;
    case D3DPT_TRIANGLELIST: return n / 3;
    default: return n > 2 ? n - 2 : 0;
    }
}

/* Around draws issued through the stand-in device. dreXmod sets no stage states and relies on what the
 * renderer left; when it binds its own texture onto a disabled stage 0, modulate it with the diffuse. */
typedef struct { DWORD cop, ca1, ca2, aop, aa1, aa2; int fixed; } StageFix;
static void d7draw_begin(DevState *s, D3DPRIMITIVETYPE t, DWORD fvf, UINT n, StageFix *f)
{
    IDirect3DDevice9 *d = s->dev;
    f->fixed = 0;
    IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_COLOROP, &f->cop);
    IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAOP, &f->aop);
    static int logged;
    if (logged < 8) {
        logged++;
        DWORD ab = 0, sb = 0, db = 0, at = 0;
        IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHABLENDENABLE, &ab);
        IDirect3DDevice9_GetRenderState(d, D3DRS_SRCBLEND, &sb);
        IDirect3DDevice9_GetRenderState(d, D3DRS_DESTBLEND, &db);
        IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHATESTENABLE, &at);
        d9log("d3d7 draw: prim %d fvf %08lx n %u tex %p colorop %lu alphaop %lu blend %lu (%lu,%lu) atest %lu",
              t, fvf, n, s->d7tex, f->cop, f->aop, ab, sb, db, at);
    }
    if (s->d7tex && (f->cop == D3DTOP_DISABLE || f->cop == D3DTOP_SELECTARG2)) {
        IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_COLORARG1, &f->ca1);
        IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_COLORARG2, &f->ca2);
        IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAARG1, &f->aa1);
        IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAARG2, &f->aa2);
        IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        f->fixed = 1;
    }
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(d))) s->in_scene = 1;
    IDirect3DDevice9_SetFVF(d, fvf & ~0x20u);
}
static void d7draw_end(DevState *s, StageFix *f)
{
    if (!f->fixed) return;
    IDirect3DDevice9 *d = s->dev;
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLOROP, f->cop);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG1, f->ca1);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_COLORARG2, f->ca2);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAOP, f->aop);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAARG1, f->aa1);
    IDirect3DDevice9_SetTextureStageState(d, 0, D3DTSS_ALPHAARG2, f->aa2);
}

/* debug (ctl "probe"): a d3d7 draw's vertices, the states it meets, and a dump of its texture */
extern int g_probe;
void surf_dump(Surf *s, const char *path);
static void probe_d7draw(DevState *s, DWORD fvf, const void *v, DWORD n)
{
    IDirect3DDevice9 *d = s->dev;
    const DWORD stride = fvf_stride(fvf);
    for (DWORD i = 0; i < n && i < 8; i++) {
        const float *f = (const float *)((const uint8_t *)v + i * stride);
        if (fvf == 0x1c4) d9log("probe: d7 v%lu xyz %.1f,%.1f,%.4f rhw %.4f col %08lx spec %08lx uv %.4f,%.4f", i, f[0], f[1], f[2], f[3],
                                (unsigned long)((const DWORD *)f)[4], (unsigned long)((const DWORD *)f)[5], f[6], f[7]);
        else d9log("probe: d7 v%lu fvf %08lx xyz %.1f,%.1f,%.4f", i, fvf, f[0], f[1], f[2]);
    }
    DWORD ze = 0, zf = 0, zw = 0, cull = 0, af = 0, ar = 0, sc = 0, fog = 0, lit = 0, cw = 0, srgb = 0;
    IDirect3DDevice9_GetRenderState(d, D3DRS_ZENABLE, &ze); IDirect3DDevice9_GetRenderState(d, D3DRS_ZFUNC, &zf);
    IDirect3DDevice9_GetRenderState(d, D3DRS_ZWRITEENABLE, &zw); IDirect3DDevice9_GetRenderState(d, D3DRS_CULLMODE, &cull);
    IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHAFUNC, &af); IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHAREF, &ar);
    IDirect3DDevice9_GetRenderState(d, D3DRS_SCISSORTESTENABLE, &sc); IDirect3DDevice9_GetRenderState(d, D3DRS_FOGENABLE, &fog);
    IDirect3DDevice9_GetRenderState(d, D3DRS_LIGHTING, &lit); IDirect3DDevice9_GetRenderState(d, D3DRS_COLORWRITEENABLE, &cw);
    IDirect3DDevice9_GetRenderState(d, D3DRS_SRGBWRITEENABLE, &srgb);
    D3DVIEWPORT9 vp = {0};
    IDirect3DDevice9_GetViewport(d, &vp);
    DWORD ca1 = 0, ca2 = 0, aa1 = 0, aa2 = 0, cop1 = 0;
    IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_COLORARG1, &ca1); IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_COLORARG2, &ca2);
    IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAARG1, &aa1); IDirect3DDevice9_GetTextureStageState(d, 0, D3DTSS_ALPHAARG2, &aa2);
    IDirect3DDevice9_GetTextureStageState(d, 1, D3DTSS_COLOROP, &cop1);
    d9log("probe: d7 states z %lu func %lu write %lu cull %lu afunc %lu aref %lu scissor %lu fog %lu light %lu cwrite %lx | "
          "viewport %lu,%lu %lux%lu z %.2f..%.2f | args c %lu,%lu a %lu,%lu stage1 colorop %lu | in scene %d",
          ze, zf, zw, cull, af, ar, sc, fog, lit, cw, vp.X, vp.Y, vp.Width, vp.Height, vp.MinZ, vp.MaxZ,
          ca1, ca2, aa1, aa2, cop1, s->in_scene);
    (void)srgb;
    FakeCom *tc = s->d7tex_com[0];
    if (!tc) return;
    Surf *sf = (Surf *)tc->owner;
    static void *dumped[8]; static int nd;
    d9log("probe: d7 texture surf %p %ux%u fmt %u ck %d", (void *)sf, sf->desc.width, sf->desc.height, sf->desc.fmt, sf->has_ck);
    for (int i = 0; i < nd; i++) if (dumped[i] == sf) return;
    if (nd >= 8) return;
    char dir[MAX_PATH], path[MAX_PATH + 32];
    DWORD k = GetEnvironmentVariableA("D9R_CTL", dir, sizeof dir);
    if (!k || k >= sizeof dir) return;
    char *sl = strrchr(dir, '\\'); if (sl) *sl = 0;
    snprintf(path, sizeof path, "%s\\d7tex-%p.bmp", dir, (void *)sf);
    surf_dump(sf, path);
    dumped[nd++] = sf;
    d9log("probe: dumped %s", path);
}

static UINT fvf_stride(DWORD fvf);
/* XYZRHW positions are already in back-buffer pixels, and the viewport does not move them. A smaller or
 * larger draw target needs those pixels scaled. The engine's buffer is left alone. */
static void *scale_rhw(DevState *s, DWORD fvf, void *v, UINT n)
{
    if (!v || !n || (fvf & 0x0e) != 0x04 || !s->ms_rt || !s->bbw || !s->bbh) return v;
    unsigned tw, th;
    rs_size(s, &tw, &th);
    if (tw == s->bbw && th == s->bbh) return v;
    UINT stride = fvf_stride(fvf);
    if (stride < 8) return v;
    static uint8_t *buf;
    static UINT cap;
    UINT bytes = stride * n;
    if (bytes > cap) {
        uint8_t *q = (uint8_t *)realloc(buf, bytes);
        if (!q) return v;
        buf = q;
        cap = bytes;
    }
    memcpy(buf, v, bytes);
    float sx = (float)tw / (float)s->bbw, sy = (float)th / (float)s->bbh;
    for (UINT i = 0; i < n; i++) {
        float *p = (float *)(buf + (size_t)i * stride);
        p[0] *= sx;
        p[1] *= sy;
    }
    return buf;
}

HRESULT WINAPI COMM(d3d7, 25)(void *self, D3DPRIMITIVETYPE t, DWORD fvf, void *v, DWORD n, DWORD flags)   /* DrawPrimitive */
{
    SEEN(2, 25);
    DevState *s = DS(self); NODEV(s);
    UINT p = prims(t, n);
    if (!p) return 0;
    EnterCriticalSection(&g_ras.cs);
    StageFix f;
    d7draw_begin(s, t, fvf, n, &f);
    if (g_probe) probe_d7draw(s, fvf, v, n);
    ms_gpu(s);
    v = scale_rhw(s, fvf, v, n);
    HRESULT hr = IDirect3DDevice9_DrawPrimitiveUP(s->dev, t, p, v, fvf_stride(fvf));
    d7draw_end(s, &f);
    LeaveCriticalSection(&g_ras.cs);
    return hr;
}
HRESULT WINAPI COMM(d3d7, 26)(void *self, D3DPRIMITIVETYPE t, DWORD fvf, void *v, DWORD nv, WORD *idx, DWORD ni, DWORD flags)
{
    SEEN(2, 26);
    DevState *s = DS(self); NODEV(s);
    UINT p = prims(t, ni);
    if (!p) return 0;
    EnterCriticalSection(&g_ras.cs);
    StageFix f;
    d7draw_begin(s, t, fvf, nv, &f);
    ms_gpu(s);
    v = scale_rhw(s, fvf, v, nv);
    HRESULT hr = IDirect3DDevice9_DrawIndexedPrimitiveUP(s->dev, t, 0, nv, p, idx, D3DFMT_INDEX16, v, fvf_stride(fvf));
    d7draw_end(s, &f);
    LeaveCriticalSection(&g_ras.cs);
    return hr;
}

/* ---------------------------------------------------------------- less used methods
 * Neither dreXmod nor the game calls these (dreXmod reaches only the methods above: see
 * analysis/fidelity.md), but they are cheap to answer correctly for other mods. Methods that would need
 * objects we don't have (clippers, palettes, vertex buffers, overlays, state blocks) stay defaults. */
#define DDERR(n) ((HRESULT)(0x88760000u + (n)))
#define DDERR_ALREADYINITIALIZED DDERR(5)
#define DDERR_NOCLIPPERATTACHED DDERR(205)
#define DDERR_NOPALETTEATTACHED DDERR(209)
#define DDERR_NOTFOUND DDERR(255)

static Surf *screen_front(Screen *sc)
{
    for (int i = 0; i < MAX_SCREENS; i++)
        if (g_ras.st[i].front && g_ras.st[i].front->screen == sc) return g_ras.st[i].front;
    return NULL;
}
static DevState *screen_dev(Screen *sc)
{
    for (int i = 0; i < MAX_SCREENS; i++)
        if (g_ras.st[i].dev && g_ras.st[i].front && g_ras.st[i].front->screen == sc) return &g_ras.st[i];
    return NULL;
}

/* FlipToGDISurface: the game calls it (0x697682) before it shows a GDI child window over a fullscreen
 * screen. Our device is a windowed swap chain in a borderless window, so GDI windows are already
 * visible over it; the last presented frame stays on screen underneath. */
HRESULT WINAPI COMM(dd7, 10)(void *self) { SEEN(0, 10); return 0; }
HRESULT WINAPI COMM(dd7, 3)(void *self) { SEEN(0, 3); return 0; }                    /* Compact */
HRESULT WINAPI COMM(dd7, 18)(void *self, void *guid) { SEEN(0, 18); return DDERR_ALREADYINITIALIZED; }
HRESULT WINAPI COMM(dd7, 19)(void *self) { SEEN(0, 19); return 0; }                  /* RestoreDisplayMode: the engine owns modes */
HRESULT WINAPI COMM(dd7, 20)(void *self, HWND w, DWORD flags) { SEEN(0, 20); return 0; }   /* SetCooperativeLevel */
HRESULT WINAPI COMM(dd7, 22)(void *self, DWORD flags, HANDLE ev) { SEEN(0, 22); return 0; } /* WaitForVerticalBlank */
HRESULT WINAPI COMM(dd7, 16)(void *self, DWORD *line)                                  /* GetScanLine */
{
    SEEN(0, 16);
    DevState *s = screen_dev(OWN(Screen *));
    D3DRASTER_STATUS rs = {0};
    if (s && SUCCEEDED(IDirect3DDevice9_GetRasterStatus(s->dev, 0, &rs)) && !rs.InVBlank) { if (line) *line = rs.ScanLine; return 0; }
    if (line) *line = 0;
    return DDERR(537);                            /* DDERR_VERTICALBLANKINPROGRESS */
}
HRESULT WINAPI COMM(dd7, 17)(void *self, BOOL *vb)                                     /* GetVerticalBlankStatus */
{
    SEEN(0, 17);
    DevState *s = screen_dev(OWN(Screen *));
    D3DRASTER_STATUS rs = {0};
    if (vb) *vb = s && SUCCEEDED(IDirect3DDevice9_GetRasterStatus(s->dev, 0, &rs)) ? rs.InVBlank : TRUE;
    return 0;
}
HRESULT WINAPI COMM(dd7, 13)(void *self, DWORD *n, DWORD *codes) { SEEN(0, 13); if (n) *n = 0; return 0; }   /* GetFourCCCodes */
HRESULT WINAPI COMM(dd7, 14)(void *self, FakeCom **out)                                 /* GetGDISurface */
{
    SEEN(0, 14);
    Surf *f = screen_front(OWN(Screen *));
    if (!out) return E_FAIL_;
    *out = f ? f->dds : NULL;
    if (!f) return DDERR_NOTFOUND;
    COMM(dds7, 1)(f->dds);
    return 0;
}
HRESULT WINAPI COMM(dd7, 24)(void *self, HDC dc, FakeCom **out) { SEEN(0, 24); if (out) *out = NULL; return DDERR_NOTFOUND; }  /* GetSurfaceFromDC */

/* GetCaps(driver, hel): DDCAPS (DX7 size 0x17c), filled as a hardware 3D device with blits and colour keys */
HRESULT WINAPI COMM(dd7, 11)(void *self, DWORD *drv, DWORD *hel)
{
    SEEN(0, 11);
    DWORD *c[2] = {drv, hel};
    for (int k = 0; k < 2; k++) {
        DWORD *p = c[k];
        if (!p) continue;
        DWORD size = p[0] && p[0] <= 0x17c ? p[0] : 0x17c;
        memset(p, 0, size);
        p[0] = size;
        p[1] = 0x1 | 0x40 | 0x200 | 0x400000 | 0x4000000;  /* 3D, BLT, BLTSTRETCH, COLORKEY, BLTCOLORFILL */
        p[2] = 0x80000 | 0x200;                         /* CANRENDERWINDOWED, NO2DDURING3DSCENE */
        p[3] = 0x200;                                   /* CKEY SRCBLT */
        if (size > 0x34) p[0x34 / 4] = 0x400 | 0x200 | 0x100;   /* z depths 16, 24, 32 */
        if (size > 0x3c) { p[0x38 / 4] = 256u << 20; p[0x3c / 4] = 256u << 20; }
        if (size > 0x16c) p[0x16c / 4] = 0x1000 | 0x2000 | 0x4000 | 0x200 | 0x800 | 0x8000 | 0x40;   /* ddsCaps */
    }
    return 0;
}

/* EnumDisplayModes(flags, filter, ctx, cb): the screen's mode list */
HRESULT WINAPI COMM(dd7, 8)(void *self, DWORD flags, DDSD2 *filter, void *ctx, HRESULT (WINAPI *cb)(DDSD2 *, void *))
{
    SEEN(0, 8);
    Screen *sc = OWN(Screen *);
    if (!cb) return E_FAIL_;
    for (uint32_t i = 0; i < sc->nmodes; i++) {
        const GEVideoMode *m = &sc->modes[i];
        if (filter && (filter->flags & DDSD_WIDTH) && filter->width != m->width) continue;
        if (filter && (filter->flags & DDSD_HEIGHT) && filter->height != m->height) continue;
        DDSD2 d = {0};
        d.size = sizeof d;
        d.flags = DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        d.width = m->width; d.height = m->height; d.pitch = m->width * (m->bpp / 8);
        d.refresh_or_mips = m->refresh;
        fmt_pf(m->fmt, (uint32_t *)d.pf);
        if (cb(&d, ctx) == 0) break;
    }
    return 0;
}

/* GetDeviceIdentifier(DDDEVICEIDENTIFIER2*, flags) from the D3D9 adapter identifier */
HRESULT WINAPI COMM(dd7, 27)(void *self, uint8_t *id, DWORD flags)
{
    SEEN(0, 27);
    Screen *sc = OWN(Screen *);
    D3DADAPTER_IDENTIFIER9 ai;
    if (!id || !g_ras.d3d || FAILED(IDirect3D9_GetAdapterIdentifier(g_ras.d3d, sc->adapter, 0, &ai))) return E_FAIL_;
    memset(id, 0, 0x438);
    memcpy(id, ai.Driver, 512);
    memcpy(id + 512, ai.Description, 512);
    memcpy(id + 1024, &ai.DriverVersion, 8);
    memcpy(id + 1032, &ai.VendorId, 16);           /* vendor, device, subsys, revision */
    memcpy(id + 1048, &ai.DeviceIdentifier, 16);
    memcpy(id + 1064, &ai.WHQLLevel, 4);
    return 0;
}

/* IDirectDrawSurface7 */
HRESULT WINAPI COMM(dds7, 12)(void *self, DWORD *caps, FakeCom **out)                  /* GetAttachedSurface */
{
    SEEN(1, 12);
    Surf *s = SV(self);
    if (!out) return E_FAIL_;
    *out = NULL;
    Surf *a = s->attached;
    if (!a || !a->dds) return DDERR_NOTFOUND;
    if (caps && caps[0] && !(caps_of(a) & caps[0] & (0x4 | 0x400000 | 0x1000 | 0x20000))) return DDERR_NOTFOUND;
    *out = a->dds;
    COMM(dds7, 1)(a->dds);
    return 0;
}
HRESULT WINAPI COMM(dds7, 9)(void *self, void *ctx, HRESULT (WINAPI *cb)(FakeCom *, DDSD2 *, void *))   /* EnumAttachedSurfaces */
{
    SEEN(1, 9);
    Surf *a = SV(self)->attached;
    if (!cb) return E_FAIL_;
    if (a && a->dds) {
        DDSD2 d = {0};
        d.size = sizeof d;
        fill_desc(a, &d);
        COMM(dds7, 1)(a->dds);
        cb(a->dds, &d, ctx);
    }
    return 0;
}
HRESULT WINAPI COMM(dds7, 13)(void *self, DWORD flags) { SEEN(1, 13); return 0; }      /* GetBltStatus: blits are synchronous */
HRESULT WINAPI COMM(dds7, 18)(void *self, DWORD flags) { SEEN(1, 18); return 0; }      /* GetFlipStatus */
HRESULT WINAPI COMM(dds7, 15)(void *self, void **c) { SEEN(1, 15); if (c) *c = NULL; return DDERR_NOCLIPPERATTACHED; }
HRESULT WINAPI COMM(dds7, 20)(void *self, void **p) { SEEN(1, 20); if (p) *p = NULL; return DDERR_NOPALETTEATTACHED; }
HRESULT WINAPI COMM(dds7, 23)(void *self, void *dd, DDSD2 *d) { SEEN(1, 23); return DDERR_ALREADYINITIALIZED; }
HRESULT WINAPI COMM(dds7, 36)(void *self, void **dd)                                   /* GetDDInterface */
{
    SEEN(1, 36);
    Surf *s = SV(self);
    if (!dd) return E_FAIL_;
    *dd = s->screen ? (void *)s->screen->ddraw : NULL;
    return *dd ? 0 : E_FAIL_;
}
HRESULT WINAPI COMM(dds7, 37)(void *self, DWORD f) { SEEN(1, 37); return 0; }          /* PageLock */
HRESULT WINAPI COMM(dds7, 38)(void *self, DWORD f) { SEEN(1, 38); return 0; }          /* PageUnlock */
static volatile LONG g_uniq = 1;
HRESULT WINAPI COMM(dds7, 43)(void *self, DWORD *v) { SEEN(1, 43); if (v) *v = (DWORD)g_uniq; return 0; }   /* GetUniquenessValue */
HRESULT WINAPI COMM(dds7, 44)(void *self) { SEEN(1, 44); InterlockedIncrement(&g_uniq); return 0; }
HRESULT WINAPI COMM(dds7, 45)(void *self, DWORD p) { SEEN(1, 45); return 0; }          /* SetPriority: managed pool decides */
HRESULT WINAPI COMM(dds7, 46)(void *self, DWORD *p) { SEEN(1, 46); if (p) *p = 0; return 0; }
HRESULT WINAPI COMM(dds7, 47)(void *self, DWORD lod)                                   /* SetLOD */
{
    SEEN(1, 47);
    Surf *s = SV(self);
    if (s->tex) IDirect3DTexture9_SetLOD(s->tex, lod);
    return 0;
}
HRESULT WINAPI COMM(dds7, 48)(void *self, DWORD *lod)
{
    SEEN(1, 48);
    Surf *s = SV(self);
    if (lod) *lod = s->tex ? IDirect3DTexture9_GetLOD(s->tex) : 0;
    return 0;
}

/* IDirect3DDevice7 */
static void *iid_tnlhal(void)
{
    static const uint8_t g[16] = {0x78, 0x9e, 0x04, 0xf5, 0x61, 0x48, 0xd2, 0x11, 0xa4, 0x07, 0x00, 0xa0, 0xc9, 0x06, 0x29, 0xa8};
    return (void *)g;
}
static void primcaps(DWORD *p, const D3DCAPS9 *c)
{
    p[0] = 0x38; p[1] = c->PrimitiveMiscCaps; p[2] = c->RasterCaps; p[3] = c->ZCmpCaps;
    p[4] = c->SrcBlendCaps; p[5] = c->DestBlendCaps; p[6] = c->AlphaCmpCaps; p[7] = c->ShadeCaps;
    p[8] = c->TextureCaps; p[9] = c->TextureFilterCaps; p[10] = 0; p[11] = c->TextureAddressCaps;
    p[12] = p[13] = 0;
}
/* GetCaps(D3DDEVICEDESC7*, 0xec bytes) from the D3D9 caps */
HRESULT WINAPI COMM(d3d7, 3)(void *self, uint8_t *d)
{
    SEEN(2, 3);
    DevState *s = DS(self);
    D3DCAPS9 c;
    if (!d) return E_FAIL_;
    if (!(s->dev && SUCCEEDED(IDirect3DDevice9_GetDeviceCaps(s->dev, &c))) &&
        !(g_ras.d3d && SUCCEEDED(IDirect3D9_GetDeviceCaps(g_ras.d3d, 0, D3DDEVTYPE_HAL, &c)))) return E_FAIL_;
    memset(d, 0, 0xec);
    DWORD *w = (DWORD *)d;
    w[0] = c.DevCaps;
    primcaps((DWORD *)(d + 4), &c);
    primcaps((DWORD *)(d + 0x3c), &c);
    w[0x74 / 4] = 0x400 | 0x100;                  /* render depths 16, 32 */
    w[0x78 / 4] = 0x400 | 0x200 | 0x100;          /* z depths */
    w[0x7c / 4] = 1; w[0x80 / 4] = 1;
    w[0x84 / 4] = c.MaxTextureWidth; w[0x88 / 4] = c.MaxTextureHeight;
    w[0x8c / 4] = c.MaxTextureRepeat; w[0x90 / 4] = c.MaxTextureAspectRatio; w[0x94 / 4] = c.MaxAnisotropy;
    memcpy(d + 0x98, &c.GuardBandLeft, 16);       /* left, top, right, bottom */
    memcpy(d + 0xa8, &c.ExtentsAdjust, 4);
    w[0xac / 4] = c.StencilCaps; w[0xb0 / 4] = c.FVFCaps; w[0xb4 / 4] = c.TextureOpCaps;
    *(WORD *)(d + 0xb8) = (WORD)c.MaxTextureBlendStages;
    *(WORD *)(d + 0xba) = (WORD)c.MaxSimultaneousTextures;
    w[0xbc / 4] = c.MaxActiveLights;
    memcpy(d + 0xc0, &c.MaxVertexW, 4);
    memcpy(d + 0xc4, iid_tnlhal(), 16);
    *(WORD *)(d + 0xd4) = (WORD)c.MaxUserClipPlanes;
    *(WORD *)(d + 0xd6) = (WORD)c.MaxVertexBlendMatrices;
    w[0xd8 / 4] = c.VertexProcessingCaps;
    return 0;
}
HRESULT WINAPI COMM(d3d7, 9)(void *self, FakeCom **out)                                /* GetRenderTarget */
{
    SEEN(2, 9);
    DevState *s = DS(self);
    if (!out) return E_FAIL_;
    *out = s->back ? s->back->dds : NULL;
    if (!*out) return E_FAIL_;
    COMM(dds7, 1)(*out);
    return 0;
}
HRESULT WINAPI COMM(d3d7, 14)(void *self, DWORD t, const D3DMATRIX *m)                 /* MultiplyTransform */
{
    SEEN(2, 14);
    DevState *s = DS(self); NODEV(s);
    s->mode2d = s->mode3d = 0;
    return IDirect3DDevice9_MultiplyTransform(s->dev, xf7(t), m);
}
HRESULT WINAPI COMM(d3d7, 24)(void *self, FakeCom *tex) { SEEN(2, 24); return 0; }    /* PreLoad: managed pool */
HRESULT WINAPI COMM(d3d7, 27)(void *self, void *cs) { SEEN(2, 27); return 0; }        /* SetClipStatus */
HRESULT WINAPI COMM(d3d7, 28)(void *self, DWORD *cs)                                   /* GetClipStatus: D3DCLIPSTATUS, 0x1c bytes */
{
    SEEN(2, 28);
    if (cs) memset(cs, 0, 0x1c);
    return 0;
}
HRESULT WINAPI COMM(d3d7, 34)(void *self, DWORD stage, FakeCom **out)                  /* GetTexture */
{
    SEEN(2, 34);
    DevState *s = DS(self);
    if (!out) return E_FAIL_;
    *out = stage < 2 ? (FakeCom *)s->d7tex_com[stage] : NULL;
    if (*out) COMM(dds7, 1)(*out);
    return 0;
}
HRESULT WINAPI COMM(d3d7, 46)(void *self, DWORD i, const float *pl) { SEEN(2, 46); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_SetClipPlane(s->dev, i, pl); }
HRESULT WINAPI COMM(d3d7, 47)(void *self, DWORD i, float *pl) { SEEN(2, 47); DevState *s = DS(self); NODEV(s); return IDirect3DDevice9_GetClipPlane(s->dev, i, pl); }
HRESULT WINAPI COMM(d3d7, 48)(void *self, DWORD id, void *info, DWORD size) { SEEN(2, 48); return 1; }   /* GetInfo: S_FALSE like retail D3D7 */

/* ---------------------------------------------------------------- hook-up */
void d7compat_screen_added(Ras *r, unsigned long id, Screen *sc)
{
    if (id >= MAX_SCREENS) return;
    D7ScreenState *d = &r->d7[id];
    memset(d, 0, sizeof *d);
    d->screen = sc;
    d->ddraw = sc->ddraw;
    d->mode3d = 1;
    r->d7dev[id] = (FakeCom){d3d7_vtbl, &r->st[id]};
    r->d7_ptrs[id] = d;
    r->d7_first = r->d7_ptrs;
    if (!r->d7_last || r->d7_last < r->d7_ptrs + id + 1) r->d7_last = r->d7_ptrs + id + 1;
    r->d7_end = r->d7_ptrs + MAX_SCREENS;
}

void d7compat_device(Ras *r, unsigned long id)
{
    if (id >= MAX_SCREENS) return;
    D7ScreenState *d = &r->d7[id];
    d->device = r->st[id].dev ? &r->d7dev[id] : NULL;
    d->vpx = d->vpy = 0;                          /* DX7 ActivateTheScreen 0x1000fedd: {0, 0, w, h, 0, 1} */
    d->rtw = r->st[id].bbw; d->rth = r->st[id].bbh;
    d->vpminz = 0.0f; d->vpmaxz = 1.0f;
}
