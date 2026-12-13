/* Surfaces.
 *
 * SK_MEM surfaces (offscreen, system memory, textures, mip levels) keep their pixels in a DIB
 * section in the engine's pixel format, so Lock() hands out memory directly and GDI text works.
 * When one is used on the GPU (as a texture or a blit source) it is uploaded to an A8R8G8B8
 * texture (DXT1 stays DXT1), with colour-keyed pixels given alpha 0.
 * SK_BACK wraps the device back buffer; SK_FRONT and SK_ZBUF are placeholders.
 */
#include "d9r.h"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

typedef struct { int bpp; uint32_t r, g, b, a; D3DFORMAT d3d; } Fmt;
/* the DX7 renderer's pixel format table (DDPIXELFORMAT masks), index = GESurfDesc.fmt */
static const Fmt FMT[12] = {
    {32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000, D3DFMT_A8R8G8B8},
    {32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0,          D3DFMT_X8R8G8B8},
    {16, 0x0f00, 0x00f0, 0x000f, 0xf000, D3DFMT_A4R4G4B4},
    {16, 0x7c00, 0x03e0, 0x001f, 0x8000, D3DFMT_A1R5G5B5},
    {16, 0xf800, 0x07c0, 0x003e, 0x0001, D3DFMT_UNKNOWN},   /* R5G5B5A1: converted */
    {16, 0x7c00, 0x03e0, 0x001f, 0,      D3DFMT_X1R5G5B5},
    {16, 0xf800, 0x07c0, 0x003e, 0,      D3DFMT_UNKNOWN},   /* R5G5B5X1: converted */
    {16, 0xf800, 0x07e0, 0x001f, 0,      D3DFMT_R5G6B5},
    {4, 0, 0, 0, 0, D3DFMT_DXT1},
    {32, 0, 0, 0, 0, D3DFMT_D32}, {24, 0, 0, 0, 0, D3DFMT_D24X8}, {16, 0, 0, 0, 0, D3DFMT_D16},
};

static const Fmt *fmtof(uint32_t f) { return f < 12 ? &FMT[f] : &FMT[1]; }

/* a channel to 8 bits by repeating its bits (5-bit 28 -> 231, not the rounded 230). DX7 keeps 16-bit textures
   16-bit and the GPU expands them this way: the Scenario Editor's 565 panel under DX7 is bit-replicated. */
static inline uint32_t expand(uint32_t px, uint32_t mask)
{
    if (!mask) return 255;
    int shift = __builtin_ctz(mask), n = __builtin_popcount(mask);
    uint32_t v = (px & mask) >> shift;
    if (n >= 8) return v >> (n - 8);
    uint32_t out = v << (8 - n);
    for (int k = n; k < 8; k += n) out |= out >> n;
    return out;
}
static inline uint32_t to_argb(const Fmt *f, uint32_t px)
{
    return expand(px, f->a) << 24 | expand(px, f->r) << 16 | expand(px, f->g) << 8 | expand(px, f->b);
}
static inline uint32_t squeeze(uint32_t c8, uint32_t mask)
{
    if (!mask) return 0;
    int shift = __builtin_ctz(mask);
    uint32_t max = mask >> shift;
    return ((c8 * max + 127) / 255) << shift;
}
static inline uint32_t from_argb(const Fmt *f, uint32_t c)
{
    return squeeze(c >> 24, f->a) | squeeze((c >> 16) & 255, f->r) | squeeze((c >> 8) & 255, f->g) | squeeze(c & 255, f->b);
}
/* 16-bit format -> A8R8G8B8, one table per format, built on first use */
static const uint32_t *fmt_lut(uint32_t fmt)
{
    static uint32_t *tables[12];
    if (fmt >= 12 || FMT[fmt].bpp != 16) fmt = 7;
    if (!tables[fmt]) {
        uint32_t *t = malloc(65536 * 4);
        for (uint32_t i = 0; i < 65536; i++) t[i] = to_argb(&FMT[fmt], i);
        tables[fmt] = t;
    }
    return tables[fmt];
}

static inline uint32_t getpx(const uint8_t *row, int x, int bpp)
{
    return bpp == 32 ? ((const uint32_t *)row)[x] : ((const uint16_t *)row)[x];
}
static inline void putpx(uint8_t *row, int x, int bpp, uint32_t v)
{
    if (bpp == 32) ((uint32_t *)row)[x] = v; else ((uint16_t *)row)[x] = (uint16_t)v;
}

uint32_t fmt_pack(uint32_t fmt, const GEColor *c, float a) { return E.PackColor(fmt, c, a); }

/* format index for a DDPIXELFORMAT (RGB masks or DXT1), -1 if none of ours matches */
int fmt_from_pf(const uint32_t pf[8])
{
    if (pf[1] & 4) return pf[2] == 0x31545844 ? 8 : -1;
    for (int i = 0; i < 8; i++) {
        const Fmt *f = &FMT[i];
        if ((uint32_t)f->bpp == pf[3] && f->r == pf[4] && f->g == pf[5] && f->b == pf[6] &&
            f->a == ((pf[1] & 1) ? pf[7] : 0)) return i;
    }
    return -1;
}

/* DDPIXELFORMAT for a format index (for the DirectDraw stand-ins in com.c) */
void fmt_pf(uint32_t fmt, uint32_t pf[8])
{
    const Fmt *f = fmtof(fmt);
    memset(pf, 0, 32);
    pf[0] = 32;
    if (fmt == 8) { pf[1] = 4; pf[2] = 0x31545844; return; }            /* DDPF_FOURCC 'DXT1' */
    if (fmt >= 9) { pf[1] = 0x400; pf[3] = f->bpp; pf[5] = fmt == 11 ? 0xffff : 0xffffff; return; }   /* DDPF_ZBUFFER */
    pf[1] = 0x40 | (f->a ? 1 : 0);                                        /* DDPF_RGB | ALPHAPIXELS */
    pf[3] = f->bpp; pf[4] = f->r; pf[5] = f->g; pf[6] = f->b; pf[7] = f->a;
}

static void sync_cpu_(Surf *s, int line);
#define sync_cpu(s) sync_cpu_((s), __LINE__)
static int g_via_line;                             /* caller of view_of/cpu_blit, for the read-back log */
static void rt_unlink(Surf *s);
static void surf_free(Surf *s);

