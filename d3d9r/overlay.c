/* Terrain overlays, 3D lines and points. Ported from DX7HRTnLDisplay.dll (decompiles in re-work/gh/out/):
 *   Draw3DLine          0x10003f14  slot 22   textured line strip through camera-transformed points
 *   DrawGridLines       0x10005c1f  slot 23   tile-corner line segments draped on the terrain
 *   DrawTerrainGrid     0x100061e5  slot 25   debug: two lines per visible terrain vertex
 *   DrawTerrainHighlight 0x1000665d slot 26   flat-coloured quads over a tile rectangle
 *   Draw(GEPoint*)      0x100030c1  slot 18   2D point list
 *   SetDebugColor       0x1000b8b0  slot 46   only stores the packed colour
 *
 * Terrain fields used (see terrain.c): 0x8d728 camera-space vertex window (101 x 101, column stride
 * 0xfc8, row 0x28), 0x18f47c per-row vertex heights {first column, count, entries of 12 bytes: h, ...},
 * 0x18f480 per-row tiles {first column, count, ...} with 0x1905dc rows, 0x1905b8/bc visible
 * columns/rows - 2, 0x1905c0/c4 first visible column/row, 0x1905ec visible flags (101 per column).
 * DX7 streamed all of these through its 2400-vertex buffer (with the same caps); here they are
 * DrawPrimitiveUP calls on the same D3DVERTEX_STD_COLOR layout. */
#include "d9r.h"
#include <math.h>

#define R ((Ras *)self)
#define VT(obj) (*(void ***)(obj))
#define F(p, o) (*(float *)((uint8_t *)(p) + (o)))
#define U(p, o) (*(uint32_t *)((uint8_t *)(p) + (o)))
#define P(p, o) (*(uint8_t **)((uint8_t *)(p) + (o)))

#define VBMAX 2400
static Vtx g_v[VBMAX];
static uint32_t g_debug_color;                     /* DX7 kept it at rasterizer +0x78 */
static int g_logged[8];

static void settex(void *self, void *tex, unsigned long id)
{
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, tex, id);
}
static void begin(DevState *s)
{
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    ms_gpu(s);
}
/* the white material + "lit colour from the material" setup Draw3DLine and DrawGridLines use */
static void white_material(void *self, DevState *s, unsigned long id)
{
    D3DMATERIAL9 m; memset(&m, 0, sizeof m);
    m.Diffuse = m.Ambient = (D3DCOLORVALUE){1, 1, 1, 1};
    IDirect3DDevice9_SetMaterial(s->dev, &m);
    ((void (TC *)(void *, unsigned long, unsigned long))VT(self)[59])(self, 0, id);   /* SetShadingColorSource(0) */
}
static Vtx vtx(const float *p, DWORD c, float u, float v)
{
    Vtx o = {p[0], p[1], p[2], 0, 0, 0, c, u, v};
    return o;
}
static const float *tv(uint8_t *m, uint32_t k) { return (const float *)(m + 0x8d728 + k * 0x28); }

/* ---------------------------------------------------------------- Draw3DLine(points, tex, v0, id, alt) */
long TC SLOT(ras, 22)(void *self, ge_vector *pts, void *tex, float v, unsigned long id, unsigned char alt)
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    if (!s->dev) return GE_LOST;
    begin(s);
    terrain_xforms(s, rc, alt);
    settex(self, tex, id);
    white_material(self, s, id);
    uint8_t *a = (uint8_t *)pts->first;            /* pair<GE3DPoint, float>: 16 bytes */
    uint32_t n = a ? (uint32_t)((uint8_t *)pts->last - a) >> 4 : 0;
    uint32_t nv = n ? n * 2 - 2 : 0;
    if (nv > VBMAX) { nv = VBMAX; n = 1201; }
    uint32_t o = 0;
    for (uint32_t i = 1; i < n; i++) {
        float p[3];
        E.Xform_ApplyPt(rc->viewport + 0xf0, a + (i - 1) * 16, p);
        g_v[o++] = vtx(p, 0xffff0000, 0, v);
        v += F(a + (i - 1) * 16, 0xc);
        E.Xform_ApplyPt(rc->viewport + 0xf0, a + i * 16, p);
        g_v[o++] = vtx(p, 0xffff0000, 0, v);
        if (v > -1.0f) { if (v > 1.0f) v -= floorf(v); }
        else v = ceilf(v) - v;
    }
    if (o && !wdefer(s, D3DPT_LINELIST, g_v, o, NULL, o / 2)) IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_LINELIST, o / 2, g_v, sizeof(Vtx));
    if (g_logged[0] < 3) { g_logged[0]++; d9log("Draw3DLine: %u points, tex %p", n, tex); }
    return GE_OK;
}

