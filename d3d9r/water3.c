/* "Source-style" water (settings.ini water=3, Video Settings "Water: Source"): planar reflection by replaying
 * the frame's 3D draws with a mirrored view, refraction of the scene behind the water, water thickness from a
 * depth replay, and generated scrolling normal maps. Classic (0) never runs any of this.
 *
 * The camera: the renderer sets every 3D transform itself. Terrain (and water) vertices arrive already in the
 * engine's camera space (TransformToCamera with the viewport's camera transform at +0xf0), drawn with
 * VIEW = y/z swap; models arrive in world space with WORLD = their GEModel transform and VIEW = camera
 * transform x swap (set3d). So every 3D draw is p * W * V * P with a known V, and a reflection about the water
 * plane (n.p = h in view space, n = world up in view space, h = the mean height of the water vertices) is one
 * extra matrix: V' = V * R. An oblique near plane on the water plane (Lengyel) clips what is below the water;
 * winding flips, so cull mode is swapped.
 *
 * The replay list: model.c and DrawTerrainMaterial (terrain only) record each draw while water=3: vertices,
 * indices, WORLD/VIEW, both textures (AddRef'd), material and the render/stage/sampler states that matter.
 * Only draws seen through the main camera are kept (terrain, and models whose VIEW equals the camera view;
 * the HUD portrait and the sky use other views). The engine draws water after terrain and before the models,
 * so the reflection replays this frame's terrain and models drawn so far, plus the previous frame's models
 * that came after the water (one frame old; their world transforms are reused with this frame's camera).
 *
 * Passes at DrawWater: copy the frame so far (refraction), replay mirrored into the reflection target, replay
 * the terrain into an R32F target writing depth below the water plane, then draw the water with a ps_3_0
 * shader. Device state is saved and restored with a state block. All targets are DEFAULT pool and released on
 * reset (water3_gone). MSAA: the frame copy resolves ms_rt (after ms_gpu); the extra targets are single-sample.
 */
#include "d9r.h"
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <d3dcommon.h>

void ras_camview(GEScreenRecord *rc, D3DMATRIX *v);
typedef HRESULT (WINAPI *D3DCompile_t)(const void *, SIZE_T, const char *, const void *, void *, const char *,
                                       const char *, UINT, UINT, void **, void **);

/* ---- tuning (settings.ini [video]) */
static struct { int res, wave, spec, refl, depth, foam, refr, tile, dbg, unlit, nosky; } K = {2, 100, 100, 100, 100, 100, 100, 100, 0, 0, 0};
int g_w3trace;                                    /* ctl w3_trace 1: log the next frame's 3D draws in order */
int g_w3hide;                                     /* ctl w3_hide 1: record models but don't draw them (test: the reflection alone) */
static int g_k_loaded;
static void load_k(void)
{
    char p[MAX_PATH + 40]; snprintf(p, sizeof p, "%s\\d3d9-renderer\\settings.ini", g_dir);
    K.res = GetPrivateProfileIntA("video", "water_reflect_res", 2, p); if (K.res < 1) K.res = 1; if (K.res > 4) K.res = 4;
    K.wave = GetPrivateProfileIntA("video", "water_wave", 100, p);
    K.spec = GetPrivateProfileIntA("video", "water_specular", 100, p);
    K.refl = GetPrivateProfileIntA("video", "water_reflect", 100, p);
    K.depth = GetPrivateProfileIntA("video", "water_depth", 100, p);
    K.foam = GetPrivateProfileIntA("video", "water_foam", 100, p);
    K.refr = GetPrivateProfileIntA("video", "water_refract", 100, p);
    K.tile = GetPrivateProfileIntA("video", "water_tile", 100, p);
    d9log("water3: res 1/%d wave %d spec %d reflect %d depth %d foam %d refract %d tile %d", K.res, K.wave, K.spec,
          K.refl, K.depth, K.foam, K.refr, K.tile);
    g_k_loaded = 1;
}
void water3_ctl(const char *key, int v)
{
    if (!strcmp(key, "wave")) K.wave = v; else if (!strcmp(key, "spec")) K.spec = v; else if (!strcmp(key, "refl")) K.refl = v;
    else if (!strcmp(key, "depth")) K.depth = v; else if (!strcmp(key, "foam")) K.foam = v; else if (!strcmp(key, "refr")) K.refr = v;
    else if (!strcmp(key, "tile")) K.tile = v; else if (!strcmp(key, "dbg")) K.dbg = v;
    else if (!strcmp(key, "unlit")) K.unlit = v;
    else if (!strcmp(key, "nosky")) K.nosky = v;
    else if (!strcmp(key, "trace")) g_w3trace = v ? 1 : 0;
    else if (!strcmp(key, "hide")) g_w3hide = v;
    d9log("water3: %s %d", key, v);
}

/* ---- the replay list */
static const D3DRENDERSTATETYPE RSL[] = {
    D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC, D3DRS_ALPHATESTENABLE, D3DRS_ALPHAREF, D3DRS_ALPHAFUNC,
    D3DRS_ALPHABLENDENABLE, D3DRS_SRCBLEND, D3DRS_DESTBLEND, D3DRS_CULLMODE, D3DRS_SHADEMODE, D3DRS_FOGENABLE,
    D3DRS_FOGCOLOR, D3DRS_FOGTABLEMODE, D3DRS_FOGVERTEXMODE, D3DRS_FOGSTART, D3DRS_FOGEND, D3DRS_RANGEFOGENABLE,
    D3DRS_TEXTUREFACTOR, D3DRS_LIGHTING, D3DRS_AMBIENT, D3DRS_COLORVERTEX, D3DRS_NORMALIZENORMALS,
    D3DRS_SPECULARENABLE, D3DRS_DIFFUSEMATERIALSOURCE, D3DRS_SPECULARMATERIALSOURCE, D3DRS_AMBIENTMATERIALSOURCE,
    D3DRS_EMISSIVEMATERIALSOURCE};
#define NRS (sizeof RSL / sizeof RSL[0])
static const D3DTEXTURESTAGESTATETYPE TSL[] = {D3DTSS_COLOROP, D3DTSS_COLORARG1, D3DTSS_COLORARG2, D3DTSS_ALPHAOP,
    D3DTSS_ALPHAARG1, D3DTSS_ALPHAARG2, D3DTSS_TEXCOORDINDEX, D3DTSS_TEXTURETRANSFORMFLAGS};
#define NTS 8
static const D3DSAMPLERSTATETYPE SSL[] = {D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV, D3DSAMP_MAGFILTER, D3DSAMP_MINFILTER, D3DSAMP_MIPFILTER};
#define NSS 5

typedef struct {
    D3DMATRIX w, v;
    IDirect3DBaseTexture9 *tex[2];
    D3DMATERIAL9 mt;
    DWORD rs[NRS], ts[2][NTS], ss[2][NSS];
    uint32_t v0, nv, i0, nprim;
    uint8_t world;
    uint8_t ontop;                /* drawn with the viewport's depth range 0..0 (selection rings): not reflected */
    uint16_t lset;                /* lights in force when it was drawn (models only) */
} Rec;
typedef struct { D3DLIGHT9 l[8]; BOOL on[8]; } LSet;
typedef struct {
    Rec *r; uint32_t n, cap;
    Vtx *v; uint32_t nv, vcap;
    uint16_t *ix; uint32_t ni, icap;
    uint32_t water_at; int has_main, water_done; D3DMATRIX vmain;
    LSet *ls; uint32_t nls, lscap;
} List;
static List g_l[2];
static int g_cur;
static IDirect3DDevice9 *g_rdev;
int g_wrec_terrain;

