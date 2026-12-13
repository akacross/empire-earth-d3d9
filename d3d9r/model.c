/* Models: units, buildings, the sky. Ported from DX7HRTnLDisplay.dll
 *   DX7Rasterizer::Draw(GEModel*, id, lod_scale, ortho)        0x10003ecd  slot 19
 *   DX7Rasterizer::DrawModelHierarchy(same)                     0x1000432e  slot 75
 *   DX7Rasterizer::DrawSky(same) = Draw(GEModel*)               0x100047ae  slot 24
 *   CopyStd[Color]Vertices / CopyAndSmoothStd[Color]Vertices    0x10003a82 / 0x10003abf / 0x10003b32 / 0x10003c01
 * (decompiles in re-work/gh/out/).
 *
 * GEModel fields used (byte offsets):
 *   0x088  GETransformation local transform (0x40, column vectors; parent * local for children)
 *   0x0fc  GEModel **children           0x13c  child count
 *   0x100  GEPolygonArray **per LOD     0x154  LOD count (LOD 0 = most detailed)
 *   0x104  GEVertexArray **frames       0x134  frame, 0x138 next frame, 0x130 blend (0 = no blend)
 *   0x108  GEMaterial **materials       0x144  material count
 *   0x128  float scale (multiplied down the hierarchy; given to the visibility test)
 *   0x12c  float opacity
 * GEMaterial fields used:
 *   0x18   GEColor rgb (material diffuse and ambient)
 *   0x24   GETexture **, one per screen id
 *   0x2c   uint32 *first polygon per LOD (in that LOD's polygon array)
 *   0x30   uint32 *polygon count per LOD
 *   0x34   first vertex in each frame's vertex array, 0x38 vertex count
 *   0x44   float opacity (diffuse alpha = model opacity * material opacity)
 * Polygon indices are relative to the material's first vertex.
 *
 * DX7 streamed each material into a 2400-vertex D3DVERTEX_STD_COLOR buffer (white colour for
 * standard vertices) and drew it with DrawIndexedPrimitiveVB; here it is the same vertex format
 * drawn with DrawIndexedPrimitiveUP. */
#include "d9r.h"
#include <stdlib.h>
#include <math.h>

#define R ((Ras *)self)
#define VT(obj) (*(void ***)(obj))
#define F(p, o) (*(float *)((uint8_t *)(p) + (o)))
#define U(p, o) (*(uint32_t *)((uint8_t *)(p) + (o)))
#define P(p, o) (*(uint8_t **)((uint8_t *)(p) + (o)))

typedef long (TC *drawmodel_t)(void *, void *, unsigned long, float, unsigned char);

static const D3DMATRIX IDENT = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};

/* GERasterizer::sTransformStack equivalent: DX7 pushed {transform, scale} for each level of the
 * hierarchy onto the engine's static vector. Only renderers touch that vector (the engine just
 * constructs it), so a private stack does the same job; a non-empty engine stack is still honoured
 * as the base. */
#define MAXDEPTH 32
static struct { float m[16]; float scale; } g_stk[MAXDEPTH];
static int g_depth;

static Vtx *g_buf; static uint32_t g_cap;
static int g_logged;
static uint32_t g_frame_models, g_frame_mats;
/* coverage counters, logged a few times per run */
static struct { uint32_t nodes, vis, children, blend, lod_gt0, color, std, skipped, sky; } g_st;

static Vtx *buf(uint32_t n)
{
    if (n > g_cap) {
        uint32_t c = g_cap ? g_cap : 2400;
        while (c < n) c *= 2;
        Vtx *b = realloc(g_buf, c * sizeof(Vtx));
        if (!b) return NULL;
        g_buf = b; g_cap = c;
    }
    return g_buf;
}

static int is_varray(const void *va)
{
    return va && (VT(va) == (void **)sva_vtbl || VT(va) == (void **)cva_vtbl);
}