/* ---------------------------------------------------------------- creation */
static int alloc_cpu(Surf *s)
{
    const Fmt *f = fmtof(s->desc.fmt);
    uint32_t w = s->desc.width ? s->desc.width : 1, h = s->desc.height ? s->desc.height : 1;
    if (s->desc.fmt == 8) {                       /* DXT1: plain memory, 8 bytes per 4x4 block */
        s->pitch = ((w + 3) / 4) * 8;
        s->bits = calloc(1, s->pitch * ((h + 3) / 4));
        s->bpp = 4;
        return s->bits != NULL;
    }
    if (s->desc.fmt >= 9) { s->bpp = f->bpp; return 1; }   /* depth formats: no CPU copy */
    struct { BITMAPINFOHEADER h; DWORD masks[3]; } bi = {0};
    bi.h.biSize = sizeof bi.h;
    bi.h.biWidth = w;
    bi.h.biHeight = -(LONG)h;                     /* top-down */
    bi.h.biPlanes = 1;
    bi.h.biBitCount = f->bpp;
    /* The DC's bitmap must look like the one DX7's surfaces hand out: under D7VK, GetDC comes from
     * D3DKMTCreateDCFromMemory, which makes A8R8G8B8/X8R8G8B8 a 32-bit BI_RGB DIB and 16-bit formats
     * BI_BITFIELDS. It matters for GDI+: dreXmod draws the hotkey letters into the icon textures with
     * GdipCreateFromHDC, and gdiplus alpha-blends (keeping the box opaque) only into a 32-bit BI_RGB
     * DIB; with BI_BITFIELDS it falls back to GDI, which writes alpha 0 and the box became a hole. */
    if (f->bpp == 32 && f->r == 0x00ff0000 && f->g == 0x0000ff00 && f->b == 0x000000ff)
        bi.h.biCompression = BI_RGB;
    else {
        bi.h.biCompression = BI_BITFIELDS;
        bi.masks[0] = f->r; bi.masks[1] = f->g; bi.masks[2] = f->b;
    }
    void *bits = NULL;
    s->dib = CreateDIBSection(NULL, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!s->dib) {                                /* fall back to plain memory (no GDI) */
        s->pitch = (w * f->bpp / 8 + 3) & ~3u;
        s->bits = calloc(1, s->pitch * h);
    } else {
        s->bits = bits;
        s->pitch = (w * f->bpp / 8 + 3) & ~3u;
    }
    s->bpp = f->bpp;
    return s->bits != NULL;
}

Surf *surf_new(Screen *scr, const GESurfDesc *d, SurfKind kind)
{
    Surf *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    s->base.vt = srf_vtbl;
    s->base.refcount = 1;
    s->ck = (GEColor){1.0f, 1.0f, 1.0f};          /* DX7Surface ctor 0x1000ed72: transparency colour starts white (no key set) */
    s->desc = *d;
    if (d->colorkey) s->has_ck = 1;               /* DX7 CreateSurface 0x1000d82c: DDSD_CKSRCBLT with a zeroed key, so black
                                                     is keyed out until SetTransparencyColor (which still reports white) */
    s->screen = scr;
    s->kind = kind;
    s->dirty = 1;
    s->dds_obj = (FakeCom){dds7_vtbl, s};
    s->dds = &s->dds_obj;
    if (kind == SK_MEM && !alloc_cpu(s)) { free(s); return NULL; }
    return s;
}

void surf_release_gpu(Surf *s)
{
    if (s->tex) { IDirect3DTexture9_Release(s->tex); s->tex = NULL; }
    s->dirty = 1;
}

void surf_destroy(Surf *s);
static void surf_free(Surf *s)
{
    if (s->rt) rt_unlink(s);
    for (int i = 0; i < MAX_SCREENS; i++)         /* IDirect3DDevice7::GetTexture must not hand it out */
        for (int k = 0; k < 2; k++)
            if (g_ras.st[i].d7tex_com[k] == (void *)&s->dds_obj) g_ras.st[i].d7tex_com[k] = NULL;
    if (s->attached && s->attached->parent == (s->parent ? s->parent : s)) {
        Surf *a = s->attached;
        s->attached = NULL;
        surf_free(a);                             /* mip levels belong to their chain */
    }
    surf_release_gpu(s);
    if (s->dc) { SelectObject(s->dc, s->dc_old); DeleteDC(s->dc); }
    if (s->dib) DeleteObject(s->dib);
    else if (s->bits && s->kind == SK_MEM) free(s->bits);
    if (s->d3dsurf) IDirect3DSurface9_Release(s->d3dsurf);
    free(s);
}

/* ---------------------------------------------------------------- GPU upload */
static void convert_level(Surf *lv, D3DLOCKED_RECT *lr, int to_dxt)
{
    uint32_t w = lv->desc.width ? lv->desc.width : 1, h = lv->desc.height ? lv->desc.height : 1;
    if (to_dxt) {
        uint32_t rows = (h + 3) / 4;
        for (uint32_t y = 0; y < rows; y++)
            memcpy((uint8_t *)lr->pBits + y * lr->Pitch, lv->bits + y * lv->pitch, lv->pitch);
        return;
    }
    const Fmt *f = fmtof(lv->desc.fmt);
    Surf *top = lv->parent ? lv->parent : lv;
    int ck = top->has_ck;
    uint32_t rgbmask = f->r | f->g | f->b, key = top->ckpacked & rgbmask;
    if (f->bpp == 32) {                           /* A8R8G8B8 / X8R8G8B8: no per-channel work */
        uint32_t aor = f->a ? 0 : 0xff000000;
        for (uint32_t y = 0; y < h; y++) {
            const uint32_t *src = (const uint32_t *)(lv->bits + y * lv->pitch);
            uint32_t *dst = (uint32_t *)((uint8_t *)lr->pBits + y * lr->Pitch);
            if (!ck) {
                if (!aor) memcpy(dst, src, w * 4);
                else for (uint32_t x = 0; x < w; x++) dst[x] = src[x] | aor;
            } else
                for (uint32_t x = 0; x < w; x++) {
                    uint32_t px = src[x];
                    dst[x] = (px & rgbmask) == key ? (px & 0x00ffffff) : (px | aor);
                }
        }
        return;
    }
    const uint32_t *lut = fmt_lut(lv->desc.fmt);
    for (uint32_t y = 0; y < h; y++) {
        const uint16_t *src = (const uint16_t *)(lv->bits + y * lv->pitch);
        uint32_t *dst = (uint32_t *)((uint8_t *)lr->pBits + y * lr->Pitch);
        if (!ck) for (uint32_t x = 0; x < w; x++) dst[x] = lut[src[x]];
        else for (uint32_t x = 0; x < w; x++) {
            uint32_t px = src[x], c = lut[px];
            dst[x] = (px & rgbmask) == key ? (c & 0x00ffffff) : c;
        }
    }
}

