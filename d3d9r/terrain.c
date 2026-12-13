/* Terrain: lights and ambient, per-vertex terrain lighting, camera transform + culling into the
 * engine's per-material triangle lists, and the terrain draw. Ported from DX7HRTnLDisplay.dll
 * (DX7Rasterizer::AddLight/UpdateLight/RemoveLight/RemoveAllLights/SetAmbientColor/
 * SetAmbientIntensity/Light/TransformToCamera/Draw(GETerrainMesh)/DrawTerrainMaterial).
 *
 * GETerrainMesh fields used (byte offsets):
 *   0x008  std::map<GETexture*, ulong> head: tree nodes {left, parent, right, key 0x0c, value 0x10, isnil 0x15}
 *   0x014  vector<Material> terrain (0x34 each), 0x050 the same for water
 *            Material +0x08/+0x0c all triangles (begin/end), +0x18/+0x1c unclipped list,
 *            +0x28/+0x2c clipped list (null-terminated, count in the last slot)
 *   0x020  vector of lights the mesh cares about (Light does nothing when empty)
 *   0x080/0x090, 0x0a0/0x0b0  extra point lists: dst pointers / world points (12 bytes)
 *   0x0bc  water colour; 0x0c8 material colour table (12 bytes each)
 *   0x8d728 terrain vertices, 0x12ba90 water vertices: 101 x 101 window, column stride 0xfc8, row 0x28
 *            Vert +0x00 camera-space xyz, +0x0c rgb, +0x18 shade, +0x20 outcode, +0x24 float *shade
 *   0x18f47c per-row height table (12 bytes: first column, ?, entries of 12 bytes: h, float *normal, material)
 *   0x18f484 blend layer count, 0x18f48c water present
 *   0x1905b8/bc visible columns/rows - 2, 0x1905c0/c4 first visible column/row
 *   0x1905ec visible flags, 0x192dc5 water flags (101 per column)
 */
#include "d9r.h"
#include <math.h>

#define R ((Ras *)self)
#define VT(obj) (*(void ***)(obj))
#define F(p, o) (*(float *)((uint8_t *)(p) + (o)))
#define U(p, o) (*(uint32_t *)((uint8_t *)(p) + (o)))
#define P(p, o) (*(uint8_t **)((uint8_t *)(p) + (o)))

typedef struct { float x, y, z; } V3;
typedef struct { V3 pt, n; } Plane;               /* GE3DPlane: a point and a normal */

static uint8_t g_light_on[8];
static float g_wave_t;                            /* DX7 kept this in a global, too */

static const D3DMATRIX IDENT = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
static void xpose(D3DMATRIX *out, const float *m)
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) out->m[i][j] = m[j * 4 + i];
}
static int rnd(float f) { return (int)lrintf(f); }
static DWORD c255(float f) { int v = rnd(f * 255.0f); return v < 0 ? 0 : v > 255 ? 255 : (DWORD)v; }

/* ---------------------------------------------------------------- ambient and lights */
static void push_ambient(void *self, unsigned long id)
{
    DevState *s = dst(R, id);
    float *a = &R->base.ambient_scaled.r;
    if (s->dev) d7_rs(s, 139, 0xff000000 | c255(a[0]) << 16 | c255(a[1]) << 8 | c255(a[2]));   /* AMBIENT */
}
void TC SLOT(ras, 40)(void *self, const GEColor *c, unsigned long id)         /* SetAmbientColor */
{
    const float *f = (const float *)c;
    float k = R->base.ambient_intensity;
    R->base.ambient_color = (ge_rgb){f[0], f[1], f[2]};
    R->base.ambient_scaled = (ge_rgb){f[0] * k, f[1] * k, f[2] * k};
    push_ambient(self, id);
}
void TC SLOT(ras, 41)(void *self, float k, unsigned long id)                  /* SetAmbientIntensity */
{
    ge_rgb c = R->base.ambient_color;
    R->base.ambient_intensity = k;
    R->base.ambient_scaled = (ge_rgb){c.r * k, c.g * k, c.b * k};
    push_ambient(self, id);
}