/* the material's vertices of one frame, or the blend of two frames, as 36-byte vertices */
static const Vtx *gather(uint8_t *m, uint8_t *mat, VArray **fr, int color)
{
    uint32_t first = U(mat, 0x34), n = U(mat, 0x38);
    VArray *a = fr[U(m, 0x134)];
    float t = F(m, 0x130);
    VArray *b = t != 0.0f ? fr[U(m, 0x138)] : NULL;
    if (!is_varray(a) || first + n > a->count || (b && (!is_varray(b) || first + n > b->count))) return NULL;
    if (color && !b) return (const Vtx *)a->data + first;      /* CopyStdColorVertices is a memcpy */
    Vtx *o = buf(n);
    if (!o) return NULL;
    float k = 1.0f - t;
    if (color) {
        const Vtx *p = (const Vtx *)a->data + first, *q = (const Vtx *)b->data + first;
        for (uint32_t i = 0; i < n; i++) {
            o[i].x = k * p[i].x + t * q[i].x; o[i].y = k * p[i].y + t * q[i].y; o[i].z = k * p[i].z + t * q[i].z;
            o[i].nx = k * p[i].nx + t * q[i].nx; o[i].ny = k * p[i].ny + t * q[i].ny; o[i].nz = k * p[i].nz + t * q[i].nz;
            o[i].color = p[i].color; o[i].u = p[i].u; o[i].v = p[i].v;
        }
    } else {
        const float *p = (const float *)a->data + first * 8;
        const float *q = b ? (const float *)b->data + first * 8 : NULL;
        for (uint32_t i = 0; i < n; i++, p += 8) {
            if (q) {
                o[i].x = k * p[0] + t * q[0]; o[i].y = k * p[1] + t * q[1]; o[i].z = k * p[2] + t * q[2];
                o[i].nx = k * p[3] + t * q[3]; o[i].ny = k * p[4] + t * q[4]; o[i].nz = k * p[5] + t * q[5];
                q += 8;
            } else {
                o[i].x = p[0]; o[i].y = p[1]; o[i].z = p[2]; o[i].nx = p[3]; o[i].ny = p[4]; o[i].nz = p[5];
            }
            o[i].color = 0xffffffff; o[i].u = p[6]; o[i].v = p[7];
        }
    }
    return o;
}

/* DrawModelHierarchy(model, id, lod_scale, ortho) */
long TC SLOT(ras, 75)(void *self, uint8_t *m, unsigned long id, float lod_scale, unsigned char ortho)
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    uint8_t *vp = (uint8_t *)rc;                   /* the record starts with the GEViewport */
    if (!s->dev) return GE_LOST;
    if (!m || g_depth >= MAXDEPTH) return GE_OK;

    const float *parent = NULL; float pscale = 1.0f;
    if (g_depth) { parent = g_stk[g_depth - 1].m; pscale = g_stk[g_depth - 1].scale; }
    else {
        ge_vector *es = E.Ras_sTransformStack;
        if (es && es->first && (uint8_t *)es->last - (uint8_t *)es->first >= 8) {
            uint8_t *top = (uint8_t *)es->last - 8;
            parent = *(const float **)top; pscale = F(top, 4);
        }
    }
    float *xf = g_stk[g_depth].m;
    float scale;
    if (!parent) { memcpy(xf, m + 0x88, 64); scale = F(m, 0x128); }
    else { E.Xform_Apply(parent, m + 0x88, xf); scale = F(m, 0x128) * pscale; }
    g_stk[g_depth].scale = scale;
    g_depth++;

    long rv = GE_OK;
    unsigned char vis = 0, clip = 0;
    g_st.nodes++;
    if (parent && g_depth > 1) g_st.children++;
    if (!ortho) E.Ras_IsPerspModelVisible(self, m, scale, vp, xf, &vis, &clip);
    else E.Ras_IsOrthoModelVisible(self, m, vp, xf, &vis, &clip);

    uint32_t nlod = U(m, 0x154), nmat = U(m, 0x144);
    if (vis && nlod && nmat) {
        uint32_t lod = 0;
        if (!parent) {                             /* only the root picks a level of detail */
            float w = F(vp, 0x18) - F(vp, 0x14);   /* viewport right - left */
            float px = E.Ras_GetPixelSize(self, m, vp, xf, scale, ortho);
            float f = 800.0f / w * px / lod_scale;
            if (!(f <= 1.0f)) f = 1.0f;           /* DX7 fcomp/jae: NaN also becomes 1, i.e. LOD 0 */
            lod = (uint32_t)lrintf((1.0f - f) * (float)nlod);
            if (lod >= nlod - 1) lod = nlod - 1;
        }
        D3DMATRIX wm;
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) wm.m[i][j] = xf[j * 4 + i];   /* ConvertToD3DMatrix */
        IDirect3DDevice9_SetTransform(s->dev, D3DTS_WORLD, &wm);
        d7_rs(s, 136, clip != 0);                  /* CLIPPING */

        g_st.vis++;
        if (lod) g_st.lod_gt0++;
        if (F(m, 0x130) != 0.0f) g_st.blend++;
        PArray *pa = ((PArray **)P(m, 0x100))[lod];
        VArray **fr = (VArray **)P(m, 0x104);
        int color = fr && is_varray(fr[0]) && fr[0]->color;
        D3DMATERIAL9 mt; memset(&mt, 0, sizeof mt);
        for (uint32_t i = 0; i < nmat && pa && fr; i++) {
            uint8_t *mat = ((uint8_t **)P(m, 0x108))[i];
            if (!mat) continue;
            uint32_t np = ((uint32_t *)P(mat, 0x30))[lod];
            if (!np) continue;
            uint32_t p0 = ((uint32_t *)P(mat, 0x2c))[lod];
            rc->scene_polys += np;
            void **texs = (void **)P(mat, 0x24);
            ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, texs ? texs[id] : NULL, id);
            mt.Diffuse = (D3DCOLORVALUE){F(mat, 0x18), F(mat, 0x1c), F(mat, 0x20), F(m, 0x12c) * F(mat, 0x44)};
            mt.Ambient = (D3DCOLORVALUE){F(mat, 0x18), F(mat, 0x1c), F(mat, 0x20), 1.0f};
            IDirect3DDevice9_SetMaterial(s->dev, &mt);
            const Vtx *v = gather(m, mat, fr, color);
            if (!v || p0 + np > pa->count) {
                g_st.skipped++;
                if (g_logged < 10) {
                    g_logged++;
                    d9log("model %p: material %u skipped (frame %u/%u verts %u+%u, polys %u+%u of %u)", (void *)m, i,
                          U(m, 0x134), U(m, 0x138), U(mat, 0x34), U(mat, 0x38), p0, np, pa->count);
                }
                continue;
            }
            IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
            if (g_opt_water >= 3) {
                wrec_draw(s, g_wsky ? 2 : 1, v, U(mat, 0x38), pa->idx + p0 * 3, np);
                if (!g_wsky && wdefer(s, D3DPT_TRIANGLELIST, v, U(mat, 0x38), pa->idx + p0 * 3, np)) continue;   /* an on-top overlay: after the water */
            }
            if (g_w3hide && !g_wsky) continue;
            ck_probe(s, "model");
            ms_gpu(s);
            HRESULT hr = IDirect3DDevice9_DrawIndexedPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, 0, U(mat, 0x38), np,
                                                                 pa->idx + p0 * 3, D3DFMT_INDEX16, v, sizeof(Vtx));
            if (FAILED(hr)) rv = GE_FAIL;
            g_frame_mats++;
            if (color) g_st.color++; else g_st.std++;
        }
        if (g_logged < 3 && !parent) {
            g_logged++;
            d9log("model %p: %u materials, %u lods (lod %u), %u children, %u frames blend %.2f, %s vertices, scale %.3f, opacity %.2f",
                  (void *)m, nmat, nlod, lod, U(m, 0x13c), U(m, 0x134), F(m, 0x130), color ? "colour" : "standard",
                  scale, F(m, 0x12c));
        }
    }
    for (uint32_t i = 0; i < U(m, 0x13c) && rv == GE_OK; i++)
        rv = ((drawmodel_t)VT(self)[75])(self, ((void **)P(m, 0xfc))[i], id, lod_scale, ortho);
    g_depth--;
    return rv;
}