IDirect3DTexture9 *surf_texture(Surf *s, IDirect3DDevice9 *dev)
{
    Surf *top = s->parent ? s->parent : s;
    if (top->kind != SK_MEM || !top->bits || !dev) return NULL;
    if (top->gpu_valid) {
        if (!top->has_ck) return top->rt;        /* GPU copy has no colour-key alpha: only usable unkeyed */
        sync_cpu(top);
    }
    if (top->tex && !top->dirty) return top->tex;
    int levels = 1;
    for (Surf *l = top->attached; l && l->parent == top; l = l->attached) levels++;
    int dxt = top->desc.fmt == 8;
    uint32_t w = top->desc.width ? top->desc.width : 1, h = top->desc.height ? top->desc.height : 1;
    if (!top->tex) {
        HRESULT hr = IDirect3DDevice9_CreateTexture(dev, w, h, levels, 0, dxt ? D3DFMT_DXT1 : D3DFMT_A8R8G8B8,
                                                    D3DPOOL_MANAGED, &top->tex, NULL);
        if (FAILED(hr)) {
            d9log("CreateTexture %ux%u levels %d fmt %u failed %08lx", w, h, levels, top->desc.fmt, hr);
            top->tex = NULL;
            return NULL;
        }
    }
    LONGLONG t0 = prof_now();
    uint32_t px = 0;
    Surf *lv = top;
    for (int i = 0; i < levels && lv; i++, lv = lv->attached) {
        px += lv->desc.width * lv->desc.height;
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(IDirect3DTexture9_LockRect(top->tex, i, &lr, NULL, 0))) {
            convert_level(lv, &lr, dxt);
            IDirect3DTexture9_UnlockRect(top->tex, i);
        }
    }
    top->dirty = 0;
    prof_add(P_UPLOAD, t0, px);
    if (top->desc.width * top->desc.height >= 512 * 512) {
        top->big_uploads++;
        if (top->big_uploads == 30) d9log("surface %p %ux%u type %u fmt %u ck %d re-uploaded 30 times", (void *)top,
                                          top->desc.width, top->desc.height, top->desc.type, top->desc.fmt, top->has_ck);
    }
    return top->tex;
}

/* debug (ctl "probe"): write a surface's top level as it would be uploaded, colour and alpha side by side */
void surf_dump(Surf *s, const char *path)
{
    Surf *top = s->parent ? s->parent : s;
    if (!top->bits || top->desc.fmt == 8) return;
    uint32_t w = top->desc.width, h = top->desc.height;
    uint32_t *buf = malloc((size_t)w * h * 4), *out = malloc((size_t)w * 2 * h * 4);
    if (buf && out) {
        D3DLOCKED_RECT lr = {(INT)(w * 4), buf};
        convert_level(top, &lr, 0);
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t x = 0; x < w; x++) {
                uint32_t c = buf[y * w + x], a = c >> 24;
                out[y * w * 2 + x] = c | 0xff000000;
                out[y * w * 2 + w + x] = 0xff000000 | a << 16 | a << 8 | a;
            }
        HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD row = w * 2 * 4, wr;
            BITMAPFILEHEADER fh = {0x4d42, (DWORD)(sizeof fh + sizeof(BITMAPINFOHEADER) + row * h), 0, 0, sizeof fh + sizeof(BITMAPINFOHEADER)};
            BITMAPINFOHEADER ih = {sizeof ih, (LONG)(w * 2), -(LONG)h, 1, 32, BI_RGB, row * h, 0, 0, 0, 0};
            WriteFile(f, &fh, sizeof fh, &wr, NULL); WriteFile(f, &ih, sizeof ih, &wr, NULL);
            WriteFile(f, out, row * h, &wr, NULL);
            CloseHandle(f);
        }
    }
    free(buf); free(out);
}

/* after a CPU-side change: the CPU copy is now the current one (pull a pending GPU copy in first) */
static void mark_dirty(Surf *s) { if (s->gpu_valid) sync_cpu(s); (s->parent ? s->parent : s)->dirty = 1; }

/* ---------------------------------------------------------------- CPU blits */
typedef struct { uint8_t *bits; uint32_t pitch; const Fmt *f; uint32_t w, h; } View;

/* ---------------------------------------------------------------- GPU-side copies from the back buffer
 * Back buffer -> memory surface copies (the cursor save-under, every frame) are done with StretchRect into
 * a render-target texture instead of a read-back, which would stall on the GPU. The pixels are only
 * brought back to the CPU copy if something reads them there. */
static Surf *g_rt_list;

static DevState *dev_of_back(Surf *back)
{
    for (int i = 0; i < MAX_SCREENS; i++) if (g_ras.st[i].back == back && g_ras.st[i].dev) return &g_ras.st[i];
    return NULL;
}

extern int g_probe;
static void sync_cpu_(Surf *s, int line)
{
    if (!s->gpu_valid) return;
    if (g_probe) d9log("probe: read-back surface.c:%d via %d %p %ux%u", line, g_via_line, (void *)s, s->desc.width, s->desc.height);
    s->gpu_valid = 0;
    {   /* which path pulls GPU copies back (a read-back each time): logged for the perf notes */
        static int lines[8]; static unsigned counts[8];
        int k = 0, key = line * 10000 + g_via_line;
        while (k < 8 && lines[k] && lines[k] != key) k++;
        if (k < 8) {
            lines[k] = key;
            unsigned c = ++counts[k];
            if (c <= 2 || c == 100 || c == 1000 || c % 10000 == 0)
                d9log("read-back of GPU copy (surface.c:%d via %d, call %u): %p %ux%u ck %d kind %d", line, g_via_line, c,
                      (void *)s, s->desc.width, s->desc.height, s->has_ck, s->kind);
        }
    }
    DevState *ds = NULL;
    for (int i = 0; i < MAX_SCREENS; i++) if (g_ras.st[i].dev) ds = &g_ras.st[i];
    if (!ds || !s->rt || !s->bits) return;
    LONGLONG t0 = prof_now();
    IDirect3DSurface9 *rs = NULL, *sys = NULL;
    uint32_t w = s->desc.width, h = s->desc.height;
    IDirect3DTexture9_GetSurfaceLevel(s->rt, 0, &rs);
    if (rs && SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(ds->dev, w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL)) &&
        SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(ds->dev, rs, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY))) {
            const Fmt *f = fmtof(s->desc.fmt);
            for (uint32_t y = 0; y < h; y++) {
                const uint32_t *src = (const uint32_t *)((uint8_t *)lr.pBits + y * lr.Pitch);
                uint8_t *dst = s->bits + y * s->pitch;
                if (f->bpp == 32) memcpy(dst, src, w * 4);
                else for (uint32_t x = 0; x < w; x++) putpx(dst, x, 16, from_argb(f, src[x] | 0xff000000));
            }
            IDirect3DSurface9_UnlockRect(sys);
        }
    }
    if (sys) IDirect3DSurface9_Release(sys);
    if (rs) IDirect3DSurface9_Release(rs);
    s->dirty = 1;
    prof_add(P_CPUBLIT, t0, w * h);
}