long TC SLOT(ras, 68)(void *self, unsigned long i, uint8_t *l, unsigned long id)   /* UpdateLight */
{
    if (i >= 8 || !g_light_on[i]) return 9;
    DevState *s = dst(R, id);
    if (!s->dev) return GE_FAIL;
    D3DLIGHT9 d; memset(&d, 0, sizeof d);
    d.Type = U(l, 0x70) ? D3DLIGHT_DIRECTIONAL : D3DLIGHT_POINT;
    d.Diffuse.r = F(l, 0x0c); d.Diffuse.g = F(l, 0x10); d.Diffuse.b = F(l, 0x14);
    d.Position.x = F(l, 0x18); d.Position.y = F(l, 0x1c); d.Position.z = F(l, 0x20);
    d.Direction.x = -F(l, 0x30); d.Direction.y = -F(l, 0x34); d.Direction.z = -F(l, 0x38);
    d.Attenuation0 = F(l, 0x48); d.Attenuation1 = F(l, 0x4c); d.Attenuation2 = F(l, 0x50);
    d.Range = F(l, 0x58);
    return FAILED(IDirect3DDevice9_SetLight(s->dev, i, &d)) ? GE_FAIL : GE_OK;
}
long TC SLOT(ras, 2)(void *self, void *l, unsigned long id, unsigned long *out)    /* AddLight */
{
    unsigned long i = 0;
    while (i < 8 && g_light_on[i]) i++;
    *out = i;
    if (i >= 8) return 7;
    g_light_on[i] = 1;
    long rv = ((long (TC *)(void *, unsigned long, void *, unsigned long))VT(self)[68])(self, i, l, id);
    DevState *s = dst(R, id);
    if (rv == GE_OK && s->dev && FAILED(IDirect3DDevice9_LightEnable(s->dev, i, TRUE))) rv = GE_FAIL;
    return rv;
}
long TC SLOT(ras, 36)(void *self, unsigned long i, unsigned long id)          /* RemoveLight */
{
    if (i >= 8 || !g_light_on[i]) return 9;
    g_light_on[i] = 0;
    DevState *s = dst(R, id);
    return s->dev && FAILED(IDirect3DDevice9_LightEnable(s->dev, i, FALSE)) ? GE_FAIL : GE_OK;
}
long TC SLOT(ras, 35)(void *self, unsigned long id)                           /* RemoveAllLights */
{
    for (unsigned long i = 0; i < 8; i++)
        ((long (TC *)(void *, unsigned long, unsigned long))VT(self)[36])(self, i, id);
    return GE_OK;
}

