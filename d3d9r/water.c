/* Enhanced water (settings.ini water=0 classic / 1 shader / 2 shader + reflections; Video Settings "Water").
 * Classic (0) is DrawWater's DX7 path and nothing here runs.
 *
 * DrawWater gets the water vertices already in camera space (TransformToCamera filled them; the DX7 view is
 * a y/z swap and the projection the viewport's). So the shader path draws the same triangles, colours, alphas and
 * texture as DrawTerrainMaterial, plus each vertex's world grid position (recovered from its slot in the mesh's
 * 101x101 window), and a vertex/pixel shader pair adds:
 *   - animated normals: a few travelling sine waves over world x/y (no art needed);
 *   - a Fresnel blend toward a reflection colour, and a specular highlight from the engine's first lit light;
 *   - with reflections, the reflection colour is read from a half-size copy of the frame as drawn so far
 *     (terrain and sky are already in it when the engine draws water): the reflected view ray is followed a
 *     short way and projected back to the screen ("screen-space" planar reflection, distorted by the normals);
 *     where that falls off screen, a sky colour (the fog colour) is used.
 * Why screen space: the renderer doesn't drive the scene; the engine sends it draw calls. A true mirrored
 * re-render would mean recording a frame's terrain/model calls and replaying them with a mirrored view, which
 * the engine's own culling (done on the CPU for its camera) makes incomplete anyway. The frame copy reflects
 * what is on screen near the water: shores, units, buildings. Models drawn after the water aren't in it.
 * Shaders are compiled at run time with d3dcompiler_47 (as the gamma pass). Resources: DEFAULT-pool frame copy,
 * released on device reset/loss (water_device_gone). MSAA: the frame copy reads ms_rt (after ms_gpu) when it is
 * on, otherwise the back buffer; the draw goes through ms_gpu like every draw. */
#include "d9r.h"
#include <math.h>
#include <d3dcommon.h>

int g_opt_water;
typedef HRESULT (WINAPI *D3DCompile_t)(const void *, SIZE_T, const char *, const void *, void *, const char *,
                                       const char *, UINT, UINT, void **, void **);

static const char VS[] =
    "float4x4 VP : register(c0);\n"
    "float4 FOG : register(c4);\n"               /* start, 1/(end-start), on */
    "struct I { float4 p : POSITION; float4 c : COLOR0; float2 uv : TEXCOORD0; float2 w : TEXCOORD1; float2 k : TEXCOORD2; };\n"
    "struct O { float4 p : POSITION; float4 c : COLOR0; float2 uv : TEXCOORD0; float2 w : TEXCOORD1; float3 cp : TEXCOORD2; float4 sp : TEXCOORD3; float2 k : TEXCOORD4; float f : FOG; };\n"
    "O main(I i) { O o; o.p = mul(float4(i.p.xyz, 1), VP); o.c = i.c; o.uv = i.uv; o.w = i.w; o.cp = i.p.xyz; o.sp = o.p; o.k = i.k;\n"
    "  o.f = FOG.z > 0 ? saturate(1 - (i.p.y - FOG.x) * FOG.y) : 1; return o; }\n";