/* where the game last saved a 32x32 patch of the back buffer: the area under its cursor (for the D9R_CTL hook) */
volatile LONG g_cursor_x = -1, g_cursor_y = -1;
volatile DWORD g_cursor_frame;
int g_probe;                                        /* log every copy for one frame (ctl "probe") */

static long gpu_save(Surf *back, const RECT *sr, Surf *dst, const RECT *dr)
{
    if (g_probe) d9log("probe: gpu_save %ld,%ld-%ld,%ld -> %p %ux%u", sr->left, sr->top, sr->right, sr->bottom, (void *)dst,
                       dst->desc.width, dst->desc.height);
    {   /* the cursor's save-under: 32x32, less where clipped by the screen edge */
        LONG w = sr->right - sr->left, h = sr->bottom - sr->top;
        if (w > 0 && h > 0 && w <= 32 && h <= 32 && (w == 32 || h == 32) && dst->desc.width == 32 && dst->desc.height == 32) {
            g_cursor_x = sr->left - dr->left; g_cursor_y = sr->top - dr->top; g_cursor_frame++;
        }
    }
    DevState *ds = dev_of_back(back);
    if (!ds || !back->d3dsurf || dst->parent || dst->attached || dst->desc.fmt >= 8) return GE_FAIL;
    LONG w = dr->right - dr->left, h = dr->bottom - dr->top;
    uint32_t dw = dst->desc.width, dh = dst->desc.height;
    if (w <= 0 || h <= 0 || dr->left < 0 || dr->top < 0 || dr->right > (LONG)dw || dr->bottom > (LONG)dh) return GE_FAIL;
    if (sr->right - sr->left != w || sr->bottom - sr->top != h) return GE_FAIL;
    if (sr->left < 0 || sr->top < 0 || sr->right > (LONG)ds->bbw || sr->bottom > (LONG)ds->bbh) return GE_FAIL;
    int full = w == (LONG)dw && h == (LONG)dh;
    if (!dst->rt) {
        if (FAILED(IDirect3DDevice9_CreateTexture(ds->dev, dw, dh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT,
                                                  &dst->rt, NULL))) { dst->rt = NULL; return GE_FAIL; }
        dst->rt_next = g_rt_list; g_rt_list = dst;
    }
    LONGLONG t0 = prof_now();
    IDirect3DSurface9 *rs = NULL;
    IDirect3DTexture9_GetSurfaceLevel(dst->rt, 0, &rs);
    if (rs && !full && !dst->gpu_valid) {        /* partial copy: the GPU copy must start from the CPU contents */
        IDirect3DSurface9 *sys = NULL;
        if (FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(ds->dev, dw, dh, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, NULL))) {
            IDirect3DSurface9_Release(rs); return GE_FAIL;
        }
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, 0))) {
            const Fmt *f = fmtof(dst->desc.fmt);
            for (uint32_t y = 0; y < dh; y++) {
                uint32_t *o = (uint32_t *)((uint8_t *)lr.pBits + y * lr.Pitch);
                const uint8_t *row = dst->bits + y * dst->pitch;
                for (uint32_t x = 0; x < dw; x++) o[x] = to_argb(f, getpx(row, x, f->bpp)) | 0xff000000;
            }
            IDirect3DSurface9_UnlockRect(sys);
        }
        IDirect3DDevice9_UpdateSurface(ds->dev, sys, NULL, rs, NULL);
        IDirect3DSurface9_Release(sys);
    }
    DevState *bs = ms_back_dev(back);
    if (bs) ms_read(bs);
    HRESULT hr = rs ? IDirect3DDevice9_StretchRect(ds->dev, back->d3dsurf, sr, rs, full ? NULL : dr, D3DTEXF_NONE) : E_FAIL;
    if (rs) IDirect3DSurface9_Release(rs);
    prof_add(P_GPUBLIT, t0, w * h);
    if (FAILED(hr)) return GE_FAIL;
    dst->gpu_valid = 1;
    return GE_OK;
}

static void rt_unlink(Surf *s)
{
    for (Surf **p = &g_rt_list; *p; p = &(*p)->rt_next)
        if (*p == s) { *p = s->rt_next; break; }
    if (s->rt) { IDirect3DTexture9_Release(s->rt); s->rt = NULL; }
    s->gpu_valid = 0;
}

void surf_drop_rts(void)
{
    while (g_rt_list) {
        Surf *s = g_rt_list;
        g_rt_list = s->rt_next;
        if (s->rt) { IDirect3DTexture9_Release(s->rt); s->rt = NULL; }
        s->gpu_valid = 0;
    }
}

static int view_of(Surf *s, View *v, D3DLOCKED_RECT *lr, int write)
{
    sync_cpu(s);
    if (s->kind == SK_MEM && s->bits && s->desc.fmt < 8) {
        v->bits = s->bits; v->pitch = s->pitch; v->f = fmtof(s->desc.fmt);
        v->w = s->desc.width; v->h = s->desc.height;
        return 1;
    }
    if (s->kind == SK_BACK && s->d3dsurf) {
        DevState *bs = ms_back_dev(s);
        if (bs) { if (write) ms_write(bs); else ms_read(bs); }
        if (FAILED(IDirect3DSurface9_LockRect(s->d3dsurf, lr, NULL, write ? 0 : D3DLOCK_READONLY))) return 0;
        v->bits = lr->pBits; v->pitch = lr->Pitch; v->f = &FMT[1];
        v->w = s->desc.width; v->h = s->desc.height;
        return 2;                                  /* caller must unlock */
    }
    return 0;
}

static void clip_rect(RECT *r, uint32_t w, uint32_t h)
{
    if (r->left < 0) r->left = 0;
    if (r->top < 0) r->top = 0;
    if (r->right > (LONG)w) r->right = w;
    if (r->bottom > (LONG)h) r->bottom = h;
}