static void list_clear(List *l)
{
    for (uint32_t i = 0; i < l->n; i++)
        for (int k = 0; k < 2; k++) if (l->r[i].tex[k]) IDirect3DBaseTexture9_Release(l->r[i].tex[k]);
    l->n = l->nv = l->ni = 0; l->water_at = 0; l->has_main = 0; l->water_done = 0; l->nls = 0;
}

/* On-top overlays (viewport depth 0..0: selection rings, health bars, area rings) drawn before the water would end
 * up under it, seen only through the refraction. While the water is on screen they are held back, each with a
 * captured copy of the whole device state, and drawn after it. */
#define NDEFER 256
typedef struct { IDirect3DStateBlock9 *sb; D3DPRIMITIVETYPE pt; uint32_t v0, nv, i0, ni, nprim; } Def;
static Def g_def[NDEFER];
static uint32_t g_ndef, g_nsb;
static Vtx *g_dv; static uint32_t g_dnv, g_dvcap;
static uint16_t *g_di; static uint32_t g_dni, g_dicap;
static IDirect3DDevice9 *g_ddev;
static int g_prev_water;                          /* the last frame drew Source water */
static int grow(void **p, uint32_t *cap, uint32_t need, size_t sz);
static IDirect3DStateBlock9 *X_sb(void);

static void def_release(void)
{
    for (uint32_t i = 0; i < g_nsb; i++) if (g_def[i].sb) IDirect3DStateBlock9_Release(g_def[i].sb), g_def[i].sb = NULL;
    g_nsb = g_ndef = 0; g_ddev = NULL;
}

/* 1 = held back: don't draw it now. nprim counts primitives of pt; ix may be NULL. */
int wdefer(DevState *s, D3DPRIMITIVETYPE pt, const Vtx *v, UINT nv, const uint16_t *ix, UINT nprim)
{
    if (g_opt_water < 3 || !g_prev_water || !s->dev || !nv || !nprim) return 0;
    List *l = &g_l[g_cur];
    if (l->water_done || !l->has_main || g_ndef >= NDEFER) return 0;
    D3DVIEWPORT9 vp;
    if (FAILED(IDirect3DDevice9_GetViewport(s->dev, &vp)) || vp.MaxZ >= 0.01f) return 0;   /* DXVK keeps 0..0 as 0..0.001 */
    if (g_ddev != s->dev) def_release();
    uint32_t ni = ix ? (pt == D3DPT_LINELIST ? nprim * 2 : nprim * 3) : 0;
    if (!grow((void **)&g_dv, &g_dvcap, g_dnv + nv, sizeof(Vtx)) || (ni && !grow((void **)&g_di, &g_dicap, g_dni + ni, 2))) return 0;
    Def *f = &g_def[g_ndef];
    if (g_ndef >= g_nsb) {
        if (FAILED(IDirect3DDevice9_CreateStateBlock(s->dev, D3DSBT_ALL, &f->sb))) { f->sb = NULL; return 0; }
        g_nsb = g_ndef + 1; g_ddev = s->dev;
    } else IDirect3DStateBlock9_Capture(f->sb);
    f->pt = pt; f->nprim = nprim;
    f->v0 = g_dnv; f->nv = nv; memcpy(g_dv + g_dnv, v, nv * sizeof(Vtx)); g_dnv += nv;
    f->ni = ni; f->i0 = g_dni; if (ni) { memcpy(g_di + g_dni, ix, ni * 2); g_dni += ni; }
    g_ndef++;
    return 1;
}

static void draw_deferred(IDirect3DDevice9 *d)    /* the held-back overlays, each in its own captured state */
{
    for (uint32_t i = 0; i < g_ndef; i++) {
        Def *f = &g_def[i];
        IDirect3DStateBlock9_Apply(f->sb);
        if (f->ni) IDirect3DDevice9_DrawIndexedPrimitiveUP(d, f->pt, 0, f->nv, f->nprim, g_di + f->i0, D3DFMT_INDEX16, g_dv + f->v0, sizeof(Vtx));
        else IDirect3DDevice9_DrawPrimitiveUP(d, f->pt, f->nprim, g_dv + f->v0, sizeof(Vtx));
    }
    g_ndef = 0; g_dnv = g_dni = 0;
}

/* Draw the held-back overlays and put the device back. water_done means DrawWater ran, not that the water
 * covered the view: with no water triangles (the camera over the middle of an island) the old flush threw
 * these away, so health bars and the other 0..0-depth UI never appeared. The screen-edge HUD is drawn at
 * depth 0..1, so it was never held back. */
static void draw_deferred_restored(IDirect3DDevice9 *d)
{
    if (!g_ndef || d != g_ddev || !X_sb()) return;
    IDirect3DStateBlock9_Capture(X_sb());
    draw_deferred(d);
    IDirect3DStateBlock9_Apply(X_sb());
}

/* the scene is ending with held-back overlays still undrawn */
void wrec_flush(DevState *s)
{
    if (!g_ndef) return;
    if (!s || !s->dev) { g_ndef = 0; g_dnv = g_dni = 0; return; }
    ms_gpu(s);
    draw_deferred_restored(s->dev);
    if (g_ndef) { g_ndef = 0; g_dnv = g_dni = 0; }   /* no state block: don't keep them forever */
}

void wrec_main(GEScreenRecord *rc)                /* DrawTerrainMesh: the main camera's view for this frame */
{
    if (g_opt_water < 3) return;
    List *l = &g_l[g_cur];
    ras_camview(rc, &l->vmain); l->has_main = 1;
}

static int grow(void **p, uint32_t *cap, uint32_t need, size_t sz)
{
    if (need <= *cap) return 1;
    uint32_t c = *cap ? *cap : 4096;
    while (c < need) c *= 2;
    if (c > (1u << 22)) return 0;                 /* 4M entries: something is wrong, stop recording */
    void *q = realloc(*p, c * sz);
    if (!q) return 0;
    *p = q; *cap = c; return 1;
}