static const char PS[] =
    "sampler s0 : register(s0); sampler s1 : register(s1);\n"
    "float4x4 VP : register(c0);\n"
    "float4 T : register(c4);\n"                 /* time, reflections on, reflect distance, strength */
    "float4 UP : register(c5); float4 AX : register(c6); float4 AY : register(c7);\n"   /* world axes in camera space */
    "float4 L : register(c8); float4 SKY : register(c9); float4 SUN : register(c10);\n"
    "float4 main(float4 c : COLOR0, float2 uv : TEXCOORD0, float2 w : TEXCOORD1, float3 cp : TEXCOORD2, float4 sp : TEXCOORD3, float2 k : TEXCOORD4) : COLOR {\n"
    "  if (k.y > 0.5) return float4(0, 0, 0, c.a);\n"   /* the engine's darkness overlay (unexplored, fog of war): black, as DX7 */
    "  float4 base = tex2D(s0, uv) * c;\n"
    "  float t = T.x;\n"
    "  float2 d = 0.020 * cos(w * float2(4.3, 3.7) + t * float2(1.3, 1.1)) * float2(4.3, 3.7)\n"
    "           + 0.012 * cos(float2(w.x + w.y, w.x - w.y) * 6.1 + t * 1.9).xx * float2(6.1, 6.1)\n"
    "           + 0.006 * cos(w.yx * float2(11.3, 9.7) - t * 2.7) * float2(9.7, 11.3).yx;\n"
    "  float3 n = normalize(UP.xyz - d.x * AX.xyz - d.y * AY.xyz);\n"
    "  float3 v = normalize(-cp);\n"
    "  float nv = saturate(dot(n, v));\n"
    "  float fr = 0.12 + 0.55 * pow(1 - nv, 4);\n"
    "  float3 refl = SKY.rgb;\n"
    "  if (T.y > 0) {\n"
    "    float3 r = reflect(-v, n);\n"
    "    float4 q = mul(float4(cp + r * T.z, 1), VP);\n"
    "    float2 s = q.xy / q.w * float2(0.5, -0.5) + 0.5;\n"
    "    float2 s0p = sp.xy / sp.w * float2(0.5, -0.5) + 0.5;\n"
    "    s = lerp(s0p, s, 1) + d * 0.02;\n"
    "    float edge = saturate(min(min(s.x, 1 - s.x), min(s.y, 1 - s.y)) * 12) * (q.w > 0);\n"
    "    refl = lerp(SKY.rgb, tex2D(s1, s).rgb, edge);\n"
    "  }\n"
    "  float3 h = normalize(L.xyz + v);\n"
    "  float spec = pow(saturate(dot(n, h)), 220) * SUN.a;\n"
    "  float sh = saturate(k.x);\n"   /* the engine's shade (already in base): unexplored water stays black */
    "  float3 col = lerp(base.rgb, refl * sh, fr * T.w) + spec * sh * SUN.rgb;\n"
    "  return float4(col, base.a);\n"
    "}\n";

static struct {
    IDirect3DDevice9 *dev; int failed; unsigned w, h;
    IDirect3DVertexShader9 *vs; IDirect3DPixelShader9 *ps; IDirect3DTexture9 *frame;
    LARGE_INTEGER t0, f;
} W;

void water_device_gone(void)
{
    if (W.vs) IDirect3DVertexShader9_Release(W.vs);
    if (W.ps) IDirect3DPixelShader9_Release(W.ps);
    if (W.frame) IDirect3DTexture9_Release(W.frame);
    W.vs = NULL; W.ps = NULL; W.frame = NULL; W.dev = NULL; W.failed = 0;
    water3_gone();
}

static void *compile(D3DCompile_t comp, const char *src, const char *prof)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = comp(src, strlen(src), "water", NULL, NULL, "main", prof, 0, 0, (void **)&code, (void **)&err);
    if (FAILED(hr) || !code) {
        d9log("water: %s compile failed %08lx %s", prof, hr, err ? (const char *)err->lpVtbl->GetBufferPointer(err) : "");
        if (err) err->lpVtbl->Release(err);
        return NULL;
    }
    if (err) err->lpVtbl->Release(err);
    return code;
}

static int make(DevState *s)
{
    if (W.dev && W.dev != s->dev) water_device_gone();
    if (W.failed) return 0;
    W.dev = s->dev;
    if (!W.vs) {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        D3DCompile_t comp = m ? (D3DCompile_t)GetProcAddress(m, "D3DCompile") : NULL;
        if (!comp) { d9log("water: d3dcompiler_47.dll not available: classic water"); W.failed = 1; return 0; }
        ID3DBlob *v = compile(comp, VS, "vs_3_0"), *p = compile(comp, PS, "ps_3_0");
        HRESULT h1 = E_FAIL, h2 = E_FAIL;
        if (v) h1 = IDirect3DDevice9_CreateVertexShader(s->dev, v->lpVtbl->GetBufferPointer(v), &W.vs);
        if (p) h2 = IDirect3DDevice9_CreatePixelShader(s->dev, p->lpVtbl->GetBufferPointer(p), &W.ps);
        if (FAILED(h1) || FAILED(h2)) {
            d9log("water: shaders unavailable (vs %p %08lx, ps %p %08lx): classic water", (void *)v, h1, (void *)p, h2); W.failed = 1;
        }
        if (v) v->lpVtbl->Release(v);
        if (p) p->lpVtbl->Release(p);
        if (W.failed) return 0;
        QueryPerformanceFrequency(&W.f); QueryPerformanceCounter(&W.t0);
        d9log("water: shaders ready");
    }
    if (g_opt_water >= 2 && (!W.frame || W.w != s->bbw / 2 || W.h != s->bbh / 2)) {
        if (W.frame) { IDirect3DTexture9_Release(W.frame); W.frame = NULL; }
        W.w = s->bbw / 2; W.h = s->bbh / 2;
        if (FAILED(IDirect3DDevice9_CreateTexture(s->dev, W.w, W.h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &W.frame, NULL))) {
            d9log("water: frame copy %ux%u failed: no reflections", W.w, W.h); W.frame = NULL;
        }
    }
    return 1;
}

