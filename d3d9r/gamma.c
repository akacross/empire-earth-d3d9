/* Gamma as a post pass (the gamma option, settings.ini gamma=, 100 = off).
 * IDirect3DDevice9::SetGammaRamp does nothing for a windowed swap chain (ours always is; DXVK and Windows
 * both ignore it there), so before Present the frame is copied to a texture and drawn back onto the back buffer
 * through a pixel shader that looks each channel up in a 256x1 table. After Present the untouched copy is put
 * back: the engine relies on the back buffer keeping its contents between frames (cursor save-under, CPU writes),
 * so the corrected image must not stay in it. The shader is compiled at run time with D3DCompile from
 * d3dcompiler_47.dll (part of Windows 10+ and of Wine/Proton), so the DLL carries no shader bytecode. Off
 * (gamma 100), nothing here runs. MSAA: called after ms_read (the back buffer holds the whole frame) and the
 * restore leaves the back buffer as the MSAA target last resolved into it, so neither flag changes. */
#include "d9r.h"
#include <math.h>
#include <d3dcommon.h>

typedef HRESULT (WINAPI *D3DCompile_t)(const void *, SIZE_T, const char *, const void *, void *, const char *,
                                       const char *, UINT, UINT, void **, void **);
static const char HLSL[] =
    "sampler s0 : register(s0); sampler s1 : register(s1);\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR {\n"
    "  float3 c = tex2D(s0, uv).rgb;\n"
    "  return float4(tex2D(s1, float2(c.r * 255.0/256.0 + 0.5/256.0, 0.5)).r, tex2D(s1, float2(c.g * 255.0/256.0 + 0.5/256.0, 0.5)).r,\n"
    "                tex2D(s1, float2(c.b * 255.0/256.0 + 0.5/256.0, 0.5)).r, 1.0);\n"
    "}\n";

static struct {
    IDirect3DDevice9 *dev; int failed, lut_gamma; unsigned w, h;
    IDirect3DPixelShader9 *ps; IDirect3DTexture9 *copy, *lut; IDirect3DStateBlock9 *sb;
    int pending;                                  /* the back buffer holds the corrected frame: restore after Present */
} G;

static void g_release(void)
{
    if (G.ps) IDirect3DPixelShader9_Release(G.ps);
    if (G.copy) IDirect3DTexture9_Release(G.copy);
    if (G.lut) IDirect3DTexture9_Release(G.lut);
    if (G.sb) IDirect3DStateBlock9_Release(G.sb);
    memset(&G, 0, sizeof G);
}
void gamma_device_gone(void) { g_release(); }

static int g_make(DevState *s)
{
    if (G.dev != s->dev || G.w != s->bbw || G.h != s->bbh) { int f = G.failed && G.dev == s->dev; g_release(); G.failed = f; }
    if (G.failed) return 0;
    G.dev = s->dev; G.w = s->bbw; G.h = s->bbh;
    if (!G.ps) {
        HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
        D3DCompile_t comp = m ? (D3DCompile_t)GetProcAddress(m, "D3DCompile") : NULL;
        if (!comp) { d9log("gamma: d3dcompiler_47.dll not available: gamma off"); G.failed = 1; return 0; }
        ID3DBlob *code = NULL, *err = NULL;
        HRESULT hr = comp(HLSL, sizeof HLSL - 1, "gamma", NULL, NULL, "main", "ps_2_0", 0, 0, (void **)&code, (void **)&err);
        if (FAILED(hr) || !code) {
            d9log("gamma: shader compile failed %08lx %s", hr, err ? (const char *)err->lpVtbl->GetBufferPointer(err) : "");
            G.failed = 1; return 0;
        }
        hr = IDirect3DDevice9_CreatePixelShader(s->dev, (const DWORD *)code->lpVtbl->GetBufferPointer(code), &G.ps);
        code->lpVtbl->Release(code); if (err) err->lpVtbl->Release(err);
        if (FAILED(hr)) { d9log("gamma: CreatePixelShader failed %08lx", hr); G.failed = 1; return 0; }
    }
    if (!G.copy && FAILED(IDirect3DDevice9_CreateTexture(s->dev, s->bbw, s->bbh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &G.copy, NULL))) {
        d9log("gamma: copy texture failed"); G.failed = 1; return 0;
    }
    if (!G.lut && FAILED(IDirect3DDevice9_CreateTexture(s->dev, 256, 1, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &G.lut, NULL))) {
        d9log("gamma: table texture failed"); G.failed = 1; return 0;
    }
    if (!G.sb && FAILED(IDirect3DDevice9_CreateStateBlock(s->dev, D3DSBT_ALL, &G.sb))) { G.failed = 1; return 0; }
    if (G.lut_gamma != g_opt_gamma) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(IDirect3DTexture9_LockRect(G.lut, 0, &lr, NULL, 0))) {
            double g = g_opt_gamma / 100.0;
            for (int i = 0; i < 256; i++) {
                int v = (int)(pow(i / 255.0, 1.0 / g) * 255.0 + 0.5);
                ((DWORD *)lr.pBits)[i] = 0xff000000u | (DWORD)v << 16 | (DWORD)v << 8 | (DWORD)v;
            }
            IDirect3DTexture9_UnlockRect(G.lut, 0);
            G.lut_gamma = g_opt_gamma;
            d9log("gamma: %.2f (post pass)", g);
        }
    }
    return 1;
}