void wrec_draw(DevState *s, int world, const Vtx *v, UINT nv, const uint16_t *ix, UINT nprim)
{
    if (g_opt_water < 3 || !s->dev || !nv || !nprim) return;
    List *l = &g_l[g_cur];
    if (g_rdev != s->dev) { list_clear(&g_l[0]); list_clear(&g_l[1]); g_rdev = s->dev; }
    IDirect3DDevice9 *d = s->dev;
    D3DMATRIX vw;
    IDirect3DDevice9_GetTransform(d, D3DTS_VIEW, &vw);
    static unsigned rej, acc;
    if (world == 2) {                             /* the sky: its own view (main rotation, own translation), kept as is */
    } else if (world && (!l->has_main || memcmp(&vw, &l->vmain, sizeof vw))) {   /* not the main camera */
        if (++rej % 20000 == 1) d9log("wrec: %u model draws not on the main view (%u kept), has_main %d, v %.3f %.3f %.3f / main %.3f %.3f %.3f",
            rej, acc, l->has_main, vw._11, vw._22, vw._43, l->vmain._11, l->vmain._22, l->vmain._43);
        return;
    }
    if (world) acc++;
    if (!grow((void **)&l->r, &l->cap, l->n + 1, sizeof(Rec)) || !grow((void **)&l->v, &l->vcap, l->nv + nv, sizeof(Vtx)) ||
        (ix && !grow((void **)&l->ix, &l->icap, l->ni + nprim * 3, 2))) return;
    if (g_w3trace == 2) {
        DWORD ab = 0, zw = 0; IDirect3DDevice9_GetRenderState(d, D3DRS_ALPHABLENDENABLE, &ab); IDirect3DDevice9_GetRenderState(d, D3DRS_ZWRITEENABLE, &zw);
        IDirect3DBaseTexture9 *t = NULL; IDirect3DDevice9_GetTexture(d, 0, &t);
        D3DVIEWPORT9 tv; IDirect3DDevice9_GetViewport(d, &tv);
        d9log("trace: %s rec %u: %u verts %u prims blend %lu zwrite %lu tex %p%s", world == 2 ? "sky" : world ? "model" : "terrain", l->n, nv, nprim, ab, zw, (void *)t, tv.MaxZ < 0.01f ? " on top" : "");
        if (t) IDirect3DBaseTexture9_Release(t);
    }
    Rec *r = &l->r[l->n];
    r->v = vw; r->world = (uint8_t)world; r->lset = 0xffff; r->ontop = 0;
    if (world == 1) { D3DVIEWPORT9 vp; if (SUCCEEDED(IDirect3DDevice9_GetViewport(d, &vp)) && vp.MaxZ < 0.01f) r->ontop = 1;   /* DXVK keeps 0..0 as 0..0.001 */ }
    if (world) {                                  /* the engine sets lights per model: keep the set this one used */
        LSet cur; memset(&cur, 0, sizeof cur);
        for (DWORD k = 0; k < 8; k++)
            if (SUCCEEDED(IDirect3DDevice9_GetLightEnable(d, k, &cur.on[k])) && cur.on[k]) IDirect3DDevice9_GetLight(d, k, &cur.l[k]);
            else cur.on[k] = FALSE;
        if (l->nls && !memcmp(&l->ls[l->nls - 1], &cur, sizeof cur)) r->lset = (uint16_t)(l->nls - 1);
        else if (l->nls < 0xffff && grow((void **)&l->ls, &l->lscap, l->nls + 1, sizeof(LSet))) { l->ls[l->nls] = cur; r->lset = (uint16_t)l->nls++; }
    }
    IDirect3DDevice9_GetTransform(d, D3DTS_WORLD, &r->w);
    for (DWORD k = 0; k < 2; k++) {
        r->tex[k] = NULL; IDirect3DDevice9_GetTexture(d, k, &r->tex[k]);
        for (int j = 0; j < NTS; j++) IDirect3DDevice9_GetTextureStageState(d, k, TSL[j], &r->ts[k][j]);
        for (int j = 0; j < NSS; j++) IDirect3DDevice9_GetSamplerState(d, k, SSL[j], &r->ss[k][j]);
    }
    IDirect3DDevice9_GetMaterial(d, &r->mt);
    for (unsigned j = 0; j < NRS; j++) IDirect3DDevice9_GetRenderState(d, RSL[j], &r->rs[j]);
    r->v0 = l->nv; r->nv = nv; memcpy(l->v + l->nv, v, nv * sizeof(Vtx)); l->nv += nv;
    r->nprim = nprim;
    if (ix) { r->i0 = l->ni; memcpy(l->ix + l->ni, ix, nprim * 6); l->ni += nprim * 3; } else r->i0 = 0xffffffffu;
    l->n++;
}

void wrec_frame(void)                             /* ShowScene: this frame's list becomes the previous one */
{
    if (g_w3trace == 2) { g_w3trace = 0; d9log("trace: end of frame"); }
    else if (g_w3trace == 1) g_w3trace = 2;
    g_ndef = 0; g_dnv = g_dni = 0;                /* wrec_flush ran at EndScene; nothing is left over */
    g_prev_water = g_l[g_cur].water_done;
    if (g_opt_water < 3 && !g_l[0].n && !g_l[1].n) return;
    g_cur ^= 1;
    list_clear(&g_l[g_cur]);
    if (g_opt_water < 3) list_clear(&g_l[g_cur ^ 1]);
}

/* ---- shaders */
static const char VS[] =
    "float4x4 VP : register(c0);\n"
    "float4 FOG : register(c4);\n"
    "struct I { float4 p : POSITION; float4 c : COLOR0; float2 uv : TEXCOORD0; float2 w : TEXCOORD1; float2 k : TEXCOORD2; };\n"
    "struct O { float4 p : POSITION; float4 c : COLOR0; float2 uv : TEXCOORD0; float2 w : TEXCOORD1; float3 cp : TEXCOORD2; float f : TEXCOORD3; float2 k : TEXCOORD4; };\n"
    "O main(I i) { O o; o.p = mul(float4(i.p.xyz, 1), VP); o.c = i.c; o.uv = i.uv; o.w = i.w; o.cp = i.p.xyz; o.k = i.k;\n"
    "  o.f = FOG.z > 0 ? saturate(1 - (i.p.y - FOG.x) * FOG.y) : 1; return o; }\n";
static const char PS[] =
    "sampler sB : register(s0); sampler sF : register(s1); sampler sR : register(s2); sampler sD : register(s3); sampler sN : register(s4);\n"
    "float4 T : register(c4);\n"     /* time, wave strength, shore softness (1/units), foam band (1/units) */
    "float4 UP : register(c5); float4 AX : register(c6); float4 AY : register(c7);\n"
    "float4 L : register(c8); float4 SKY : register(c9); float4 SUN : register(c10);\n"
    "float4 SCR : register(c11);\n"  /* 1/w, 1/h, reflectance at normal incidence, refraction distortion */
    "float4 PRM : register(c12);\n"  /* tile scale, spec exponent, reflection distortion, absorption */
    "float4 FC : register(c13); float4 DM : register(c14);\n"   /* fog colour; depth scale, foam amount */
    "float4 main(float4 c : COLOR0, float2 uv : TEXCOORD0, float2 w : TEXCOORD1, float3 cp : TEXCOORD2, float f : TEXCOORD3, float2 k : TEXCOORD4, float2 vp : VPOS) : COLOR {\n"
    "  if (k.y > 0.5) return float4(0, 0, 0, c.a);\n"   /* the engine's darkness overlay (unexplored, fog of war): black over the water, as DX7 */
    "  float4 base = tex2D(sB, uv) * c;\n"
    "  float t = T.x;\n"
    "  float2 w1 = w * PRM.x + t * float2(0.021, 0.013);\n"
    "  float2 w2 = w * PRM.x * 1.91 + t * float2(-0.017, 0.023);\n"
    "  float2 w3 = w * PRM.x * 0.43 + t * float2(0.008, -0.011);\n"
    "  float4 N1 = tex2D(sN, w1), N2 = tex2D(sN, w2.yx), N3 = tex2D(sN, w3);\n"
    "  float2 dn = ((N1.xy * 2 - 1) + (N2.xy * 2 - 1) * 0.6 + (N3.xy * 2 - 1) * 0.9) * T.y;\n"
    "  float3 n = normalize(UP.xyz + dn.x * AX.xyz + dn.y * AY.xyz);\n"
    "  float3 v = normalize(-cp);\n"
    "  float2 s = (vp + 0.5) * SCR.xy;\n"
    "  float d0 = tex2D(sD, s).r * DM.x;\n"
    "  float2 sr = s + dn * SCR.w * saturate(d0 * T.z * 0.5);\n"
    "  float dr = tex2D(sD, sr).r * DM.x;\n"
    "  if (dr <= 0) { sr = s; dr = d0; }\n"
    "  float3 refr = tex2D(sF, sr).rgb;\n"
    "  float3 wc = base.rgb / max(max(base.r, base.g), max(base.b, 0.05));\n"   /* the game's water hue */
    "  float3 deep = wc * float3(0.05, 0.16, 0.24) + float3(0.0, 0.03, 0.05);\n"
    "  float3 absorb = exp(-dr * PRM.w * float3(1.6, 0.8, 0.55));\n"
    "  refr = lerp(deep, refr * lerp(float3(1, 1, 1), wc, 0.35), absorb);\n"
    "  float3 refl = tex2D(sR, s + dn * PRM.z).rgb;\n"
    "  float nv = saturate(dot(n, v));\n"
    "  float fr = saturate(SCR.z + (1 - SCR.z) * pow(1 - nv, 5));\n"
    "  float3 col = lerp(refr, refl, fr);\n"
    "  float3 h = normalize(L.xyz + v);\n"
    "  float nh = saturate(dot(n, h));\n"
    "  col += (pow(nh, PRM.y) * 1.0 + pow(nh, PRM.y * 0.12) * 0.08) * SUN.a * SUN.rgb;\n"
    "  float fm = saturate(1 - d0 * T.w) * saturate((N1.a + N2.a) - 0.75) * DM.y;\n"
    "  col = lerp(col, float3(0.92, 0.95, 0.97), saturate(fm));\n"
    "  col *= saturate(k.x);\n"   /* the engine's shade: unexplored water stays black */
    "  col = lerp(FC.rgb, col, f);\n"
    "  if (DM.z == 1) return float4(refl, 1); if (DM.z == 2) return float4(tex2D(sF, s).rgb, 1); if (DM.z == 3) return float4(d0 / 16, -d0 / 16, 0, 1);\n"
    "  return float4(col, saturate(d0 * T.z));\n"
    "}\n";