/* ---------------------------------------------------------------- DrawGridLines(mesh, segments, tex, v, id, alt) */
static int grid_point(uint8_t *m, long x, long y, float *out, const uint8_t *cam)
{
    uint8_t *row = P(m, 0x18f47c) + y * 12;
    float h = *(float *)(*(uint8_t **)(row + 8) + (x - *(int32_t *)row) * 12);
    float p[3] = {(float)x, (float)y, h < 0.0f ? 0.0f : h};
    E.Xform_ApplyPt(cam, p, out);
    return 1;
}
long TC SLOT(ras, 23)(void *self, uint8_t *m, ge_vector *segs, void *tex, float v, unsigned long id, unsigned char alt)
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    if (!s->dev) return GE_LOST;
    int32_t *a = (int32_t *)segs->first;            /* pair<U2DPoint<long>, U2DPoint<long>>: x0 y0 x1 y1 */
    uint32_t n = a ? (uint32_t)((uint8_t *)segs->last - (uint8_t *)a) >> 4 : 0;
    if (!E.Mesh_VisibleRows(m)) return GE_OK;
    begin(s);
    terrain_xforms(s, rc, alt);
    settex(self, tex, id);
    white_material(self, s, id);
    long c0 = U(m, 0x1905c0), r0 = U(m, 0x1905c4);
    long c1 = c0 + U(m, 0x1905b8) + 1, r1 = r0 + U(m, 0x1905bc) + 1;
    if (n * 2 > VBMAX) n = VBMAX / 2;
    uint32_t o = 0;
    const uint8_t *cam = rc->viewport + 0xf0;
    for (uint32_t i = 0; i < n; i++) {
        long x0 = a[i * 4], y0 = a[i * 4 + 1], x1 = a[i * 4 + 2], y1 = a[i * 4 + 3];
        if (x0 < c0 || x0 >= c1 || x1 < c0 || x1 >= c1 || y0 < r0 || y0 >= r1 || y1 < r0 || y1 >= r1) continue;
        if (!m[0x1905ec + (x0 - c0) * 101 + (y0 - r0)] || !m[0x1905ec + (x1 - c0) * 101 + (y1 - r0)]) continue;
        float p[3];
        grid_point(m, x0, y0, p, cam); g_v[o++] = vtx(p, 0xffff0000, 0, v);
        grid_point(m, x1, y1, p, cam); g_v[o++] = vtx(p, 0xffff0000, 0, v + 1.0f);
    }
    if (o && !wdefer(s, D3DPT_LINELIST, g_v, o, NULL, o / 2)) IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_LINELIST, o / 2, g_v, sizeof(Vtx));
    if (g_logged[1] < 5) { g_logged[1]++; d9log("DrawGridLines: %u segments, %u drawn, tex %p, v %.2f", n, o / 2, tex, v); }
    return GE_OK;
}

/* ---------------------------------------------------------------- DrawTerrainGrid(mesh, id, alt) */
long TC SLOT(ras, 25)(void *self, uint8_t *m, unsigned long id, unsigned char alt)
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    if (!s->dev) return GE_LOST;
    if (!E.Mesh_VisibleRows(m)) return GE_OK;
    begin(s);
    terrain_xforms(s, rc, alt);                    /* DX7 leaves the bound texture alone */
    uint32_t cols = U(m, 0x1905b8) + 1, rows = U(m, 0x1905bc) + 1;
    uint32_t o = 0;
    for (uint32_t r = 0; r < rows; r++)
        for (uint32_t c = 0; c < cols; c++) {
            uint32_t k = c * 101 + r;
            if (!m[0x1905ec + k] || !m[0x1905ec + k + 101] || !m[0x1905ec + k + 1]) continue;
            g_v[o++] = vtx(tv(m, k), 0xffff0000, 0, 0);
            g_v[o++] = vtx(tv(m, k + 1), 0xffff0000, 0, 0);       /* next row */
            g_v[o++] = vtx(tv(m, k), 0xffff0000, 0, 0);
            g_v[o++] = vtx(tv(m, k + 101), 0xffff0000, 0, 0);     /* next column */
            if (o + 4 > VBMAX) { IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_LINELIST, o / 2, g_v, sizeof(Vtx)); o = 0; }
        }
    if (o) IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_LINELIST, o / 2, g_v, sizeof(Vtx));
    if (g_logged[2] < 3) { g_logged[2]++; d9log("DrawTerrainGrid: %ux%u", cols, rows); }
    return GE_OK;
}