static long cpu_blit_(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck);
static long cpu_blit(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck);
#define cpu_blit(a, b, c, d, e) (g_via_line = __LINE__, cpu_blit((a), (b), (c), (d), (e)))
static long (cpu_blit)(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck)
{
    LONGLONG t0 = prof_now();
    long rv = cpu_blit_(src, sr, dst, dr, use_ck);
    if (g_probe) d9log("probe: cpu_blit (surface.c:%d) %p(kind %d %ux%u) %ld,%ld-%ld,%ld -> %p(kind %d %ux%u) %ld,%ld rv %ld", g_via_line,
                       (void *)src, src->kind, src->desc.width, src->desc.height, sr->left, sr->top, sr->right, sr->bottom,
                       (void *)dst, dst->kind, dst->desc.width, dst->desc.height, dr->left, dr->top, rv);
    prof_add(P_CPUBLIT, t0, (uint32_t)((dr->right - dr->left) * (dr->bottom - dr->top)));
    {   /* which call sites and sizes do CPU blits (perf notes) */
        static long long keys[64]; static unsigned counts[64];
        int k = 0;
        long long key = ((long long)g_via_line << 40) | ((long long)src->kind << 36) | ((long long)dst->kind << 32) |
                        ((long long)src->desc.width << 16) | src->desc.height;
        while (k < 64 && keys[k] && keys[k] != key) k++;
        if (k < 64) {
            keys[k] = key;
            unsigned c = ++counts[k];
            if (c <= 1 || c == 100 || c == 1000 || c % 10000 == 0)
                d9log("cpu_blit (surface.c:%d, call %u): %ldx%ld kinds %d->%d ck %d/%d src %ux%u", g_via_line, c,
                      dr->right - dr->left, dr->bottom - dr->top, src->kind, dst->kind, use_ck, src->has_ck,
                      src->desc.width, src->desc.height);
        }
    }
    if ((src->kind == SK_BACK || dst->kind == SK_BACK)) {
        static int n;
        if (n++ < 5) d9log("cpu_blit involving the back buffer: %p(kind %d) -> %p(kind %d) %ldx%ld", (void *)src, src->kind,
                           (void *)dst, dst->kind, dr->right - dr->left, dr->bottom - dr->top);
    }
    return rv;
}
static long cpu_blit_(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck)
{
    View sv, dv; D3DLOCKED_RECT sl, dl;
    int sk = view_of(src, &sv, &sl, 0);
    if (!sk) return GE_FAIL;
    int dk = view_of(dst, &dv, &dl, 1);
    if (!dk) { if (sk == 2) IDirect3DSurface9_UnlockRect(src->d3dsurf); return GE_FAIL; }
    RECT s = *sr, d = *dr;
    LONG sw = s.right - s.left, sh = s.bottom - s.top, dw = d.right - d.left, dh = d.bottom - d.top;
    uint32_t rgbmask = sv.f->r | sv.f->g | sv.f->b;
    uint32_t key = src->ckpacked & rgbmask;
    use_ck = use_ck && src->has_ck;
    if (sw > 0 && sh > 0 && dw > 0 && dh > 0) {
        int same = sv.f == dv.f && sw == dw && sh == dh;
        for (LONG y = 0; y < dh; y++) {
            LONG dy = d.top + y, sy = s.top + (same ? y : y * sh / dh);
            if (dy < 0 || dy >= (LONG)dv.h || sy < 0 || sy >= (LONG)sv.h) continue;
            uint8_t *drow = dv.bits + dy * dv.pitch;
            const uint8_t *srow = sv.bits + sy * sv.pitch;
            if (same && !use_ck) {
                LONG x0 = d.left, n = dw, sx0 = s.left;
                if (x0 < 0) { sx0 -= x0; n += x0; x0 = 0; }
                if (x0 + n > (LONG)dv.w) n = dv.w - x0;
                if (n > 0) memcpy(drow + x0 * dv.f->bpp / 8, srow + sx0 * sv.f->bpp / 8, n * dv.f->bpp / 8);
                continue;
            }
            for (LONG x = 0; x < dw; x++) {
                LONG dx = d.left + x, sx = s.left + (same ? x : x * sw / dw);
                if (dx < 0 || dx >= (LONG)dv.w || sx < 0 || sx >= (LONG)sv.w) continue;
                uint32_t px = getpx(srow, sx, sv.f->bpp);
                if (use_ck && (px & rgbmask) == key) continue;
                putpx(drow, dx, dv.f->bpp, sv.f == dv.f ? px : from_argb(dv.f, to_argb(sv.f, px) | (dv.f->a ? 0 : 0)));
            }
        }
    }
    if (sk == 2) IDirect3DSurface9_UnlockRect(src->d3dsurf);
    if (dk == 2) IDirect3DSurface9_UnlockRect(dst->d3dsurf);
    mark_dirty(dst);
    return GE_OK;
}

/* DX7 converts GERectangle floats with FUN_10010512, an ftol: truncation toward zero */
static RECT ge2rect(const GERect *g)
{
    RECT r = { (LONG)g->left, (LONG)g->top, (LONG)g->right, (LONG)g->bottom };
    return r;
}

/* CopyWithFilter (DX7 0x1000f0a2 -> Copy32BitWithFilter 0x1000f555 / Copy16BitWithFilter 0x1000f0c4): a CPU
 * bilinear resample. Each destination pixel centre maps back into the source rectangle; the four neighbours
 * are unpacked and the result packed again with the engine's GEUnpackRed/Green/Blue/Alpha and GEPackColor,
 * in the source's format. DX7's quirks are kept: indices round to nearest (even), and when the fraction comes
 * out negative it is wrapped by +1 without moving the index, so the window shifts right by one; there is no
 * edge clamp (reads here are clamped to the surface, which only matters where DX7 read past it). The engine
 * builds its mip levels with this (128->64 etc.: an exact 2x2 average). */