static const char DVS[] =
    "float4x4 VP : register(c0); float4 PL : register(c4);\n"
    "struct O { float4 p : POSITION; float d : TEXCOORD0; };\n"
    "O main(float4 p : POSITION) { O o; o.p = mul(float4(p.xyz, 1), VP); o.d = PL.w - dot(PL.xyz, p.xyz); return o; }\n";
static const char DPS[] =
    "float4 K : register(c0);\n"
    "float4 main(float d : TEXCOORD0) : COLOR { return float4(d * K.x, 0, 0, 1); }\n";

static struct {
    IDirect3DDevice9 *dev; int failed; unsigned w, h, bw, bh;
    IDirect3DVertexShader9 *vs, *dvs; IDirect3DPixelShader9 *ps, *dps;
    IDirect3DTexture9 *frame, *refl, *depth, *nmap; IDirect3DSurface9 *z;
    IDirect3DStateBlock9 *sb;
    LARGE_INTEGER t0, f;
} X;

static IDirect3DStateBlock9 *X_sb(void) { return X.sb; }
#define REL(p) do { if (p) { (p)->lpVtbl->Release(p); (p) = NULL; } } while (0)
static void drop_targets(void) { REL(X.frame); REL(X.refl); REL(X.depth); REL(X.z); }
void water3_gone(void)
{
    def_release();
    drop_targets(); REL(X.vs); REL(X.dvs); REL(X.ps); REL(X.dps); REL(X.nmap); REL(X.sb);
    list_clear(&g_l[0]); list_clear(&g_l[1]);
    X.dev = NULL; X.failed = 0;
}

static void *compile(D3DCompile_t comp, const char *src, const char *prof)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = comp(src, strlen(src), "water3", NULL, NULL, "main", prof, 0, 0, (void **)&code, (void **)&err);
    if (FAILED(hr) || !code) {
        d9log("water3: %s compile failed %08lx %s", prof, hr, err ? (const char *)err->lpVtbl->GetBufferPointer(err) : "");
        if (err) err->lpVtbl->Release(err);
        return NULL;
    }
    if (err) err->lpVtbl->Release(err);
    return code;
}

/* tiling normal map: height = sum of waves with whole-number frequencies over the tile; alpha = foam noise */
static IDirect3DTexture9 *make_nmap(IDirect3DDevice9 *d)
{
    enum { N = 256, NW = 28, NF = 16 };
    float fx[NW], fy[NW], am[NW], ph[NW], gx[NF], gy[NF], ga[NF], gp[NF];
    unsigned seed = 12345;
#define RND() ((seed = seed * 1103515245u + 12345u), (float)((seed >> 8) & 0xffff) / 65535.0f)
    for (int k = 0; k < NW; k++) {
        int a, b; do { a = (int)(RND() * 17) - 8; b = (int)(RND() * 17) - 8; } while (!a && !b);
        if (k < 6) { a = a % 3; b = b % 3; if (!a && !b) a = 1; }   /* a few long swells */
        fx[k] = (float)a; fy[k] = (float)b;
        float len = sqrtf(fx[k] * fx[k] + fy[k] * fy[k]);
        am[k] = 1.0f / (len * len * 0.6f + 1.0f); ph[k] = RND() * 6.2831853f;
    }
    for (int k = 0; k < NF; k++) {
        int a, b; do { a = (int)(RND() * 25) - 12; b = (int)(RND() * 25) - 12; } while (!a && !b);
        gx[k] = (float)a; gy[k] = (float)b; ga[k] = 1.0f / sqrtf(gx[k] * gx[k] + gy[k] * gy[k]); gp[k] = RND() * 6.2831853f;
    }
    IDirect3DTexture9 *t = NULL;
    if (FAILED(IDirect3DDevice9_CreateTexture(d, N, N, 0, D3DUSAGE_AUTOGENMIPMAP, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, NULL)) &&
        FAILED(IDirect3DDevice9_CreateTexture(d, N, N, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t, NULL))) return NULL;
    D3DLOCKED_RECT lr;
    if (FAILED(IDirect3DTexture9_LockRect(t, 0, &lr, NULL, 0))) { IDirect3DTexture9_Release(t); return NULL; }
    float *gxs = malloc(sizeof(float) * N * N * 2);
    float mx = 1e-6f;
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float u = (float)x / N * 6.2831853f, v = (float)y / N * 6.2831853f, dx = 0, dy = 0;
        for (int k = 0; k < NW; k++) { float c = cosf(fx[k] * u + fy[k] * v + ph[k]) * am[k]; dx += c * fx[k]; dy += c * fy[k]; }
        gxs[(y * N + x) * 2] = dx; gxs[(y * N + x) * 2 + 1] = dy;
        if (fabsf(dx) > mx) mx = fabsf(dx);
        if (fabsf(dy) > mx) mx = fabsf(dy);
    }
    for (int y = 0; y < N; y++) {
        DWORD *row = (DWORD *)((uint8_t *)lr.pBits + y * lr.Pitch);
        for (int x = 0; x < N; x++) {
            float dx = gxs[(y * N + x) * 2] / mx, dy = gxs[(y * N + x) * 2 + 1] / mx;
            float u = (float)x / N * 6.2831853f, v = (float)y / N * 6.2831853f, fo = 0;
            for (int k = 0; k < NF; k++) fo += sinf(gx[k] * u + gy[k] * v + gp[k]) * ga[k];
            fo = fo * 0.5f + 0.5f; if (fo < 0) fo = 0; if (fo > 1) fo = 1;
            DWORD a = (DWORD)(fo * 255), r = (DWORD)((-dx * 0.5f + 0.5f) * 255), g = (DWORD)((-dy * 0.5f + 0.5f) * 255);
            row[x] = a << 24 | r << 16 | g << 8 | 255;
        }
    }
    free(gxs);
    IDirect3DTexture9_UnlockRect(t, 0);
    return t;
}