/* the frame drawn so far -> half-size texture (outside the scene) */
static void grab_frame(DevState *s)
{
    if (!W.frame) return;
    IDirect3DSurface9 *dst, *src = NULL;
    IDirect3DTexture9_GetSurfaceLevel(W.frame, 0, &dst);
    if (s->ms_rt) { ms_gpu(s); src = rs_sample(s); }  /* resolved: StretchRect cannot scale a multisampled surface */
    else src = s->back->d3dsurf;
    if (s->in_scene) IDirect3DDevice9_EndScene(s->dev);
    HRESULT hr = IDirect3DDevice9_StretchRect(s->dev, src, NULL, dst, NULL, D3DTEXF_LINEAR);
    if (s->in_scene) IDirect3DDevice9_BeginScene(s->dev);
    IDirect3DSurface9_Release(dst);
    static int bad; if (FAILED(hr) && !bad++) d9log("water: frame copy failed %08lx", hr);
}

typedef struct { float x, y, z; DWORD color; float u, v, wx, wy, sh, ov; } WVtx;   /* sh: the engine's shade; ov: a darkness overlay */
#define WFVF (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX3)
#define WBATCH 2400
static WVtx g_wb[WBATCH];

/* the same triangles and colours as DrawTerrainMaterial, plus world grid x/y */
static void draw_list(DevState *s, uint8_t *m, uint8_t *list)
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
            }
            continue;
        }
        if (n) { ms_gpu(s); IDirect3DDevice9_DrawPrimitiveUP(s->dev, D3DPT_TRIANGLELIST, n / 3, g_wb, sizeof(WVtx)); n = 0; }
        if (!T) break;
        t--;
    }
}

static void mat_mul(D3DMATRIX *o, const D3DMATRIX *a, const D3DMATRIX *b)
{
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        float v = 0; for (int k = 0; k < 4; k++) v += a->m[i][k] * b->m[k][j]; o->m[i][j] = v;
    }
}