/* ---------------------------------------------------------------- vertex lighting */
void TC SLOT(ras, 34)(void *self, uint8_t *m, unsigned long id)               /* Light(GETerrainMesh&) */
{
    if (!P(m, 0x24) || P(m, 0x28) == P(m, 0x24)) return;
    DevState *s = dst(R, id);
    struct { float r, g, b, dx, dy, dz; } L[8];
    int nl = 0;
    for (DWORD i = 0; i < 8 && s->dev; i++) {
        D3DLIGHT9 d;
        if (!g_light_on[i] || FAILED(IDirect3DDevice9_GetLight(s->dev, i, &d))) continue;
        if (d.Type != D3DLIGHT_DIRECTIONAL || (d.Diffuse.r == 0 && d.Diffuse.g == 0 && d.Diffuse.b == 0)) continue;
        L[nl].r = d.Diffuse.r; L[nl].g = d.Diffuse.g; L[nl].b = d.Diffuse.b;
        L[nl].dx = -d.Direction.x; L[nl].dy = -d.Direction.y; L[nl].dz = -d.Direction.z;
        nl++;
    }
    ge_rgb amb = R->base.ambient_scaled;
    ge_rgb water = amb;                            /* water: lit by the vertical part of each light */
    for (int k = 0; k < nl; k++)
        if (L[k].dz > 0) { water.r += L[k].r * L[k].dz; water.g += L[k].g * L[k].dz; water.b += L[k].b * L[k].dz; }
    E.Color_Normalize(&water);

    uint32_t col0 = U(m, 0x1905c0), row0 = U(m, 0x1905c4);
    uint32_t col1 = U(m, 0x1905b8) + 2 + col0, row1 = U(m, 0x1905bc) + 2 + row0;
    for (uint32_t r = row0; r < row1; r++) {
        uint8_t *row = P(m, 0x18f47c) + r * 12;
        for (uint32_t c = col0; c < col1; c++) {
            uint32_t k = (c - col0) * 101 + (r - row0);
            if (!m[0x1905ec + k]) continue;
            uint8_t *h = *(uint8_t **)(row + 8) + (c - *(uint32_t *)row) * 12;
            const float *n = *(float **)(h + 4);
            ge_rgb C = amb;
            for (int j = 0; j < nl; j++) {
                float d = n[0] * L[j].dx + n[1] * L[j].dy + n[2] * L[j].dz;
                if (d > 0) { C.r += L[j].r * d; C.g += L[j].g * d; C.b += L[j].b * d; }
            }
            E.Color_Normalize(&C);
            const float *mc = (const float *)(m + 0xc8 + h[8] * 12);
            float *v = (float *)(m + 0x8d734 + (c - col0) * 0xfc8 + (r - row0) * 0x28);
            v[0] = mc[0] * C.r; v[1] = mc[1] * C.g; v[2] = mc[2] * C.b;
            if (m[0x192dc5 + k]) {
                float *w = (float *)(m + 0x12ba9c + (c - col0) * 0xfc8 + (r - row0) * 0x28);
                w[0] = F(m, 0xbc) * water.r; w[1] = F(m, 0xc0) * water.g; w[2] = F(m, 0xc4) * water.b;
            }
        }
    }
}

/* ---------------------------------------------------------------- camera transform and culling */
static uint32_t outcode(const float *v, const uint8_t *vp, const Plane *pl, int ortho, float znear, float zfar)
{
    uint32_t o = v[1] <= znear;
    if (zfar <= v[1]) o |= 2;
    if (!ortho) {
        for (int i = 0; i < 4; i++) if (E.Plane_IsBelow(&pl[i], v)) o |= 4u << i;
    } else {
        float k = F(vp, 0x27c);
        if (v[0] <= F(vp, 4)) o |= 4;
        if (F(vp, 8) <= v[0]) o |= 8;
        if (-(F(vp, 0xc) * k) <= v[2]) o |= 0x10;
        if (v[2] <= -(F(vp, 0) * k)) o |= 0x20;
    }
    return o;
}

static void build_lists(uint8_t *mats, uint8_t *end)
{
    for (uint8_t *e = mats; e && e < end; e += 0x34) {
        void ***tri = (void ***)P(e, 8), ***tend = (void ***)P(e, 0xc);
        void ***in = (void ***)P(e, 0x18), ***clip = (void ***)P(e, 0x28);
        uint32_t ni = 0, nc = 0;
        for (void ***t = tri; tri && t < tend; t++) {
            uint8_t **T = (uint8_t **)*t;
            uint32_t o0 = U(T[0], 0x20), o1 = U(T[1], 0x20), o2 = U(T[2], 0x20);
            int cnt = (o0 != 0) + (o1 != 0) + (o2 != 0);
            uint32_t a = o0 & o1 & o2;
            if (cnt == 0) in[ni++] = (void **)T;
            else if (cnt != 3 || a == 0 || a == 0x3f) clip[nc++] = (void **)T;
        }
        clip[nc] = NULL;
        in[ni] = NULL;
        ((uint32_t *)P(e, 0x2c))[-1] = nc;
        ((uint32_t *)P(e, 0x1c))[-1] = ni;
    }
}

