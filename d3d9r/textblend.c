/* Text blended into the back buffer the way GDI blends it under DX7.
 * DX7 draws GEText with ExtTextOutA on the surface's DC. Under Wine that DC is a 32-bit DIB over the surface's
 * memory (D7VK's GetDC), so Wine's dibdrv blends each antialiased glyph pixel into the pixel already there:
 * glyph level 0..16 (GGO_GRAY4); <= 1 leaves the pixel alone, >= 16 writes the text colour, anything between
 * moves each channel towards the text colour within a range taken from a gamma ramp (Wine dlls/gdi32/dibdrv,
 * graphics.c get_range / primitives.c aa_color). That is not an alpha blend, so it can't be done with the
 * blend unit: the region under the string is copied to a texture and a pixel shader applies GDI's integer
 * formula to it. Rendering white text on black gives ramp[level] in every channel, which is how the levels
 * are read back from the GDI scratch bitmap (ras.c). ras.c checks the formula against Wine's own output once
 * (text self-test in the log). D9R_TEXTBLEND=0, or ctl `textblend 0`, uses the old alpha blend instead. */
#include "d9r.h"
#include <d3dcommon.h>

const uint8_t g_gdi_ramp[17] = {
    0,    0x4d, 0x68, 0x7c, 0x8c, 0x9a, 0xa7, 0xb2, 0xbd,
    0xc7, 0xd0, 0xd9, 0xe1, 0xe9, 0xf0, 0xf8, 0xff,
};

/* the glyph level behind a white-on-black scratch value: 0 = untouched (level 0 or 1), 16 = full, -1 = not a GDI value */
int gdi_level(uint8_t v)
{
    static int8_t inv[256]; static int ready;
    if (!ready) {
        for (int i = 0; i < 256; i++) inv[i] = -1;
        inv[0] = 0;
        for (int l = 2; l < 16; l++) inv[g_gdi_ramp[l]] = (int8_t)l;
        inv[255] = 16;
        ready = 1;
    }
    return inv[v];
}

static inline uint8_t aa_color(uint8_t dst, uint8_t text, uint8_t mn, uint8_t mx)
{
    if (dst == text) return dst;
    if (dst > text) return (uint8_t)(text + (uint32_t)(dst - text) * (uint32_t)(mx - text) / (0xffu - text));
    return (uint8_t)(text - (uint32_t)(text - dst) * (uint32_t)(text - mn) / text);
}
static inline void get_range(int aa, uint32_t t, uint8_t *mn, uint8_t *mx)
{
    *mn = (uint8_t)(g_gdi_ramp[aa] * t / 0xff);
    *mx = (uint8_t)(g_gdi_ramp[16 - aa] + (0xffu - g_gdi_ramp[16 - aa]) * t / 0xff);
}
/* one pixel, as dibdrv's draw_glyph_8888 does it (text and dst are 0x00RRGGBB) */
uint32_t gdi_aa_pixel(uint32_t dst, uint32_t text, int level)
{
    if (level <= 1) return dst;
    if (level >= 16) return text;
    uint32_t out = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        uint8_t t = (uint8_t)(text >> sh), mn, mx;
        get_range(level, t, &mn, &mx);
        out |= (uint32_t)aa_color((uint8_t)(dst >> sh), t, mn, mx) << sh;
    }
    return out;
}

/* ---------------------------------------------------------------- the GPU side */
typedef HRESULT (WINAPI *D3DCompile_t)(const void *, SIZE_T, const char *, const void *, void *, const char *,
                                       const char *, UINT, UINT, void **, void **);
static const char VS[] =
    "float4 SZ : register(c0);\n"                 /* 2/w, -2/h: the 2D projection set2d builds */
    "struct O { float4 p : POSITION; float2 uv : TEXCOORD0; };\n"
    "O main(float4 p : POSITION, float2 uv : TEXCOORD0) { O o; o.p = float4(p.x * SZ.x - 1, p.y * SZ.y + 1, 0, 1); o.uv = uv; return o; }\n";
/* all values are integers 0..255 held in floats; each division's true quotient is at most 255 and, when not
   whole, at least 1/255 from the next integer, so floor(q + 0.001) is the integer division */