static long copy_filtered(Surf *src, const GERect *sr, Surf *dst, const GERect *dr)
{
    View sv, dv; D3DLOCKED_RECT sl, dl;
    int sk = view_of(src, &sv, &sl, 0);
    if (!sk) return GE_FAIL;
    int dk = view_of(dst, &dv, &dl, 1);
    if (!dk) { if (sk == 2) IDirect3DSurface9_UnlockRect(src->d3dsurf); return GE_FAIL; }
    LONG t = (LONG)dr->top, b = (LONG)dr->bottom, l = (LONG)dr->left, r = (LONG)dr->right;
    float fw = dr->right - dr->left, fh = dr->bottom - dr->top;
    float sx0 = sr->left, sxw = sr->right - sr->left, sy0 = sr->top, syh = sr->bottom - sr->top;
    unsigned long sfmt = sk == 2 ? 1 : src->desc.fmt, dfmt = dk == 2 ? 1 : dst->desc.fmt;
    int sbpp = sv.f->bpp, dbpp = dv.f->bpp;
    if (sfmt != dfmt) {
        static int n;
        if (n++ < 3) d9log("CopyWithFilter: format %lu -> %lu (DX7 writes source-format pixels as they are; converted here)", sfmt, dfmt);
    }
    for (LONG y = t; y < b; y++) {
        if (y < 0 || y >= (LONG)dv.h) continue;
        uint8_t *drow = dv.bits + y * dv.pitch;
        float fy = (sy0 + syh * ((float)(y - t + 1) * (1.0f / fh) - 1.0f / (fh + fh))) - 0.5f;
        long iy = lrintf(fy);
        float ay = fy - (float)iy;
        if (ay < 0.0f) ay += 1.0f;
        float wy = 1.0f - ay;
        long y0 = iy < 0 ? 0 : iy >= (long)sv.h ? (long)sv.h - 1 : iy, y1 = iy + 1 >= (long)sv.h ? (long)sv.h - 1 : iy + 1 < 0 ? 0 : iy + 1;
        const uint8_t *r0 = sv.bits + y0 * sv.pitch, *r1 = sv.bits + y1 * sv.pitch;
        for (LONG x = l; x < r; x++) {
            if (x < 0 || x >= (LONG)dv.w) continue;
            float fx = (sx0 + sxw * ((float)(x - l + 1) * (1.0f / fw) - 1.0f / (fw + fw))) - 0.5f;
            long ix = lrintf(fx);
            float ax = fx - (float)ix;
            if (ax < 0.0f) ax += 1.0f;
            float wx = 1.0f - ax;
            long x0 = ix < 0 ? 0 : ix >= (long)sv.w ? (long)sv.w - 1 : ix, x1 = ix + 1 >= (long)sv.w ? (long)sv.w - 1 : ix + 1 < 0 ? 0 : ix + 1;
            uint32_t p00 = getpx(r0, x0, sbpp), p01 = getpx(r0, x1, sbpp), p10 = getpx(r1, x0, sbpp), p11 = getpx(r1, x1, sbpp);
            float c[4];
            unsigned char (*un[4])(unsigned long, unsigned long) = {E.UnpackRed, E.UnpackGreen, E.UnpackBlue, E.UnpackAlpha};
            for (int k = 0; k < 4; k++) {
                float a00 = un[k](sfmt, p00), a01 = un[k](sfmt, p01), a10 = un[k](sfmt, p10), a11 = un[k](sfmt, p11);
                c[k] = (a01 * ax + a00 * wx) * wy + (a11 * ax + a10 * wx) * ay;
            }
            uint32_t out = E.PackColor4(dfmt, lrintf(c[0]), lrintf(c[1]), lrintf(c[2]), lrintf(c[3]));
            putpx(drow, x, dbpp, out);
            static int nlog;
            if (nlog < 4 && x == l + 5 && y == t + 5) {
                nlog++;
                d9log("CopyWithFilter %ux%u fmt %lu -> %ux%u fmt %lu: pixel %ld,%ld from %ld,%ld (frac %.2f,%.2f): %08x %08x %08x %08x -> %08x",
                      sv.w, sv.h, sfmt, dv.w, dv.h, dfmt, x, y, ix, iy, ax, ay, p00, p01, p10, p11, out);
            }
        }
    }
    if (sk == 2) IDirect3DSurface9_UnlockRect(src->d3dsurf);
    if (dk == 2) IDirect3DSurface9_UnlockRect(dst->d3dsurf);
    mark_dirty(dst);
    return GE_OK;
}

/* GPU blit onto the back buffer: implemented in ras.c */
long ras_blit_to_back(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck, int linear);
long ras_fill_back(Surf *dst, const RECT *r, uint32_t argb);

static long fill_(Surf *s, const RECT *r0, const GEColor *c, float a);
static long fill(Surf *s, const RECT *r0, const GEColor *c, float a)
{
    LONGLONG t0 = prof_now();
    long rv = fill_(s, r0, c, a);
    prof_add(P_FILL, t0, r0 ? (uint32_t)((r0->right - r0->left) * (r0->bottom - r0->top)) : s->desc.width * s->desc.height);
    return rv;
}
static long fill_(Surf *s, const RECT *r0, const GEColor *c, float a)
{
    if (s->kind == SK_BACK) {
        /* DX7 Clear (0x1000ef11/0x1000ee83) packs with the engine's GEPackColor for the surface's format */
        const Fmt *f = fmtof(s->desc.fmt);
        uint32_t px = fmt_pack(s->desc.fmt, c, a);
        return ras_fill_back(s, r0, f->bpp == 32 ? px : to_argb(f, px));
    }
    View v; D3DLOCKED_RECT lr;
    g_via_line = __LINE__;
    if (!view_of(s, &v, &lr, 1)) return GE_FAIL;
    RECT r = r0 ? *r0 : (RECT){0, 0, (LONG)v.w, (LONG)v.h};
    clip_rect(&r, v.w, v.h);
    uint32_t px = fmt_pack(s->desc.fmt, c, a);
    for (LONG y = r.top; y < r.bottom; y++)
        for (LONG x = r.left; x < r.right; x++) putpx(v.bits + y * v.pitch, x, v.f->bpp, px);
    mark_dirty(s);
    return GE_OK;
}


/* who copies to or from the front surface, and when (logged for the fidelity notes) */
static void log_front(const char *slot, Surf *src, Surf *dst, const RECT *sr, const RECT *dr, int ck, void *ret)
{
    static unsigned n;
    if (src->kind != SK_FRONT && dst->kind != SK_FRONT) return;
    if (++n > 12 && n % 5000) return;
    HMODULE m = NULL; char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &m))
        GetModuleFileNameA(m, name, sizeof name);
    const char *b = strrchr(name, '\\'); b = b ? b + 1 : name;
    int in_scene = 0;
    for (int i = 0; i < MAX_SCREENS; i++) if (g_ras.st[i].dev) in_scene |= g_ras.st[i].in_scene;
    d9log("front copy #%u %s: kind %d %ld,%ld-%ld,%ld -> kind %d %ld,%ld ck %d, from %s+0x%lx (%p), cursor-frame %lu, in scene %d",
          n, slot, src->kind, sr->left, sr->top, sr->right, sr->bottom, dst->kind, dr->left, dr->top, ck, b,
          (unsigned long)((char *)ret - (char *)m), ret, (unsigned long)g_cursor_frame, in_scene);
}
/* debug (D9R_SURFTRACE=1): writes into 32-bit icon-sized textures, with the engine call site */
static int surftrace_on(Surf *s)
{
    static int on = -1;
    if (on < 0) { char e[4] = ""; GetEnvironmentVariableA("D9R_SURFTRACE", e, sizeof e); on = e[0] == '1'; }
    return on && s->kind == SK_MEM && s->desc.fmt == 0 && (s->desc.width == 128 || s->desc.width == 64) && s->desc.width == s->desc.height;
}
static void surftrace(Surf *s, const char *what, void *ret)
{
    static unsigned n;
    if (n++ > 400) return;
    HMODULE m = NULL; char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)ret, &m))
        GetModuleFileNameA(m, name, sizeof name);
    const char *b = strrchr(name, '\\'); b = b ? b + 1 : name;
    d9log("surftrace %p %ux%u: %s, from %s+0x%lx", (void *)s, s->desc.width, s->desc.height, what, b,
          (unsigned long)((char *)ret - (char *)m));
}