void TC SLOT(ras, 67)(void *self, uint8_t *m, uint8_t *vp, float dt, unsigned char water_only, unsigned char ortho)
{
    if (!E.Mesh_VisibleRows(m)) return;           /* TransformToCamera */
    Plane pl[4];
    memcpy(&pl[0], vp + 0x50, sizeof(Plane));
    memcpy(&pl[1], vp + 0x68, sizeof(Plane));
    float znear = F(vp, 0x264), zfar = F(vp, 0x270);
    /* DX7 0x100077ef: the engine's UMTan/UMArcTan/UMCos, not libm (their approximations move the culling planes) */
    float a = E.UMArcTan((float)((double)F(vp, 0x268) * (double)E.UMTan(F(vp, 0x25c) * 0.5f) / ((double)F(vp, 0x26c) - 1.0)));
    V3 n = {0, E.UMCos(1.5707964f - a), E.UMCos(a)};
    E.Vec_Normalize(&n);                           /* DX7 calls GEVector::Normalize here */
    pl[3] = (Plane){{0, 0, 0}, n};
    pl[2] = (Plane){{0, 0, 0}, {n.x, n.y, -n.z}};

    float *rip = R->base.water_ripple;            /* speed, water amplitude, shore amplitude */
    if (!((rip[0] != 0 && F(m, 0x18f48c) != 0) || !water_only)) return;
    g_wave_t += dt * rip[0];

    uint32_t col0 = U(m, 0x1905c0), row0 = U(m, 0x1905c4);
    uint32_t col1 = U(m, 0x1905b8) + 2 + col0, row1 = U(m, 0x1905bc) + 2 + row0;
    const uint8_t *cam = vp + 0xf0;
    for (uint32_t r = row0; r < row1; r++) {
        uint8_t *row = P(m, 0x18f47c) + r * 12;
        for (uint32_t c = col0; c < col1; c++) {
            uint32_t k = (c - col0) * 101 + (r - row0);
            if (!m[0x1905ec + k]) continue;
            float h = *(float *)(*(uint8_t **)(row + 8) + (c - *(uint32_t *)row) * 12);
            int wat = m[0x192dc5 + k];
            if (water_only && !(h < 0 || wat)) continue;
            float x = (float)c, y = (float)r;
            float sn = (float)sin((double)(x * y + g_wave_t));
            uint32_t off = (c - col0) * 0xfc8 + (r - row0) * 0x28;
            if (!water_only || h < -0.5f) {
                V3 p = {x, y, h < -0.5f ? h - sn * rip[2] : h};
                float *v = (float *)(m + 0x8d728 + off);
                E.Xform_ApplyPt(cam, &p, v);
                U(v, 0x20) = outcode(v, vp, pl, ortho, znear, zfar);
            }
            if (wat) {
                V3 p = {x, y, h >= 0 ? (sn - 1.0f) * rip[1] * 0.5f : sn * rip[1]};
                float *v = (float *)(m + 0x12ba90 + off);
                E.Xform_ApplyPt(cam, &p, v);
                U(v, 0x20) = outcode(v, vp, pl, ortho, znear, zfar);
            }
        }
    }
    if (!water_only) {
        for (int L = 0; L < 2; L++) {
            uint8_t *pts = P(m, L ? 0xb0 : 0x90), *pend = P(m, L ? 0xb4 : 0x94);
            void **dsts = (void **)P(m, L ? 0xa0 : 0x80);
            if (!pts) continue;
            uint32_t cnt = (uint32_t)(pend - pts) / 12;
            for (uint32_t i = 0; i < cnt; i++) E.Xform_ApplyPt(cam, pts + i * 12, dsts[i]);
        }
    }
    build_lists(P(m, 0x14), P(m, 0x18));
    build_lists(P(m, 0x50), P(m, 0x54));
}