/* ---------------------------------------------------------------- DrawTerrainHighlight(mesh, rect, id, alt, colour, alpha) */
static DWORD c8(float f) { long v = lroundf(f * 255.0f); return (DWORD)v & 0xff; }
long TC SLOT(ras, 26)(void *self, uint8_t *m, const int32_t *rect, unsigned long id, unsigned char alt,
                      const GEColor *col, float alpha)
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    if (!s->dev) return GE_LOST;
    if (!E.Mesh_VisibleRows(m)) return GE_OK;
    /* U2DRectangle<long> in GERectangle order: bottom (last row), left, right, top (first row) */
    long ybot = rect[0], xl = rect[1], xr = rect[2], ytop = rect[3];
    DWORD c = c8(alpha) << 24 | c8(col->r) << 16 | c8(col->g) << 8 | c8(col->b);
    begin(s);
    settex(self, NULL, id);
    terrain_xforms(s, rc, alt);
    long c0 = U(m, 0x1905c0), r0 = U(m, 0x1905c4);
    long c1 = c0 + U(m, 0x1905b8) + 1, r1 = r0 + U(m, 0x1905bc) + 1;
    uint8_t *tiles = P(m, 0x18f480);
    uint32_t o = 0, quads = 0;
    for (long y = ytop; y <= ybot; y++)
        for (long x = xl; x <= xr; x++) {
            if ((uint32_t)y >= U(m, 0x1905dc) || !tiles) continue;
            int32_t *tr = (int32_t *)(tiles + y * 12);
            if ((uint32_t)(x - tr[0]) >= (uint32_t)tr[1]) continue;
            if (x < c0 || x > c1 || y < r0 || y > r1) continue;
            uint32_t k = (x - c0) * 101 + (y - r0);
            const uint8_t *vf = m + 0x1905ec;
            if (!vf[k] || !vf[k + 101] || !vf[k + 1] || !vf[k + 102]) continue;
            g_v[o++] = vtx(tv(m, k), c, 0, 0);
            g_v[o++] = vtx(tv(m, k + 1), c, 0, 0);
            g_v[o++] = vtx(tv(m, k + 101), c, 0, 0);
            g_v[o++] = vtx(tv(m, k + 1), c, 0, 0);
            g_v[o++] = vtx(tv(m, k + 102), c, 0, 0);
            g_v[o++] = vtx(tv(m, k + 101), c, 0, 0);
            quads++;
            if (o + 6 > VBMAX) { IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, o / 3, g_v, sizeof(Vtx)); o = 0; }
        }
    if (o) IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, o / 3, g_v, sizeof(Vtx));
    if (g_logged[3] < 5) {
        g_logged[3]++;
        d9log("DrawTerrainHighlight: rect x %ld..%ld y %ld..%ld, %u quads, colour %08lx", xl, xr, ytop, ybot, quads, c);
    }
    return GE_OK;
}

/* ---------------------------------------------------------------- Draw(GEPoint*, n, id) */
long TC SLOT(ras, 18)(void *self, uint8_t *pts, unsigned long n, unsigned long id)
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    if (!n) return GE_OK;
    EnterCriticalSection(&R->cs);
    ras_set2d(R, id);
    begin(s);
    uint8_t *tex = (*(uint8_t ***)(pts + 4))[id];   /* GEPoint: 12 bytes {GEVertexArray*, GETexture** per screen, ?} */
    settex(self, tex, id);
    if (n > VBMAX) n = VBMAX;
    for (unsigned long i = 0; i < n; i++) {
        VArray *va = *(VArray **)(pts + i * 12);
        if (tex && F(tex, 0x4c) != 1.0f) {          /* DX7 rescales the uv into the texture page */
            GETexCoord tc;
            ((void (TC *)(void *, GETexCoord *, unsigned long))VT(va)[7])(va, &tc, 0);
            tc.u = tc.u * F(tex, 0x4c) + F(tex, 0x2c);
            tc.v = F(tex, 0x30) + tc.v * F(tex, 0x4c);
            ((void (TC *)(void *, GETexCoord *, unsigned long))VT(va)[13])(va, &tc, 0);
        }
        if (va->color) memcpy(&g_v[i], va->data, sizeof(Vtx));
        else { const float *p = (const float *)va->data; g_v[i] = (Vtx){p[0], p[1], p[2], p[3], p[4], p[5], 0xffffffff, p[6], p[7]}; }
    }
    IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_POINTLIST, n, g_v, sizeof(Vtx));
    LeaveCriticalSection(&R->cs);
    if (g_logged[4] < 3) { g_logged[4]++; d9log("Draw(GEPoint*): %lu points", n); }
    return GE_OK;
}

/* ---------------------------------------------------------------- SetDebugColor */
void TC SLOT(ras, 46)(void *self, const GEColor *c)
{
    (void)self;
    g_debug_color = 0xff000000 | c8(c->r) << 16 | c8(c->g) << 8 | c8(c->b);
}