/* copies to or from the front surface: see ras_front_begin */
static long front_copy(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck)
{
    int from_front = src->kind == SK_FRONT;
    Surf *other = from_front ? dst : src;
    if (other->kind != SK_MEM) return GE_FAIL;
    DevState *ds = ras_front_begin(from_front ? src : dst);
    if (!ds) return from_front ? GE_FAIL : GE_OK;
    long rv;
    if (from_front) {
        rv = !dst->locked && !dst->textlocked ? gpu_save(ds->back, sr, dst, dr) : GE_FAIL;
        if (rv != GE_OK) rv = cpu_blit(ds->back, sr, dst, dr, use_ck);
    } else
        rv = ras_blit_to_back(src, sr, ds->back, dr, use_ck, 0);
    ras_front_end(ds, !from_front && use_ck && rv == GE_OK);
    return rv;
}

/* ---------------------------------------------------------------- vtable slots */
#define S ((Surf *)self)

void *TC SLOT(srf, 0)(void *self, unsigned int flags)   /* scalar deleting destructor */
{
    if (flags & 1) surf_free(S);
    return self;
}
long TC SLOT(srf, 1)(void *self, void *other)            /* AttachSurface: not seen called; DX7 attaches it */
{
    static int n;
    if (n++ < 5) d9log("srf AttachSurface(%p -> %p) called, not implemented (DX7 0x1000ee3e adds it to the attached list)",
                       other, self);
    return GE_OK;
}
long TC SLOT(srf, 2)(void *self, GERect *r, GEColor *c, float a)
{
    RECT rr = ge2rect(r);
    if (surftrace_on(S)) {
        char t[160]; snprintf(t, sizeof t, "fill %ld,%ld-%ld,%ld rgb %.2f,%.2f,%.2f a %.2f", rr.left, rr.top, rr.right, rr.bottom, c->r, c->g, c->b, a);
        surftrace(S, t, __builtin_return_address(0));
    }
    return fill(S, &rr, c, a);
}
long TC SLOT(srf, 3)(void *self, GEColor *c, float a)
{
    if (surftrace_on(S)) {
        char t[160]; snprintf(t, sizeof t, "fill all rgb %.2f,%.2f,%.2f a %.2f", c->r, c->g, c->b, a);
        surftrace(S, t, __builtin_return_address(0));
    }
    return fill(S, NULL, c, a);
}

long TC SLOT(srf, 4)(void *self, Surf *dst, GERect *sr, GERect *dr, unsigned char ck)
{
    RECT s = ge2rect(sr), d = ge2rect(dr);
    if (!dst) return GE_FAIL;
    log_front("Copy", S, dst, &s, &d, ck, __builtin_return_address(0));
    if (surftrace_on(dst)) {
        char t[200]; snprintf(t, sizeof t, "Copy from %p(kind %d %ux%u fmt %u ck %d) %ld,%ld-%ld,%ld -> %ld,%ld-%ld,%ld use_ck %d", (void *)S, S->kind,
                              S->desc.width, S->desc.height, S->desc.fmt, S->has_ck, s.left, s.top, s.right, s.bottom, d.left, d.top, d.right, d.bottom, ck);
        surftrace(dst, t, __builtin_return_address(0));
    }
    if (S->kind == SK_FRONT || dst->kind == SK_FRONT) return front_copy(S, &s, dst, &d, ck);
    if (dst->kind == SK_BACK && S->kind == SK_MEM) return ras_blit_to_back(S, &s, dst, &d, ck, 0);
    if (S->kind == SK_BACK && dst->kind == SK_MEM && !dst->locked && !dst->textlocked && gpu_save(S, &s, dst, &d) == GE_OK)
        return GE_OK;
    return cpu_blit(S, &s, dst, &d, ck);
}
long TC SLOT(srf, 5)(void *self, Surf *dst, GERect *sr, GERect *dr)
{
    RECT s = ge2rect(sr), d = ge2rect(dr);
    if (!dst) return GE_FAIL;
    log_front("Stretch", S, dst, &s, &d, 0, __builtin_return_address(0));
    if (surftrace_on(dst)) {
        char t[200]; snprintf(t, sizeof t, "Stretch from %p(kind %d %ux%u fmt %u ck %d) %ld,%ld-%ld,%ld -> %ld,%ld-%ld,%ld use_ck %d", (void *)S, S->kind,
                              S->desc.width, S->desc.height, S->desc.fmt, S->has_ck, s.left, s.top, s.right, s.bottom, d.left, d.top, d.right, d.bottom, 0);
        surftrace(dst, t, __builtin_return_address(0));
    }
    if (S->kind == SK_FRONT || dst->kind == SK_FRONT) return front_copy(S, &s, dst, &d, 0);
    if (dst->kind == SK_BACK && S->kind == SK_MEM) return ras_blit_to_back(S, &s, dst, &d, 0, 1);
    if (S->kind == SK_BACK && dst->kind == SK_MEM && !dst->locked && !dst->textlocked && gpu_save(S, &s, dst, &d) == GE_OK)
        return GE_OK;
    static int filt = -1;                         /* D9R_COPYFILTER=0: the old nearest-neighbour copy, for A/B tests */
    if (filt < 0) { char e[4] = ""; GetEnvironmentVariableA("D9R_COPYFILTER", e, sizeof e); filt = e[0] != '0'; }
    if (filt && S->kind == SK_MEM && dst->kind == SK_MEM && S->desc.fmt < 8 && dst->desc.fmt < 8) {
        LONGLONG t0 = prof_now();
        long rv = copy_filtered(S, sr, dst, dr);
        prof_add(P_CPUBLIT, t0, (uint32_t)((d.right - d.left) * (d.bottom - d.top)));
        return rv;
    }
    return cpu_blit(S, &s, dst, &d, 0);
}
long TC SLOT(srf, 6)(void *self, unsigned long i)         /* DetachSurface: not seen called; DX7 detaches it */
{
    static int n;
    if (n++ < 5) d9log("srf DetachSurface(%p, %lu) called, not implemented (DX7 0x1000f9e5 removes it from the attached list)",
                       self, i);
    return GE_OK;
}
long TC SLOT(srf, 7)(void *self, unsigned char wait) { (void)self; (void)wait; return GE_OK; }  /* Flip: ShowScene presents */
unsigned long TC SLOT(srf, 8)(void *self);
void *TC SLOT(srf, 9)(void *self, unsigned long i) { return i == 0 ? S->attached : NULL; }
unsigned long TC SLOT(srf, 10)(void *self) { return S->attached ? 1 : 0; }
unsigned long TC SLOT(srf, 11)(void *self) { return S->pitch; }
#define RD (S->parent ? &S->rdesc : &S->desc)     /* what DX7 reports (mip levels differ) */
/* GetAllocatedSize, DX7 0x1000fab3: (depth >> 3) * height * width from the description, plus every attached
   surface's own size (the rest of a mip chain, a flip chain's back buffer) */
