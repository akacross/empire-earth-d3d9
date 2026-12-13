/* D3D7-style render state and texture stage state calls, mapped to D3D9.
 *
 * The DX7 renderer's state code is transcribed using D3D7 numbers; this file converts them.
 * Most render states kept their numbers in D3D9. Texture filtering and addressing moved from
 * texture stage states to sampler states, and the mip filter values shifted down by one.
 * D3D7 colour keying (no D3D9 equivalent) is emulated: colour-keyed texels get alpha 0 at
 * upload (surface.c) and an alpha test discards them while COLORKEYENABLE is on. */
#include "d9r.h"

#define D7RS_ANTIALIAS          2
#define D7RS_TEXTUREPERSPECTIVE 4
#define D7RS_COLORKEYENABLE     41
#define D7RS_ZBIAS              47

static int rs_passthrough(DWORD st)
{
    switch (st) {
    case 7: case 8: case 9: case 14: case 15: case 16: case 19: case 20: case 22: case 23:
    case 24: case 25: case 26: case 27: case 28: case 29: case 34: case 35: case 36: case 37:
    case 38: case 48: case 52: case 53: case 54: case 55: case 56: case 57: case 58: case 59:
    case 60: case 128: case 129: case 130: case 131: case 132: case 133: case 134: case 135:
    case 136: case 137: case 139: case 140: case 141: case 142: case 143: case 145: case 146:
    case 147: case 148: case 151:
        return 1;
    }
    return 0;
}

static void apply_alpha(DevState *s, int tex_has_ck)
{
    IDirect3DDevice9 *d = s->dev;
    if (s->colorkey_rs && tex_has_ck && !s->rs[15]) {
        IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHATESTENABLE, TRUE);
        IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHAFUNC, D3DCMP_GREATER);
        IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHAREF, 0);
    } else {
        IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHATESTENABLE, s->rs[15]);
        IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHAFUNC, s->rs_set[25] ? s->rs[25] : D3DCMP_ALWAYS);
        IDirect3DDevice9_SetRenderState(d, D3DRS_ALPHAREF, s->rs[24]);
    }
}

static int g_last_ck;
void d7_apply_colorkey(DevState *s, int tex_has_ck)
{
    g_last_ck = tex_has_ck;
    apply_alpha(s, tex_has_ck);
}
/* A keyed texture drawn with COLORKEYENABLE off while alpha blending or the alpha test is on is the one case where
   our upload (keyed texels baked to alpha 0) and DX7 (keyed texels keep their own alpha) give different pixels.
   Logs the first such draws per site. */
void ck_probe(DevState *s, const char *site)
{
    if (!g_last_ck || s->colorkey_rs || !(s->rs[27] || s->rs[15])) return;
    static int n;
    if (n++ >= 12) return;
    d9log("colour key probe (%s): keyed texture with COLORKEYENABLE off, blend %lu (%lu/%lu), alpha test %lu (func %lu ref %lu)",
          site, s->rs[27], s->rs[19], s->rs[20], s->rs[15], s->rs[25], s->rs[24]);
}

void d7_rs(DevState *s, DWORD st, DWORD v)
{
    if (!s->dev) return;
    if (st < 256) { s->rs[st] = v; s->rs_set[st] = 1; }
    switch (st) {
    case D7RS_ANTIALIAS: case D7RS_TEXTUREPERSPECTIVE:
        return;                                   /* always on / not in D3D9 */
    case D7RS_COLORKEYENABLE:
        s->colorkey_rs = v != 0;
        apply_alpha(s, g_last_ck);
        return;
    case D7RS_ZBIAS: {                            /* 0..16 integer -> small float depth bias */
        float b = -(float)v * 0.000015f;
        IDirect3DDevice9_SetRenderState(s->dev, D3DRS_DEPTHBIAS, *(DWORD *)&b);
        return;
    }
    case 15: case 24: case 25:
        apply_alpha(s, g_last_ck);
        return;
    }
    if (rs_passthrough(st))
        IDirect3DDevice9_SetRenderState(s->dev, (D3DRENDERSTATETYPE)st, v);
    else {
        static uint8_t warned[256];
        if (st < 256 && !warned[st]++) d9log("d7_rs: unmapped D3D7 render state %lu = %lu", st, v);
    }
}

static DWORD mag7to9(DWORD v) { return v == 1 ? D3DTEXF_POINT : v == 5 ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR; }
static DWORD min7to9(DWORD v) { return v == 1 ? D3DTEXF_POINT : v == 3 ? D3DTEXF_ANISOTROPIC : D3DTEXF_LINEAR; }

static void samp(DevState *s, DWORD stage, D3DSAMPLERSTATETYPE t, DWORD v)
{
    if (stage < 2 && t < 16) { s->samp[stage][t] = v; s->samp_set[stage][t] = 1; }
    IDirect3DDevice9_SetSamplerState(s->dev, stage, t, v);
}

void d7_tss(DevState *s, DWORD stage, DWORD t, DWORD v)
{
    if (!s->dev) return;
    if (stage < 2 && t < 32) { s->tss[stage][t] = v; s->tss_set[stage][t] = 1; }
    switch (t) {
    case 12: samp(s, stage, D3DSAMP_ADDRESSU, v); samp(s, stage, D3DSAMP_ADDRESSV, v); return;
    case 13: samp(s, stage, D3DSAMP_ADDRESSU, v); return;
    case 14: samp(s, stage, D3DSAMP_ADDRESSV, v); return;
    case 15: samp(s, stage, D3DSAMP_BORDERCOLOR, v); return;
    case 16: samp(s, stage, D3DSAMP_MAGFILTER, mag7to9(v)); return;
    case 17:
    {   DWORD m = min7to9(v);
        opt_minfilter(s, stage, v, &m);           /* the anisotropy option; off: DX7's mapping */
        samp(s, stage, D3DSAMP_MINFILTER, m);     /* DX7 never sets MAXANISOTROPY: it stays 1 */
    }
        return;
    case 18: samp(s, stage, D3DSAMP_MIPFILTER, v ? v - 1 : 0); return;
    case 19: samp(s, stage, D3DSAMP_MIPMAPLODBIAS, v); return;
    case 20: samp(s, stage, D3DSAMP_MAXMIPLEVEL, v); return;
    case 21: samp(s, stage, D3DSAMP_MAXANISOTROPY, v); return;
    }
    IDirect3DDevice9_SetTextureStageState(s->dev, stage, (D3DTEXTURESTAGESTATETYPE)t, v);
}

void d7_reset_cache(DevState *s)
{
    memset(s->rs, 0, sizeof s->rs); memset(s->rs_set, 0, sizeof s->rs_set);
    memset(s->tss, 0, sizeof s->tss); memset(s->tss_set, 0, sizeof s->tss_set);
    memset(s->samp, 0, sizeof s->samp); memset(s->samp_set, 0, sizeof s->samp_set);
    s->colorkey_rs = 0;
}