static const char PS[] =
    "sampler L : register(s0); sampler D : register(s1);\n"
    "float4 LT : register(c0);\n"                 /* level texture w, h, 1/w, 1/h */
    "float4 CO : register(c1);\n"                 /* the copy's origin in quad pixels, 1/w, 1/h of its texture */
    "float4 FG : register(c2);\n"                 /* text colour, opaque */
    "float4 BG : register(c3);\n"                 /* background colour, shadow */
    "float4 SH : register(c4);\n"                 /* shadow colour */
    "float4 MC : register(c5); float4 SC : register(c6);\n"   /* the main and shadow cells in quad pixels */
    "float aac(float d, float t, float mn, float mx) {\n"
    "  if (d == t) return d;\n"
    "  if (d > t) return t + floor((d - t) * (mx - t) / (255.0 - t) + 0.001);\n"
    "  return t - floor((t - d) * (t - mn) / t + 0.001);\n"
    "}\n"
    /* one glyph's level as ramp[l] (lo) and ramp[16 - l] (hi): lo 0 leaves the pixel, 255 is full coverage */
    "float3 gdi1(float3 d, float3 t, float lo, float hi) {\n"
    "  if (lo < 0.5) return d;\n"
    "  if (lo > 254.5) return t;\n"
    "  float3 mn = floor(lo * t / 255.0 + 0.001), mx = hi + floor((255.0 - hi) * t / 255.0 + 0.001);\n"
    "  return float3(aac(d.r, t.r, mn.r, mx.r), aac(d.g, t.g, mn.g, mx.g), aac(d.b, t.b, mn.b, mx.b));\n"
    "}\n"
    /* r, g: the first glyph on this pixel; b, a: a later glyph overlapping it */
    "float3 gdi(float3 d, float3 t, float4 lv) {\n"
    "  float4 v = floor(lv * 255.0 + 0.5);\n"
    "  return gdi1(gdi1(d, t, v.r, v.g), t, v.b, v.a);\n"
    "}\n"
    "bool inside(float2 i, float4 r) { return i.x >= r.x && i.y >= r.y && i.x < r.z && i.y < r.w; }\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR {\n"
    "  float2 i = floor(uv * LT.xy);\n"
    "  float3 d = floor(tex2D(D, (i - CO.xy + 0.5) * CO.zw).rgb * 255.0 + 0.5);\n"
    "  if (BG.w > 0.5) {\n"
    "    if (FG.w > 0.5 && inside(i, SC)) d = BG.rgb;\n"
    "    d = gdi(d, SH.rgb, tex2D(L, (i - 0.5) * LT.zw));\n"
    "  }\n"
    "  if (FG.w > 0.5 && inside(i, MC)) d = BG.rgb;\n"
    "  d = gdi(d, FG.rgb, tex2D(L, (i + 0.5) * LT.zw));\n"
    "  return float4(d / 255.0, 1.0);\n"
    "}\n";

static struct {
    IDirect3DDevice9 *dev; int failed;
    IDirect3DVertexShader9 *vs; IDirect3DPixelShader9 *ps;
    IDirect3DTexture9 *copy; UINT cw, ch;
} T;

void textblend_device_gone(void)
{
    if (T.vs) IDirect3DVertexShader9_Release(T.vs);
    if (T.ps) IDirect3DPixelShader9_Release(T.ps);
    if (T.copy) IDirect3DTexture9_Release(T.copy);
    memset(&T, 0, sizeof T);
}

static ID3DBlob *compile(D3DCompile_t comp, const char *src, const char *prof)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = comp(src, strlen(src), "textblend", NULL, NULL, "main", prof, 0, 0, (void **)&code, (void **)&err);
    if (FAILED(hr) || !code) {
        d9log("text: %s compile failed %08lx %s", prof, hr, err ? (const char *)err->lpVtbl->GetBufferPointer(err) : "");
        code = NULL;
    }
    if (err) err->lpVtbl->Release(err);
    return code;
}

/* shaders and a copy texture of at least w x h for this device; 0 when unavailable (the old blend is used) */
int textblend_ready(DevState *s, UINT w, UINT h, IDirect3DVertexShader9 **vs, IDirect3DPixelShader9 **ps,
                    IDirect3DTexture9 **copy, UINT *cw, UINT *ch)
{
    if (T.dev && T.dev != s->dev) textblend_device_gone();
    if (T.failed || !s->dev) return 0;
    T.dev = s->dev;
    if (!T.ps) {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        D3DCompile_t comp = m ? (D3DCompile_t)GetProcAddress(m, "D3DCompile") : NULL;
        ID3DBlob *v = comp ? compile(comp, VS, "vs_3_0") : NULL, *p = comp ? compile(comp, PS, "ps_3_0") : NULL;
        HRESULT h1 = E_FAIL, h2 = E_FAIL;
        if (v) h1 = IDirect3DDevice9_CreateVertexShader(s->dev, v->lpVtbl->GetBufferPointer(v), &T.vs);
        if (p) h2 = IDirect3DDevice9_CreatePixelShader(s->dev, p->lpVtbl->GetBufferPointer(p), &T.ps);
        if (v) v->lpVtbl->Release(v);
        if (p) p->lpVtbl->Release(p);
        if (FAILED(h1) || FAILED(h2)) {
            d9log("text: GDI blend shaders unavailable (%08lx %08lx): approximate text edges", h1, h2);
            textblend_device_gone(); T.failed = 1; return 0;
        }
        d9log("text: GDI blend shaders ready");
    }
    if (!T.copy || T.cw < w || T.ch < h) {
        UINT nw = T.cw ? T.cw : 512, nh = T.ch ? T.ch : 64;
        while (nw < w) nw *= 2;
        while (nh < h) nh *= 2;
        if (T.copy) { IDirect3DTexture9_Release(T.copy); T.copy = NULL; }
        if (FAILED(IDirect3DDevice9_CreateTexture(s->dev, nw, nh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &T.copy, NULL))) {
            d9log("text: copy texture %ux%u failed", nw, nh); T.copy = NULL; T.cw = T.ch = 0; return 0;
        }
        T.cw = nw; T.ch = nh;
    }
    *vs = T.vs; *ps = T.ps; *copy = T.copy; *cw = T.cw; *ch = T.ch;
    return 1;
}