static int make(DevState *s)
{
    if (X.dev && X.dev != s->dev) water3_gone();
    if (X.failed) return 0;
    if (!g_k_loaded) load_k();
    X.dev = s->dev;
    IDirect3DDevice9 *d = s->dev;
    if (!X.vs) {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        D3DCompile_t comp = m ? (D3DCompile_t)GetProcAddress(m, "D3DCompile") : NULL;
        if (!comp) { d9log("water3: d3dcompiler_47.dll not available"); X.failed = 1; return 0; }
        ID3DBlob *b[4] = {compile(comp, VS, "vs_3_0"), compile(comp, PS, "ps_3_0"), compile(comp, DVS, "vs_3_0"), compile(comp, DPS, "ps_3_0")};
        HRESULT h[4] = {E_FAIL, E_FAIL, E_FAIL, E_FAIL};
        if (b[0]) h[0] = IDirect3DDevice9_CreateVertexShader(d, b[0]->lpVtbl->GetBufferPointer(b[0]), &X.vs);
        if (b[1]) h[1] = IDirect3DDevice9_CreatePixelShader(d, b[1]->lpVtbl->GetBufferPointer(b[1]), &X.ps);
        if (b[2]) h[2] = IDirect3DDevice9_CreateVertexShader(d, b[2]->lpVtbl->GetBufferPointer(b[2]), &X.dvs);
        if (b[3]) h[3] = IDirect3DDevice9_CreatePixelShader(d, b[3]->lpVtbl->GetBufferPointer(b[3]), &X.dps);
        for (int i = 0; i < 4; i++) if (b[i]) b[i]->lpVtbl->Release(b[i]);
        if (FAILED(h[0]) || FAILED(h[1]) || FAILED(h[2]) || FAILED(h[3])) {
            d9log("water3: shaders unavailable %08lx %08lx %08lx %08lx", h[0], h[1], h[2], h[3]); X.failed = 1; return 0;
        }
        X.nmap = make_nmap(d);
        if (!X.nmap) { d9log("water3: normal map failed"); X.failed = 1; return 0; }
        if (FAILED(IDirect3DDevice9_CreateStateBlock(d, D3DSBT_ALL, &X.sb))) { d9log("water3: state block failed"); X.failed = 1; return 0; }
        QueryPerformanceFrequency(&X.f); QueryPerformanceCounter(&X.t0);
        d9log("water3: shaders ready");
    }
    unsigned w = s->bbw / K.res, h = s->bbh / K.res;
    if (!X.refl || X.w != w || X.h != h) {
        drop_targets();
        X.w = w; X.h = h; X.bw = s->bbw; X.bh = s->bbh;
        HRESULT h1 = IDirect3DDevice9_CreateTexture(d, w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &X.frame, NULL);
        HRESULT h2 = IDirect3DDevice9_CreateTexture(d, w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &X.refl, NULL);
        HRESULT h3 = IDirect3DDevice9_CreateTexture(d, w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_R32F, D3DPOOL_DEFAULT, &X.depth, NULL);
        HRESULT h4 = IDirect3DDevice9_CreateDepthStencilSurface(d, w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &X.z, NULL);
        if (FAILED(h1) || FAILED(h2) || FAILED(h3) || FAILED(h4)) {
            d9log("water3: targets %ux%u failed %08lx %08lx %08lx %08lx", w, h, h1, h2, h3, h4); drop_targets(); X.failed = 1; return 0;
        }
        d9log("water3: targets %ux%u", w, h);
    }
    return 1;
}

static void mat_mul(D3DMATRIX *o, const D3DMATRIX *a, const D3DMATRIX *b)
{
    D3DMATRIX r;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        float v = 0; for (int k = 0; k < 4; k++) v += a->m[i][k] * b->m[k][j]; r.m[i][j] = v;
    }
    *o = r;
}
static int mat_inv(D3DMATRIX *o, const D3DMATRIX *a)
{
    double m[4][8];
    for (int i = 0; i < 4; i++) for (int j = 0; j < 8; j++) m[i][j] = j < 4 ? a->m[i][j] : (j - 4 == i);
    for (int c = 0; c < 4; c++) {
        int p = c; for (int r = c + 1; r < 4; r++) if (fabs(m[r][c]) > fabs(m[p][c])) p = r;
        if (fabs(m[p][c]) < 1e-12) return 0;
        if (p != c) for (int j = 0; j < 8; j++) { double t = m[c][j]; m[c][j] = m[p][j]; m[p][j] = t; }
        double iv = 1.0 / m[c][c]; for (int j = 0; j < 8; j++) m[c][j] *= iv;
        for (int r = 0; r < 4; r++) if (r != c) { double f = m[r][c]; for (int j = 0; j < 8; j++) m[r][j] -= f * m[c][j]; }
    }
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) o->m[i][j] = (float)m[i][j + 4];
    return 1;
}
static void xpose(D3DMATRIX *o, const D3DMATRIX *a) { for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) o->m[i][j] = a->m[j][i]; }
static float sgn(float x) { return x > 0 ? 1.0f : x < 0 ? -1.0f : 0.0f; }

/* Lengyel's oblique near plane, D3D row-vector form: C is a view-space plane (kept side C.p >= 0) */
static void oblique(D3DMATRIX *p, const float C[4])
{
    D3DMATRIX pi;
    if (!mat_inv(&pi, p)) return;
    float cc[4], q[4];
    for (int i = 0; i < 4; i++) cc[i] = pi.m[i][0] * C[0] + pi.m[i][1] * C[1] + pi.m[i][2] * C[2] + pi.m[i][3] * C[3];
    float qc[4] = {sgn(cc[0]), sgn(cc[1]), 1, 1};
    for (int j = 0; j < 4; j++) q[j] = qc[0] * pi.m[0][j] + qc[1] * pi.m[1][j] + qc[2] * pi.m[2][j] + qc[3] * pi.m[3][j];
    float dq = C[0] * q[0] + C[1] * q[1] + C[2] * q[2] + C[3] * q[3];
    if (fabsf(dq) < 1e-12f) return;
    for (int i = 0; i < 4; i++) p->m[i][2] = C[i] / dq;
}

static void set_rec_state(IDirect3DDevice9 *d, const Rec *r, int flip)
{
    for (unsigned j = 0; j < NRS; j++) {
        DWORD v = r->rs[j];
        if (RSL[j] == D3DRS_CULLMODE && flip) v = v == D3DCULL_CW ? D3DCULL_CCW : v == D3DCULL_CCW ? D3DCULL_CW : v;
        IDirect3DDevice9_SetRenderState(d, RSL[j], v);
    }
    for (DWORD k = 0; k < 2; k++) {
        IDirect3DDevice9_SetTexture(d, k, r->tex[k]);
        for (int j = 0; j < NTS; j++) IDirect3DDevice9_SetTextureStageState(d, k, TSL[j], r->ts[k][j]);
        for (int j = 0; j < NSS; j++) IDirect3DDevice9_SetSamplerState(d, k, SSL[j], r->ss[k][j]);
    }
    IDirect3DDevice9_SetMaterial(d, &r->mt);
}

static void draw_rec(IDirect3DDevice9 *d, const List *l, const Rec *r)
{
    if (r->i0 != 0xffffffffu)
        IDirect3DDevice9_DrawIndexedPrimitiveUP(d, D3DPT_TRIANGLELIST, 0, r->nv, r->nprim, l->ix + r->i0, D3DFMT_INDEX16, l->v + r->v0, sizeof(Vtx));
    else
        IDirect3DDevice9_DrawPrimitiveUP(d, D3DPT_TRIANGLELIST, r->nprim, l->v + r->v0, sizeof(Vtx));
}