/* ---------------------------------------------------------------- drawing */
#define BATCH 2400
static Vtx g_vb[BATCH];

/* DrawTerrainMaterial(viewport, triangle list, id): vertex colour = material rgb * shade, alpha from
 * the triangle (or, where it has none, 1 - shade over black) */
long TC SLOT(ras, 80)(void *self, void *vp, uint8_t *list, unsigned long id)
{
    DevState *s = dst(R, id);
    uint8_t ***t = (uint8_t ***)P(list, 4);
    if (!s->dev || !t) return GE_OK;
    uint32_t n = 0;
    HRESULT hr = 0;
    for (;; t++) {
        uint8_t **T = *t;
        if (T && n + 3 <= BATCH) {
            float shade[3], al[3];
            int keep = 0;
            for (int i = 0; i < 3; i++) {
                uint8_t *V = T[i];
                shade[i] = F(V, 0x18) >= 0 ? F(V, 0x18) : **(float **)(V + 0x24);
                float ta = F(T, 0xc + i * 4);
                al[i] = ta >= 0 ? ta : 1.0f - shade[i];
                if (shade[i] < 1.0f || al[i] > 0) keep = 1;
            }
            if (!keep) continue;
            for (int i = 0; i < 3; i++) {
                uint8_t *V = T[i];
                Vtx *o = &g_vb[n++];
                o->x = F(V, 0); o->y = F(V, 4); o->z = F(V, 8);
                o->nx = o->ny = o->nz = 0;
                DWORD A = (DWORD)rnd(al[i] * 255.0f) & 0xff;
                if (F(T, 0xc + i * 4) >= 0)
                    o->color = A << 24 | ((DWORD)rnd(F(V, 0xc) * shade[i] * 255.0f) & 0xff) << 16 |
                               ((DWORD)rnd(F(V, 0x10) * shade[i] * 255.0f) & 0xff) << 8 |
                               ((DWORD)rnd(F(V, 0x14) * shade[i] * 255.0f) & 0xff);
                else
                    o->color = A << 24;
                o->u = F(T, 0x18 + i * 8); o->v = F(T, 0x1c + i * 8);
            }
            continue;
        }
        if (n) {
            if (g_opt_water >= 3 && g_wrec_terrain) wrec_draw(s, 0, g_vb, n, NULL, n / 3);
            ck_probe(s, "terrain");
            ms_gpu(s);
            hr = IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, n / 3, g_vb, sizeof(Vtx));
            n = 0;
        }
        if (!T) break;
        t--;                                       /* batch was full: redo this triangle */
    }
    return FAILED(hr) ? GE_FAIL : GE_OK;
}

/* the transform set every terrain-space draw loads: identity world, y/z swap as the view (vertices
 * are already in camera space), and one of the two projections */
void terrain_xforms(DevState *s, GEScreenRecord *rc, int alt_proj)
{
    static const D3DMATRIX SWAPYZ = {{{1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 1}}};
    D3DMATRIX p;
    xpose(&p, (const float *)(rc->viewport + (alt_proj ? 0x1b0 : 0x1f0)));
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_WORLD, &IDENT);
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_VIEW, &SWAPYZ);
    IDirect3DDevice9_SetTransform(s->dev, D3DTS_PROJECTION, &p);
    s->mode2d = 0; s->mode3d = 0;                  /* whoever draws next sets its own transforms */
}

/* DrawWater(mesh, id, alt_proj) (0x10006fcc): the water materials (mesh +0x50, 0x34 each, texture in
 * the first field) through DrawTerrainMaterial, unclipped list then clipped list, on the water
 * vertices TransformToCamera and Light already filled. Blending is whatever the engine set. */