/* Draw(GEModel*, id, lod_scale, ortho): Set3DMode, then the hierarchy */
long TC SLOT(ras, 19)(void *self, uint8_t *m, unsigned long id, float lod_scale, unsigned char ortho)
{
    DevState *s = dst(R, id);
    if (!s->dev) return GE_LOST;
    LONGLONG t0 = prof_now();
    EnterCriticalSection(&R->cs);
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    ras_set3d(R, id);
    uint32_t mats = g_frame_mats;
    long rv = ((drawmodel_t)VT(self)[75])(self, m, id, lod_scale, ortho);
    /* leave a neutral world transform for whoever draws next (dreXmod draws with leftover state) */
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_WORLD, &IDENT);
    g_frame_models++;
    static int nlog;
    if (g_frame_models % 20000 == 0 && nlog < 6) {
        nlog++;
        d9log("models: %u root draws (%u sky), %u nodes, %u visible, %u children, %u blended, %u at lod>0, "
              "materials %u colour / %u standard, %u skipped", g_frame_models, g_st.sky, g_st.nodes, g_st.vis,
              g_st.children, g_st.blend, g_st.lod_gt0, g_st.color, g_st.std, g_st.skipped);
    }
    LeaveCriticalSection(&R->cs);
    prof_add(P_MODEL, t0, g_frame_mats - mats);
    return rv;
}

int g_wsky;
/* DrawSky: DX7 just calls Draw(GEModel*) through the vtable and returns 0 */
long TC SLOT(ras, 24)(void *self, uint8_t *m, unsigned long id, float lod_scale, unsigned char ortho)
{
    g_st.sky++;
    g_wsky = 1;                                   /* water3 records the sky separately */
    ((drawmodel_t)VT(self)[19])(self, m, id, lod_scale, ortho);
    g_wsky = 0;
    return GE_OK;
}