static unsigned g_nrefl, g_nprev;
/* mirrored replay: this frame's records so far, then last frame's models drawn after its water */
static unsigned g_nsky;
/* The sky first: its view has the main camera's rotation and its own translation, so mirroring it about a plane
 * through the eye (R0: R without the 2hn offset) reflects it at infinity. No depth, no near-plane clip. */
static void replay_sky(IDirect3DDevice9 *d, const D3DMATRIX *R0, const D3DMATRIX *P)
{
    const List *l = &g_l[g_cur];
    IDirect3DDevice9_SetTransform(d, D3DTS_PROJECTION, P);
    g_nsky = 0;
    for (uint32_t i = 0; i < l->n; i++) {
        const Rec *r = &l->r[i];
        if (r->world != 2) continue;
        D3DMATRIX v;
        mat_mul(&v, &r->v, R0);
        IDirect3DDevice9_SetTransform(d, D3DTS_WORLD, &r->w);
        IDirect3DDevice9_SetTransform(d, D3DTS_VIEW, &v);
        set_rec_state(d, r, 1);
        IDirect3DDevice9_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
        IDirect3DDevice9_SetRenderState(d, D3DRS_ZENABLE, FALSE);
        IDirect3DDevice9_SetRenderState(d, D3DRS_ZWRITEENABLE, FALSE);
        if (r->lset >= l->nls) IDirect3DDevice9_SetRenderState(d, D3DRS_LIGHTING, FALSE);
        else for (DWORD k = 0; k < 8; k++) {
            if (l->ls[r->lset].on[k]) IDirect3DDevice9_SetLight(d, k, &l->ls[r->lset].l[k]);
            IDirect3DDevice9_LightEnable(d, k, l->ls[r->lset].on[k]);
        }
        draw_rec(d, l, r);
        g_nsky++;
    }
}

static void replay_refl(IDirect3DDevice9 *d, const D3DMATRIX *R, const D3DMATRIX *P, const D3DMATRIX *vnow)
{
    IDirect3DDevice9_SetVertexShader(d, NULL); IDirect3DDevice9_SetPixelShader(d, NULL);
    IDirect3DDevice9_SetFVF(d, VTX_FVF);
    IDirect3DDevice9_SetTransform(d, D3DTS_PROJECTION, P);
    g_nrefl = g_nprev = 0;
    const LSet *applied = NULL;
    for (int pass = 0; pass < 2; pass++) {
        const List *l = &g_l[pass ? g_cur ^ 1 : g_cur];
        uint32_t i0 = pass ? l->water_at : 0;
        for (uint32_t i = i0; i < l->n; i++) {
            const Rec *r = &l->r[i];
            if (r->world >= 2 || (pass && !r->world) || r->ontop) continue;
            D3DMATRIX v;
            mat_mul(&v, r->world ? vnow : &r->v, R);
            IDirect3DDevice9_SetTransform(d, D3DTS_WORLD, &r->w);
            IDirect3DDevice9_SetTransform(d, D3DTS_VIEW, &v);
            set_rec_state(d, r, 1);
            IDirect3DDevice9_SetRenderState(d, D3DRS_FOGENABLE, FALSE);   /* mirrored depth would over-fog it */
            if (r->world) {
                const LSet *ls = r->lset < l->nls ? &l->ls[r->lset] : NULL;
                if (!ls || K.unlit) IDirect3DDevice9_SetRenderState(d, D3DRS_LIGHTING, FALSE);
                else if (ls != applied) {         /* lights are world space: the mirrored view mirrors them too */
                    for (DWORD k = 0; k < 8; k++) {
                        if (ls->on[k]) IDirect3DDevice9_SetLight(d, k, &ls->l[k]);
                        IDirect3DDevice9_LightEnable(d, k, ls->on[k]);
                    }
                    applied = ls;
                }
            }
            draw_rec(d, l, r);
            if (pass) g_nprev++; else g_nrefl++;
        }
    }
}

/* the terrain again, writing depth below the water plane */
static void replay_depth(IDirect3DDevice9 *d, const D3DMATRIX *VP, const float pl[4], float scale)
{
    D3DMATRIX t; xpose(&t, VP);
    float k[4] = {scale, 0, 0, 0};
    IDirect3DDevice9_SetVertexShader(d, X.dvs); IDirect3DDevice9_SetPixelShader(d, X.dps);
    IDirect3DDevice9_SetVertexShaderConstantF(d, 0, &t.m[0][0], 4);
    IDirect3DDevice9_SetVertexShaderConstantF(d, 4, pl, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 0, k, 1);
    IDirect3DDevice9_SetFVF(d, VTX_FVF);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHABLENDENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ZENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ZWRITEENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    IDirect3DDevice9_SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE);
    const List *l = &g_l[g_cur];
    for (uint32_t i = 0; i < l->n; i++) if (!l->r[i].world) draw_rec(d, l, &l->r[i]);
}

typedef struct { float x, y, z; DWORD color; float u, v, wx, wy, sh, ov; } WVtx;   /* sh: the engine's shade; ov: a darkness overlay */
#define WFVF (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX3)
static double g_sh_sum; static float g_sh_min = 9, g_sh_max; static unsigned g_sh_n, g_ov_n;
#define WBATCH 2400
static WVtx g_wb[WBATCH];

/* the water triangles (as DrawTerrainMaterial), plus world grid x/y; with sum != NULL only accumulates heights */
static void water_list(DevState *s, uint8_t *m, uint8_t *list, const float *up, double *sum, unsigned *cnt)
{
    uint8_t ***t = (uint8_t ***)*(uint8_t **)(list + 4);
    if (!t) return;
    uint8_t *base = m + 0x12ba90;
    float col0 = (float)*(uint32_t *)(m + 0x1905c0), row0 = (float)*(uint32_t *)(m + 0x1905c4);
    uint32_t n = 0;
    for (;; t++) {
        uint8_t **T = *t;
        if (T && n + 3 <= WBATCH) {
            float shade[3], al[3]; int keep = 0;
            for (int i = 0; i < 3; i++) {
                uint8_t *V = T[i];
                shade[i] = *(float *)(V + 0x18) >= 0 ? *(float *)(V + 0x18) : **(float **)(V + 0x24);
                float ta = *(float *)((uint8_t *)T + 0xc + i * 4);
                al[i] = ta >= 0 ? ta : 1.0f - shade[i];
                if (shade[i] < 1.0f || al[i] > 0) keep = 1;
            }
            if (!keep) continue;
            if (sum) {
                for (int i = 0; i < 3; i++) { float *p = (float *)T[i]; *sum += p[0] * up[0] + p[1] * up[1] + p[2] * up[2]; ++*cnt; }
                continue;
            }
            for (int i = 0; i < 3; i++) {
                uint8_t *V = T[i];
                WVtx *o = &g_wb[n++];
                o->x = *(float *)V; o->y = *(float *)(V + 4); o->z = *(float *)(V + 8);
                DWORD A = (DWORD)lrintf(al[i] * 255.0f) & 0xff;
                if (*(float *)((uint8_t *)T + 0xc + i * 4) >= 0)
                    o->color = A << 24 | ((DWORD)lrintf(*(float *)(V + 0xc) * shade[i] * 255.0f) & 0xff) << 16 |
                               ((DWORD)lrintf(*(float *)(V + 0x10) * shade[i] * 255.0f) & 0xff) << 8 |
                               ((DWORD)lrintf(*(float *)(V + 0x14) * shade[i] * 255.0f) & 0xff);
                else o->color = A << 24;
                o->u = *(float *)((uint8_t *)T + 0x18 + i * 8); o->v = *(float *)((uint8_t *)T + 0x1c + i * 8);
                ptrdiff_t off = V - base;
                if (off >= 0 && off < 101 * 0xfc8) { o->wx = col0 + (float)(off / 0xfc8); o->wy = row0 + (float)((off % 0xfc8) / 0x28); }
                else { o->wx = o->x * 0.05f; o->wy = o->z * 0.05f; }
                o->sh = shade[i]; o->ov = *(float *)((uint8_t *)T + 0xc + i * 4) >= 0 ? 0.0f : 1.0f;
                if (o->ov == 0) { g_sh_sum += shade[i]; g_sh_n++; if (shade[i] < g_sh_min) g_sh_min = shade[i]; if (shade[i] > g_sh_max) g_sh_max = shade[i]; }
                else g_ov_n++;
            }
            continue;
        }
        if (n) { ms_gpu(s); IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, n / 3, g_wb, sizeof(WVtx)); n = 0; }
        if (!T) break;
        t--;
    }
}