static int g_water_logged;
long TC SLOT(ras, 27)(void *self, uint8_t *m, unsigned long id, unsigned char alt_proj)
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    if (!s->dev) return GE_LOST;
    if (!E.Mesh_VisibleRows(m)) return GE_OK;
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;
    terrain_xforms(s, rc, alt_proj);
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    uint8_t *mats = P(m, 0x50);
    uint32_t n = mats ? (uint32_t)(P(m, 0x54) - mats) / 0x34 : 0;
    long rv = GE_OK;
    uint32_t polys = 0;
    if (g_opt_water && n) {                       /* the enhanced water option (water.c); classic: below, as DX7 */
        for (uint32_t i = 0; i < n; i++) {
            uint8_t *e = mats + i * 0x34;
            uint32_t np = ((uint32_t *)P(e, 0x1c))[-1] + ((uint32_t *)P(e, 0x2c))[-1];
            rc->scene_polys += np; polys += np;
        }
        if (water_draw(self, s, rc, m, mats, n, id)) n = 0;
        else for (uint32_t i = 0; i < n; i++) {   /* shaders unavailable: undo the count, draw classic */
            uint8_t *e = mats + i * 0x34;
            rc->scene_polys -= ((uint32_t *)P(e, 0x1c))[-1] + ((uint32_t *)P(e, 0x2c))[-1];
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        uint8_t *e = mats + i * 0x34;
        uint32_t np = ((uint32_t *)P(e, 0x1c))[-1] + ((uint32_t *)P(e, 0x2c))[-1];
        rc->scene_polys += np; polys += np;
        ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, *(void **)e, id);
        IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
        d7_rs(s, 136, FALSE);
        ((long (TC *)(void *, void *, void *, unsigned long))VT(self)[80])(self, rc, e + 0x14, id);
        d7_rs(s, 136, TRUE);
        rv = ((long (TC *)(void *, void *, void *, unsigned long))VT(self)[80])(self, rc, e + 0x24, id);
    }
    R->d7[id < MAX_SCREENS ? id : 0].mode3d = 1;   /* DX7 sets +0x6d: camera transforms need reloading */
    if (g_water_logged < 3) {
        g_water_logged++;
        d9log("water: %u materials, %u polygons, ripple %.3f/%.3f/%.3f, present %.0f", n, polys,
              R->base.water_ripple[0], R->base.water_ripple[1], R->base.water_ripple[2], F(m, 0x18f48c));
    }
    return rv;
}

/* No visible tile rows (DX7 0x10004f04, the GetNumVisibleTileRows == 0 branch): an opaque black ground plane
 * around the camera, out to the far distance, in camera space. Each step is rounded to a float where DX7 stores
 * one (x87 at 53-bit precision, then fstp). */
static float fm(float a, float b) { return (float)((double)a * (double)b); }
static float fa(float a, float b) { return (float)((double)a + (double)b); }
static long ground_plane(void *self, DevState *s, GEScreenRecord *rc, unsigned long id)
{
    static int logged;
    const uint8_t *vp = rc->viewport;
    V3 up = {0, 1, 0}, rt = {1, 0, 0}, F3, R3;
    E.Xform_ApplyVec(vp + 0xb0, &up, &F3); F3.z = 0; E.Vec_Normalize(&F3);   /* horizontal forward */
    E.Xform_ApplyVec(vp + 0xb0, &rt, &R3); R3.z = 0; E.Vec_Normalize(&R3);   /* horizontal right */
    float cx = F(vp, 0xbc), cy = F(vp, 0xcc), zf = F(vp, 0x270);
    float z2 = fm(zf, zf);
    float d = (float)sqrt((double)z2 + (double)z2);
    /* the near edge is 7.071067 ahead of the camera position, the far one d ahead; both 1000 to each side */
    float ahead[3] = {0.0f, 7.071066856384277f, d};
    V3 P[6];
    for (int k = 0; k < 3; k++) {
        float qx = k ? fa(fm(F3.x, ahead[k]), cx) : cx, qy = k ? fa(fm(F3.y, ahead[k]), cy) : cy, qz = k ? fm(F3.z, ahead[k]) : 0.0f;
        for (int side = 0; side < 2; side++) {
            float w = side ? 1000.0f : -1000.0f;
            V3 p = {fa(fm(R3.x, w), qx), fa(fm(R3.y, w), qy), k ? fa(fm(R3.z, w), qz) : fm(R3.z, w)};
            E.Xform_ApplyPt(vp + 0xf0, &p, &P[k * 2 + side]);
        }
    }
    rc->scene_polys += 4;
    ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, NULL, id);
    d7_rs(s, 136, TRUE);
    static const int order[12] = {2, 3, 0, 3, 1, 0, 4, 5, 2, 5, 3, 2};
    Vtx v[12];
    for (int i = 0; i < 12; i++) v[i] = (Vtx){P[order[i]].x, P[order[i]].y, P[order[i]].z, 0, 0, 0, 0xff000000, 0, 0};
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, 4, v, sizeof(Vtx));
    if (logged < 3) { logged++; d9log("terrain: no visible rows, black ground plane drawn (as DX7)"); }
    return GE_OK;
}