/* called by DrawWater instead of the DrawTerrainMaterial calls when water >= 1; returns 0 to fall back */
int water_draw(void *self, DevState *s, GEScreenRecord *rc, uint8_t *m, uint8_t *mats, uint32_t nmats, unsigned long id)
{
    const void *cam_xform = (const uint8_t *)rc->viewport + 0xf0;   /* the camera transform TransformToCamera used */
    void (TC *settex)(void *, void *, unsigned long) = (void (TC *)(void *, void *, unsigned long))(*(void ***)self)[61];
    if (g_opt_water >= 3) return water3_draw(self, s, rc, m, mats, nmats, id);
    if (!make(s)) return 0;
    IDirect3DDevice9 *d = s->dev;
    if (g_opt_water >= 2) grab_frame(s);
    D3DMATRIX v, p, vp, vpt;
    IDirect3DDevice9_GetTransform(d, D3DTS_VIEW, &v);
    IDirect3DDevice9_GetTransform(d, D3DTS_PROJECTION, &p);
    mat_mul(&vp, &v, &p);
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) vpt.m[i][j] = vp.m[j][i];
    /* world axes in camera space, from the engine's camera transform */
    float o3[3], a3[3][3], P0[3] = {0, 0, 0}, PX[3] = {1, 0, 0}, PY[3] = {0, 1, 0}, PZ[3] = {0, 0, 1};
    E.Xform_ApplyPt(cam_xform, P0, o3); E.Xform_ApplyPt(cam_xform, PX, a3[0]); E.Xform_ApplyPt(cam_xform, PY, a3[1]); E.Xform_ApplyPt(cam_xform, PZ, a3[2]);
    float ax[3][4];
    for (int k = 0; k < 3; k++) {
        float l = 0;
        for (int j = 0; j < 3; j++) { ax[k][j] = a3[k][j] - o3[j]; l += ax[k][j] * ax[k][j]; }
        l = l > 0 ? 1.0f / sqrtf(l) : 0; for (int j = 0; j < 3; j++) ax[k][j] *= l; ax[k][3] = 0;
    }
    /* the light: the first enabled directional light (camera space, as the engine sets them) */
    float L[4] = {0, 0.5f, 0.85f, 0};
    for (DWORD i = 0; i < 8; i++) {
        D3DLIGHT9 li; BOOL on = FALSE;
        if (SUCCEEDED(IDirect3DDevice9_GetLightEnable(d, i, &on)) && on && SUCCEEDED(IDirect3DDevice9_GetLight(d, i, &li)) && li.Type == D3DLIGHT_DIRECTIONAL) {
            float l = sqrtf(li.Direction.x * li.Direction.x + li.Direction.y * li.Direction.y + li.Direction.z * li.Direction.z);
            if (l > 0) { L[0] = -li.Direction.x / l; L[1] = -li.Direction.y / l; L[2] = -li.Direction.z / l; }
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
    float sky[4] = {((fc >> 16) & 255) / 255.0f, ((fc >> 8) & 255) / 255.0f, (fc & 255) / 255.0f, 1};
    if (sky[0] + sky[1] + sky[2] < 0.3f) { sky[0] = 0.55f; sky[1] = 0.65f; sky[2] = 0.75f; }
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    float tm = (float)((double)(now.QuadPart - W.t0.QuadPart) / (double)W.f.QuadPart);
    float T[4] = {tm, g_opt_water >= 2 && W.frame ? 1.0f : 0, 12.0f, 1.0f};
    float sun[4] = {1.0f, 0.95f, 0.8f, 0.45f};

    IDirect3DDevice9_SetVertexShader(d, W.vs);
    IDirect3DDevice9_SetPixelShader(d, W.ps);
    IDirect3DDevice9_SetVertexShaderConstantF(d, 0, &vpt.m[0][0], 4);
    IDirect3DDevice9_SetVertexShaderConstantF(d, 4, fogc, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 0, &vpt.m[0][0], 4);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 4, T, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 5, ax[2], 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 6, ax[0], 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 7, ax[1], 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 8, L, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 9, sky, 1);
    IDirect3DDevice9_SetPixelShaderConstantF(d, 10, sun, 1);
    if (T[1] > 0) {
        IDirect3DDevice9_SetTexture(d, 1, (IDirect3DBaseTexture9 *)W.frame);
        IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        IDirect3DDevice9_SetSamplerState(d, 1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    }
    for (uint32_t i = 0; i < nmats; i++) {
        uint8_t *e = mats + i * 0x34;
        settex(self, *(void **)e, id);
        IDirect3DDevice9_SetFVF(d, WFVF);
        draw_list(s, m, e + 0x14);
        draw_list(s, m, e + 0x24);
    }
    IDirect3DDevice9_SetVertexShader(d, NULL);
    IDirect3DDevice9_SetPixelShader(d, NULL);
    if (T[1] > 0) {                               /* stage 1 back as the engine left it (DX7 uses stage 0 only here) */
        IDirect3DDevice9_SetTexture(d, 1, NULL);
        for (int k = 0; k < 5; k++) {
            static const D3DSAMPLERSTATETYPE ST[5] = {D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER, D3DSAMP_MIPFILTER, D3DSAMP_ADDRESSU, D3DSAMP_ADDRESSV};
            if (s->samp_set[1][ST[k]]) IDirect3DDevice9_SetSamplerState(d, 1, ST[k], s->samp[1][ST[k]]);
        }
    }
    IDirect3DDevice9_SetFVF(d, VTX_FVF);
    static unsigned logged; if (logged++ < 2) d9log("water: shader draw (mode %d)", g_opt_water);
    return 1;
}