unsigned long TC SLOT(srf, 8)(void *self)
{
    unsigned long n = (RD->depth >> 3) * RD->height * RD->width;
    if (S->attached) n += SLOT(srf, 8)(S->attached);
    return n;
}
unsigned long TC SLOT(srf, 12)(void *self) { return RD->height; }
unsigned char TC SLOT(srf, 13)(void *self) { return S->desc.renderable3d; }
unsigned char TC SLOT(srf, 14)(void *self) { return (unsigned char)S->textlocked; }
unsigned char TC SLOT(srf, 15)(void *self) { return S->desc.colorkey; }
void *TC SLOT(srf, 16)(void *self) { return S->locked ? S->bits : NULL; }
void *TC SLOT(srf, 17)(void *self) { return S->screen; }
unsigned long TC SLOT(srf, 18)(void *self) { return S->desc.fmt; }
unsigned long TC SLOT(srf, 19)(void *self) { return RD->depth; }
unsigned long TC SLOT(srf, 20)(void *self) { return S->desc.dynamic; }
void *TC SLOT(srf, 21)(void *self) { return RD; }
HDC TC SLOT(srf, 22)(void *self) { return S->kind == SK_BACK ? S->backdc : S->dc; }
void *TC SLOT(srf, 23)(void *self) { return &S->ck; }
unsigned long TC SLOT(srf, 24)(void *self) { return RD->type; }
unsigned long TC SLOT(srf, 25)(void *self) { return RD->width; }

long TC SLOT(srf, 26)(void *self)                         /* Lock */
{
    if (surftrace_on(S)) surftrace(S, "Lock", __builtin_return_address(0));
    if (S->kind == SK_BACK) {
        D3DLOCKED_RECT lr;
        LONGLONG t0 = prof_now();
        DevState *bs = ms_back_dev(S);
        if (bs) ms_write(bs);
        HRESULT hr = IDirect3DSurface9_LockRect(S->d3dsurf, &lr, NULL, 0);
        prof_add(P_LOCKBACK, t0, 1);
        if (FAILED(hr)) return GE_FAIL;
        S->bits = lr.pBits; S->pitch = lr.Pitch;
        S->mem = S->bits;
        S->locked = 1;
        return GE_OK;
    }
    if (!S->bits) return GE_FAIL;
    sync_cpu(S);
    S->mem = S->bits;
    S->locked = 1;
    return GE_OK;
}
long TC SLOT(srf, 27)(void *self) { (void)self; return GE_OK; }
void TC SLOT(srf, 28)(void *self, GEColor *c)             /* SetTransparencyColor */
{
    S->ck = *c;
    S->ckpacked = fmt_pack(S->desc.fmt, c, 1.0f);
    S->has_ck = 1;
    mark_dirty(S);
}
long TC SLOT(srf, 29)(void *self)                         /* TextLock */
{
    if (S->textlocked) return GE_BADSTATE;
    if (surftrace_on(S)) surftrace(S, "TextLock", __builtin_return_address(0));
    if (S->kind == SK_BACK) {
        LONGLONG t0 = prof_now();
        DevState *bs = ms_back_dev(S);
        if (bs) ms_write(bs);
        HRESULT hr = IDirect3DSurface9_GetDC(S->d3dsurf, &S->backdc);
        prof_add(P_DCBACK, t0, 1);
        if (FAILED(hr)) return GE_FAIL;
    } else {
        if (!S->dib) return GE_FAIL;
        sync_cpu(S);
        /* a fresh DC per lock, gone at TextUnlock, as DX7's GetDC/ReleaseDC pair gives. dreXmod calls DeleteDC on
         * the handle after ReleaseDC; a DC kept for the surface's lifetime would be dead from then on and its
         * GDI+ drawing (the HUDPlayers score panel) would go nowhere. */
        S->dc = CreateCompatibleDC(NULL);
        if (!S->dc) return GE_FAIL;
        S->dc_old = SelectObject(S->dc, S->dib);
    }
    S->textlocked = 1;
    return GE_OK;
}
long TC SLOT(srf, 30)(void *self)                         /* TextUnlock */
{
    if (!S->textlocked) return GE_BADSTATE;
    if (S->kind == SK_BACK) {
        LONGLONG t0 = prof_now();
        IDirect3DSurface9_ReleaseDC(S->d3dsurf, S->backdc); S->backdc = NULL;
        prof_add(P_DCBACK, t0, 0);
    }
    else {
        GdiFlush();
        if (S->dc) { SelectObject(S->dc, S->dc_old); DeleteDC(S->dc); S->dc = NULL; }
        mark_dirty(S);
    }
    S->textlocked = 0;
    return GE_OK;
}
long TC SLOT(srf, 31)(void *self)                         /* Unlock */
{
    if (!S->locked) return GE_OK;
    S->locked = 0;
    S->mem = NULL;
    if (S->kind == SK_BACK) { IDirect3DSurface9_UnlockRect(S->d3dsurf); S->bits = NULL; }
    else mark_dirty(S);
    return GE_OK;
}

void surf_destroy(Surf *s) { surf_free(s); }

/* for the DirectDraw stand-ins: plain copies and fills */
long surf_copy(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck)
{
    if (dst->kind == SK_BACK && src->kind == SK_MEM) return ras_blit_to_back(src, sr, dst, dr, use_ck, 0);
    if (src->kind == SK_BACK && dst->kind == SK_MEM && !dst->locked && !dst->textlocked && gpu_save(src, sr, dst, dr) == GE_OK)
        return GE_OK;
    return cpu_blit(src, sr, dst, dr, use_ck);
}

long surf_fill_packed(Surf *s, const RECT *r0, uint32_t px)
{
    View v; D3DLOCKED_RECT lr;
    g_via_line = __LINE__;
    int k = view_of(s, &v, &lr, 1);
    if (!k) return GE_FAIL;
    RECT r = r0 ? *r0 : (RECT){0, 0, (LONG)v.w, (LONG)v.h};
    clip_rect(&r, v.w, v.h);
    for (LONG y = r.top; y < r.bottom; y++)
        for (LONG x = r.left; x < r.right; x++) putpx(v.bits + y * v.pitch, x, v.f->bpp, px);
    if (k == 2) IDirect3DSurface9_UnlockRect(s->d3dsurf);
    mark_dirty(s);
    return GE_OK;
}