static int g_terrain_logged;
long TC SLOT(ras, 14)(void *self, uint8_t *m, unsigned long id, unsigned char alt_proj)   /* Draw(GETerrainMesh&) */
{
    DevState *s = dst(R, id);
    GEScreenRecord *rc = rec(R, id);
    if (!s->dev) return GE_LOST;
    if (!s->in_scene && SUCCEEDED(IDirect3DDevice9_BeginScene(s->dev))) s->in_scene = 1;

    terrain_xforms(s, rc, alt_proj);
    if (!E.Mesh_VisibleRows(m)) return ground_plane(self, s, rc, id);
    IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
    if (g_opt_water >= 3) { wrec_main(rc); g_wrec_terrain = 1; }

    uint8_t *mats = P(m, 0x14);
    uint32_t nmats = mats ? (uint32_t)(P(m, 0x18) - mats) / 0x34 : 0;
    uint32_t layers = U(m, 0x18f484);
    uint8_t *head = P(m, 8);
    int ntex = 0;
    for (int pass = 0; pass < 2; pass++) {
        uint8_t *node = *(uint8_t **)head;         /* leftmost = begin */
        while (node != head) {
            uint32_t mi = U(node, 0x10);
            int first = layers && mi < 9 && mi > 0;
            if ((pass == 0) == first && mi < nmats) {
                uint8_t *e = mats + mi * 0x34;
                rc->scene_polys += ((uint32_t *)P(e, 0x1c))[-1] + ((uint32_t *)P(e, 0x2c))[-1];
                ((void (TC *)(void *, void *, unsigned long))VT(self)[61])(self, *(void **)(node + 0xc), id);
                IDirect3DDevice9_SetFVF(s->dev, VTX_FVF);
                d7_rs(s, 136, FALSE);
                ((long (TC *)(void *, void *, void *, unsigned long))VT(self)[80])(self, rc, e + 0x14, id);
                d7_rs(s, 136, TRUE);
                ((long (TC *)(void *, void *, void *, unsigned long))VT(self)[80])(self, rc, e + 0x24, id);
                ntex++;
            }
            /* in-order successor in the map's tree */
            uint8_t *rgt = *(uint8_t **)(node + 8);
            if (!rgt[0x15]) {
                node = rgt;
                while (!(*(uint8_t **)node)[0x15]) node = *(uint8_t **)node;
            } else {
                uint8_t *par;
                while (!(par = *(uint8_t **)(node + 4))[0x15] && node == *(uint8_t **)(par + 8)) node = par;
                node = par;
            }
        }
    }
    g_wrec_terrain = 0;
    if (g_terrain_logged < 3) {
        g_terrain_logged++;
        d9log("terrain: %u materials, %d drawn, %u layers, window %ux%u at %u,%u", nmats, ntex, layers,
              U(m, 0x1905b8) + 2, U(m, 0x1905bc) + 2, U(m, 0x1905c0), U(m, 0x1905c4));
    }
    return GE_OK;
}