/* before Present, after ms_read */
void gamma_pre_present(DevState *s)
{
    G.pending = 0;
    if (g_opt_gamma == 100 || !s->dev || !s->back || !s->back->d3dsurf || !g_make(s)) return;
    IDirect3DDevice9 *d = s->dev;
    IDirect3DSurface9 *cs;
    IDirect3DTexture9_GetSurfaceLevel(G.copy, 0, &cs);
    HRESULT hr = IDirect3DDevice9_StretchRect(d, s->back->d3dsurf, NULL, cs, NULL, D3DTEXF_NONE);
    IDirect3DSurface9_Release(cs);
    if (FAILED(hr)) { static int n; if (!n++) d9log("gamma: copy failed %08lx", hr); return; }
    IDirect3DStateBlock9_Capture(G.sb);
    IDirect3DSurface9 *rt0 = NULL, *ds = NULL;
    IDirect3DDevice9_GetRenderTarget(d, 0, &rt0);
    IDirect3DDevice9_GetDepthStencilSurface(d, &ds);
    IDirect3DDevice9_SetRenderTarget(d, 0, s->back->d3dsurf);
    IDirect3DDevice9_SetDepthStencilSurface(d, NULL);
    D3DVIEWPORT9 vp = {0, 0, s->bbw, s->bbh, 0, 1};
    IDirect3DDevice9_SetViewport(d, &vp);
    IDirect3DDevice9_BeginScene(d);
    IDirect3DDevice9_SetPixelShader(d, G.ps);
    IDirect3DDevice9_SetVertexShader(d, NULL);
    IDirect3DDevice9_SetFVF(d, D3DFVF_XYZRHW | D3DFVF_TEX1);
    IDirect3DDevice9_SetTexture(d, 0, (IDirect3DBaseTexture9 *)G.copy);
    IDirect3DDevice9_SetTexture(d, 1, (IDirect3DBaseTexture9 *)G.lut);
    for (DWORD st = 0; st < 2; st++) {
        IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_MINFILTER, D3DTEXF_POINT);
        IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_MAGFILTER, st ? D3DTEXF_LINEAR : D3DTEXF_POINT);
        IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        IDirect3DDevice9_SetSamplerState(d, st, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    IDirect3DDevice9_SetRenderState(d, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHABLENDENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_SCISSORTESTENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_STENCILENABLE, FALSE);
    IDirect3DDevice9_SetRenderState(d, D3DRS_COLORWRITEENABLE, 0xf);
    IDirect3DDevice9_SetRenderState(d, D3DRS_SRGBWRITEENABLE, FALSE);
    float W = (float)s->bbw - 0.5f, H = (float)s->bbh - 0.5f;
    float q[4][6] = {{-0.5f, -0.5f, 0, 1, 0, 0}, {W, -0.5f, 0, 1, 1, 0}, {-0.5f, H, 0, 1, 0, 1}, {W, H, 0, 1, 1, 1}};
    IDirect3DDevice9_DrawPrimitiveUP(d, D3DPT_TRIANGLESTRIP, 2, q, sizeof q[0]);
    IDirect3DDevice9_EndScene(d);
    IDirect3DStateBlock9_Apply(G.sb);
    IDirect3DDevice9_SetRenderTarget(d, 0, rt0 ? rt0 : s->back->d3dsurf);
    IDirect3DDevice9_SetDepthStencilSurface(d, ds);
    if (rt0) IDirect3DSurface9_Release(rt0);
    if (ds) IDirect3DSurface9_Release(ds);
    G.pending = 1;
}

/* after Present: the uncorrected frame back into the back buffer */
void gamma_post_present(DevState *s)
{
    if (!G.pending) return;
    G.pending = 0;
    IDirect3DSurface9 *cs;
    IDirect3DTexture9_GetSurfaceLevel(G.copy, 0, &cs);
    IDirect3DDevice9_StretchRect(s->dev, cs, NULL, s->back->d3dsurf, NULL, D3DTEXF_NONE);
    IDirect3DSurface9_Release(cs);
}