static void grab_frame(DevState *s)
{
    IDirect3DSurface9 *dst, *src;
    IDirect3DTexture9_GetSurfaceLevel(X.frame, 0, &dst);
    if (s->ms_rt) { ms_gpu(s); src = rs_sample(s); } else src = s->back->d3dsurf;
    if (s->in_scene) IDirect3DDevice9_EndScene(s->dev);
    HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, src, NULL, dst, NULL, D3DTEXF_LINEAR);
    if (s->in_scene) IDirect3DDevice9_BeginScene(s->dev);
    IDirect3DSurface9_Release(dst);
    static int bad; if (FAILED(hr) && !bad++) d9log("water3: frame copy failed %08lx", hr);
}

static void samp(IDirect3DDevice9 *d, DWORD st, DWORD addr, DWORD mip)
{
    IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_MIPFILTER, mip);
    IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_ADDRESSU, addr);
    IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_ADDRESSV, addr);
}

LONGLONG g_w3_ticks; unsigned g_w3_n;
int water3_draw(void *self, DevState *s, GEScreenRecord *rc, uint8_t *m, uint8_t *mats, uint32_t nmats, unsigned long id)
{
    void (TC *settex)(void *, void *, unsigned long) = (void (TC *)(void *, void *, unsigned long))(*(void ***)self)[61];
    if (!s->back || !s->back->d3dsurf || !make(s)) return 0;
    LARGE_INTEGER q0; QueryPerformanceCounter(&q0);
    IDirect3DDevice9 *d = s->dev;
    List *l = &g_l[g_cur];
    l->water_at = l->n; l->water_done = 1;
    if (g_w3trace == 2) d9log("trace: water at rec %u", l->n);
    const void *cam_xform = (const uint8_t *)rc->viewport + 0xf0;
    /* world axes in (pre-swap) camera space */
    float o3[3], a3[3][3], P0[3] = {0, 0, 0}, PX[3] = {1, 0, 0}, PY[3] = {0, 1, 0}, PZ[3] = {0, 0, 1};
    E.Xform_ApplyPt(cam_xform, P0, o3); E.Xform_ApplyPt(cam_xform, PX, a3[0]); E.Xform_ApplyPt(cam_xform, PY, a3[1]); E.Xform_ApplyPt(cam_xform, PZ, a3[2]);
    float ax[3][4];
    for (int k = 0; k < 3; k++) {
        float ll = 0;
        for (int j = 0; j < 3; j++) { ax[k][j] = a3[k][j] - o3[j]; ll += ax[k][j] * ax[k][j]; }
        ll = ll > 0 ? 1.0f / sqrtf(ll) : 0; for (int j = 0; j < 3; j++) ax[k][j] *= ll; ax[k][3] = 0;
    }
    /* the water plane: mean height of the drawn water vertices along world up */
    double sum = 0; unsigned cnt = 0;
    for (uint32_t i = 0; i < nmats; i++) { water_list(s, m, mats + i * 0x34 + 0x14, ax[2], &sum, &cnt); water_list(s, m, mats + i * 0x34 + 0x24, ax[2], &sum, &cnt); }
    if (!cnt) {
        /* DrawWater ran but nothing is on screen. The overlays were held back for a pass that will not happen. */
        static unsigned n; unsigned held = g_ndef;
        draw_deferred_restored(d);
        if (held && (n++ < 4 || n % 300 == 0)) d9log("water3: no water in view, drew %u held overlays", held);
        return 1;
    }
    float h = (float)(sum / cnt);
    const float *U = ax[2];
    /* view space = camera space with y/z swapped */
    float n[3] = {U[0], U[2], U[1]};
    D3DMATRIX Vt, P, Rm, Po, vnow;
    IDirect3DDevice9_GetTransform(d, D3DTS_VIEW, &Vt);
    IDirect3DDevice9_GetTransform(d, D3DTS_PROJECTION, &P);
    ras_camview(rc, &vnow);
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) Rm.m[i][j] = (i == j) - 2 * n[i] * n[j];
    for (int i = 0; i < 3; i++) { Rm.m[i][3] = 0; Rm.m[3][i] = 2 * h * n[i]; }
    Rm.m[3][3] = 1;
    Po = P;
    float C[4] = {-n[0], -n[1], -n[2], h + 0.02f};   /* keep below the plane in the mirrored world */
    oblique(&Po, C);

    /* light, fog, sky */
    float Lt[4] = {0, 0.5f, 0.85f, 0};
    for (DWORD i = 0; i < 8; i++) {
        D3DLIGHT9 li; BOOL on = FALSE;
        if (SUCCEEDED(IDirect3DDevice9_GetLightEnable(d, i, &on)) && on && SUCCEEDED(IDirect3DDevice9_GetLight(d, i, &li)) && li.Type == D3DLIGHT_DIRECTIONAL) {
            float ll = sqrtf(li.Direction.x * li.Direction.x + li.Direction.y * li.Direction.y + li.Direction.z * li.Direction.z);
            if (ll > 0) { Lt[0] = -li.Direction.x / ll; Lt[1] = -li.Direction.y / ll; Lt[2] = -li.Direction.z / ll; }
            break;
        }
    }
    DWORD fc = 0, fogon = 0, fs = 0, fe = 0;
    IDirect3DDevice9_GetRenderState(d, D3DRS_FOGCOLOR, &fc);
    IDirect3DDevice9_GetRenderState(d, D3DRS_FOGENABLE, &fogon);
    IDirect3DDevice9_GetRenderState(d, D3DRS_FOGSTART, &fs);
    IDirect3DDevice9_GetRenderState(d, D3DRS_FOGEND, &fe);
    float fstart = *(float *)&fs, fend = *(float *)&fe;
    float fogc[4] = {fstart, fend > fstart ? 1.0f / (fend - fstart) : 0, fogon ? 1.0f : 0, 0};
    float fcol[4] = {((fc >> 16) & 255) / 255.0f, ((fc >> 8) & 255) / 255.0f, (fc & 255) / 255.0f, 1};
    float sky[4] = {fcol[0], fcol[1], fcol[2], 1};
    if (sky[0] + sky[1] + sky[2] < 0.6f) { sky[0] = 0.50f; sky[1] = 0.66f; sky[2] = 0.84f; }
    D3DCOLOR skyc = D3DCOLOR_XRGB((int)(sky[0] * 255), (int)(sky[1] * 255), (int)(sky[2] * 255));

    /* passes into our targets */
    grab_frame(s);
    IDirect3DStateBlock9_Capture(X.sb);
    IDirect3DSurface9 *rt0 = NULL, *ds0 = NULL, *rs, *dsf;
    D3DVIEWPORT9 vp0;
    IDirect3DDevice9_GetRenderTarget(d, 0, &rt0);
    IDirect3DDevice9_GetDepthStencilSurface(d, &ds0);
    IDirect3DDevice9_GetViewport(d, &vp0);
    unsigned rtw = s->bbw, rth = s->bbh;
    rs_size(s, &rtw, &rth);
    float sx = rtw ? (float)X.w / (float)rtw : 1, sy = rth ? (float)X.h / (float)rth : 1;
    D3DVIEWPORT9 vp = {(DWORD)(vp0.X * sx), (DWORD)(vp0.Y * sy), (DWORD)(vp0.Width * sx + 0.5f), (DWORD)(vp0.Height * sy + 0.5f), vp0.MinZ, vp0.MaxZ};
    if (vp.X + vp.Width > X.w) vp.Width = X.w - vp.X;
    if (vp.Y + vp.Height > X.h) vp.Height = X.h - vp.Y;
    IDirect3DTexture9_GetSurfaceLevel(X.refl, 0, &rs);
    IDirect3DTexture9_GetSurfaceLevel(X.depth, 0, &dsf);
    IDirect3DDevice9_SetRenderTarget(d, 0, rs);
    IDirect3DDevice9_SetDepthStencilSurface(d, X.z);
    IDirect3DDevice9_Clear(d, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, skyc, 1.0f, 0);
    IDirect3DDevice9_SetViewport(d, &vp);
    IDirect3DDevice9_SetRenderState(d, D3DRS_SCISSORTESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_CLIPPLANEENABLE, 0);
    if (!K.nosky) {
        IDirect3DDevice9_SetVertexShader(d, NULL); IDirect3DDevice9_SetPixelShader(d, NULL);
        IDirect3DDevice9_SetFVF(d, VTX_FVF);
        D3DMATRIX R0 = Rm; R0.m[3][0] = R0.m[3][1] = R0.m[3][2] = 0;
        replay_sky(d, &R0, &P);
    }
    replay_refl(d, &Rm, &Po, &vnow);
    const float DMAX = 16.0f;
    IDirect3DDevice9_SetRenderTarget(d, 0, dsf);
    IDirect3DDevice9_Clear(d, 0, NULL, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xffffffff, 1.0f, 0);
    IDirect3DDevice9_SetViewport(d, &vp);
    D3DMATRIX VP; mat_mul(&VP, &Vt, &P);
    float pl[4] = {U[0], U[1], U[2], h};
    replay_depth(d, &VP, pl, 1.0f / DMAX);
    IDirect3DDevice9_SetRenderTarget(d, 0, rt0);
    IDirect3DDevice9_SetDepthStencilSurface(d, ds0);
    IDirect3DStateBlock9_Apply(X.sb);
    IDirect3DSurface9_Release(rs); IDirect3DSurface9_Release(dsf);
    if (rt0) IDirect3DSurface9_Release(rt0);
    if (ds0) IDirect3DSurface9_Release(ds0);

    /* the water */
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    float tm = (float)((double)(now.QuadPart - X.t0.QuadPart) / (double)X.f.QuadPart);
    float tile = 0.54f * K.tile / 100.0f;
    float Tc[4] = {tm, 0.30f * K.wave / 100.0f, 2.5f, 1.6f};
    float sun[4] = {1.0f, 0.93f, 0.78f, 0.24f * K.spec / 100.0f};   /* 0.6 saturated the wave glints to white */
    float scr[4] = {rtw ? 1.0f / (float)rtw : 1, rth ? 1.0f / (float)rth : 1, 0.70f * K.refl / 100.0f, 0.035f * K.refr / 100.0f};
    float prm[4] = {tile, 900.0f, 0.03f * K.wave / 100.0f, 0.05f * K.depth / 100.0f};
    float dm[4] = {DMAX, 0.9f * K.foam / 100.0f, (float)K.dbg, 0};
    D3DMATRIX vpt; xpose(&vpt, &VP);
    IDirect3DDevice9_SetVertexShader(d, X.vs);
    IDirect3DDevice9_SetPixelShader(d, X.ps);
    IDirect3DDevice9_SetVertexShaderConstantF(d, 0, &vpt.m[0][0], 4);
    IDirect3DDevice9_SetVertexShaderConstantF(d, 4, fogc, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 4, Tc, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 5, ax[2], 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 6, ax[0], 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 7, ax[1], 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 8, Lt, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 9, sky, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 10, sun, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 11, scr, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 12, prm, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 13, fcol, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 14, dm, 1);
    IDirect3DDevice9_SetTexture(d, 1, (IDirect3DBaseTexture9 *)X.frame); samp(d, 1, D3DTADDRESS_CLAMP, D3DTEXF_NONE);
    IDirect3DDevice9_SetTexture(d, 2, (IDirect3DBaseTexture9 *)X.refl); samp(d, 2, D3DTADDRESS_CLAMP, D3DTEXF_NONE);
    IDirect3DDevice9_SetTexture(d, 3, (IDirect3DBaseTexture9 *)X.depth); samp(d, 3, D3DTADDRESS_CLAMP, D3DTEXF_NONE);
    IDirect3DDevice9_SetSamplerState(d, 3, D3DSAMP_MINFILTER, D3DTEXF_POINT); IDirect3DDevice9_SetSamplerState(d, 3, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
    IDirect3DDevice9_SetTexture(d, 4, (IDirect3DBaseTexture9 *)X.nmap); samp(d, 4, D3DTADDRESS_WRAP, D3DTEXF_LINEAR);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice9_SetRenderState(d, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    void *lasttex = NULL;
    for (uint32_t i = 0; i < nmats; i++) {
        uint8_t *e = mats + i * 0x34;
        settex(self, *(void **)e, id); lasttex = *(void **)e;
        IDirect3DDevice9_SetFVF(d, WFVF);
        water_list(s, m, e + 0x14, NULL, NULL, NULL);
        water_list(s, m, e + 0x24, NULL, NULL, NULL);
    }
    /* back to the engine's state; stage 0 as the texture cache believes it is */
    IDirect3DStateBlock9_Apply(X.sb);
    draw_deferred_restored(d);   /* held-back overlays, on top of the water */
    if (lasttex) settex(self, lasttex, id);
    LARGE_INTEGER q1; QueryPerformanceCounter(&q1);
    g_w3_ticks += q1.QuadPart - q0.QuadPart; g_w3_n++;
    if (g_w3_n >= 600) {
        d9log("water3: plane h %.3f up %.2f %.2f %.2f, %u+%u records replayed, %u sky (lists %u verts / %u prev), cpu %.3f ms avg",
              h, U[0], U[1], U[2], g_nrefl, g_nprev, g_nsky, l->nv, g_l[g_cur ^ 1].nv,
              (double)g_w3_ticks * 1000.0 / (double)X.f.QuadPart / g_w3_n);
        g_w3_ticks = 0; g_w3_n = 0;
        d9log("water3: shade %.3f..%.3f avg %.3f over %u vertices, %u overlay vertices", g_sh_n ? g_sh_min : 0, g_sh_max, g_sh_n ? g_sh_sum / g_sh_n : 0, g_sh_n, g_ov_n);
        g_sh_sum = 0; g_sh_min = 9; g_sh_max = 0; g_sh_n = g_ov_n = 0;
    }
    return 1;
}
