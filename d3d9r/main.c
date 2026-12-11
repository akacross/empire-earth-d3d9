/* Plug-in entry points, logging, engine binding. */
#include "d9r.h"
#include <stdio.h>
#include <stdarg.h>

#define RENDERER_NAME "Direct3D 9 (test)"   /* also given to DX7's rasterizer under D9R_DX7 (dx7pass.c) */

Ras g_ras;
EngineFns E;
char g_dir[MAX_PATH];

static HMODULE g_self;
static FILE *g_log;
static CRITICAL_SECTION g_logcs;
static uint8_t g_name[16];             /* engine UString with RENDERER_NAME */
static volatile LONG g_inited;
static int g_init_ok;
extern const char *d9_slot_names[7 * 128];
static volatile LONG g_unimpl_count[7 * 128];

void d9log(const char *fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_logcs);
    fprintf(g_log, "[%8lu] ", GetTickCount());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_logcs);
}

/* called by the generated default thunks */
void d9_unimpl(int code, void *self)
{
    if (code < 0 || code >= 7 * 128) return;
    if (InterlockedIncrement(&g_unimpl_count[code]) == 1)
        d9log("UNIMPLEMENTED (first call) this=%p  %s", self, d9_slot_names[code] ? d9_slot_names[code] : "?");
}

/* ---------------------------------------------------------------- timing probes */
static LONGLONG g_qpf, g_win_start, g_last_frame;
static LONGLONG g_pt[P_NCAT]; static uint32_t g_pn[P_NCAT]; static uint64_t g_pa[P_NCAT];
static uint32_t g_frames, g_windows;
static const char *const PNAME[P_NCAT] = {"upload", "cpublit", "gpublit", "lockback", "dcback", "text", "present", "fill", "model", "clear", "zclear"};

LONGLONG prof_now(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
void prof_add(int cat, LONGLONG t0, uint32_t amount)
{
    g_pt[cat] += prof_now() - t0; g_pn[cat]++; g_pa[cat] += amount;
}
void prof_frame(void)
{
    LONGLONG now = prof_now();
    if (!g_qpf) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); g_qpf = f.QuadPart; g_win_start = now; }
    g_frames++;
    if (now - g_win_start < g_qpf) return;
    double ms = (double)(now - g_win_start) * 1000.0 / g_qpf / g_frames;
    g_windows++;
    if (ms > 20.0 || g_windows % 10 == 0) {
        double pres = (double)g_pt[P_PRESENT] * 1000.0 / g_qpf / g_frames;
        char buf[700]; int n = snprintf(buf, sizeof buf, "perf: %.1f ms/frame (%u frames), %.2f ms outside Present, %.0f vertex arrays and %.0f vertex accessor calls per frame |",
                                        ms, g_frames, ms - pres, (double)g_va_new / g_frames, (double)g_va_calls / g_frames);
        for (int i = 0; i < P_NCAT; i++)
            if (g_pn[i])
                n += snprintf(buf + n, sizeof buf - n, " %s %.2fms x%.1f %.0fpx", PNAME[i],
                              (double)g_pt[i] * 1000.0 / g_qpf / g_frames, (double)g_pn[i] / g_frames,
                              (double)g_pa[i] / g_frames);
        d9log("%s", buf);
    }
    memset(g_pt, 0, sizeof g_pt); memset(g_pn, 0, sizeof g_pn); memset(g_pa, 0, sizeof g_pa);
    g_frames = 0; g_win_start = now;
    g_va_new = g_va_calls = 0;
    (void)g_last_frame;
}

static void dump_unimpl_counts(void)
{
    for (int i = 0; i < 7 * 128; i++)
        if (g_unimpl_count[i])
            d9log("unimplemented %8ld calls  %s", g_unimpl_count[i], d9_slot_names[i] ? d9_slot_names[i] : "?");
}

static int bindsym(void **slot, HMODULE m, const char *sym)
{
    *slot = (void *)GetProcAddress(m, sym);
    if (!*slot) d9log("ERROR: engine export missing: %s", sym);
    return *slot != NULL;
}

static int bind_engine(void)
{
    HMODULE m = GetModuleHandleA("Low-Level Engine.dll");
    if (!m) { d9log("ERROR: Low-Level Engine.dll not loaded"); return 0; }
    int ok = 1;
#define B(field, sym) ok &= bindsym((void **)&E.field, m, sym)
    B(UString_ctor, "??0UString@@QAE@PBD@Z");
    B(UString_assign, "??4UString@@QAEAAV0@PBD@Z");
    B(Ras_ctor, "??0GERasterizer@@IAE@ABVUString@@@Z");
    B(Ras_AddValidScreen, "?AddValidScreen@GERasterizer@@UAEJPAVGEScreen@@@Z");
    B(Ras_Deactivate, "?Deactivate@GERasterizer@@UAEJXZ");
    B(Ras_SetAlphaTesting, "?SetAlphaTesting@GERasterizer@@UAEXKK@Z");
    B(Ras_SetAlphaTestingCompareState, "?SetAlphaTestingCompareState@GERasterizer@@UAEXKK@Z");
    B(Ras_SetAlphaTestingRefValue, "?SetAlphaTestingRefValue@GERasterizer@@UAEXMK@Z");
    B(Ras_SetAntiAliasing, "?SetAntiAliasing@GERasterizer@@UAEXKK@Z");
    B(Ras_SetBlending, "?SetBlending@GERasterizer@@UAEXKKK@Z");
    B(Ras_SetColorKeying, "?SetColorKeying@GERasterizer@@UAEXKK@Z");
    B(Ras_SetCulling, "?SetCulling@GERasterizer@@UAEXK@Z");
    B(Ras_SetDisplayNoTextureMode, "?SetDisplayNoTextureMode@GERasterizer@@UAEX_NK@Z");
    B(Ras_SetDisplayOverdrawMode, "?SetDisplayOverdrawMode@GERasterizer@@UAEX_NK@Z");
    B(Ras_SetDithering, "?SetDithering@GERasterizer@@UAEXKK@Z");
    B(Ras_SetDrawStyle, "?SetDrawStyle@GERasterizer@@UAEXKK@Z");
    B(Ras_SetFog, "?SetFog@GERasterizer@@UAEXKK@Z");
    B(Ras_SetFogColor, "?SetFogColor@GERasterizer@@UAEXABVGEColor@@K@Z");
    B(Ras_SetFogRange, "?SetFogRange@GERasterizer@@UAEXMMK@Z");
    B(Ras_SetFogType, "?SetFogType@GERasterizer@@UAEXKK@Z");
    B(Ras_SetFogValue, "?SetFogValue@GERasterizer@@UAEXMK@Z");
    B(Ras_SetLighting, "?SetLighting@GERasterizer@@UAEXKK@Z");
    B(Ras_SetProjectionMode, "?SetProjectionMode@GERasterizer@@UAEXKK@Z");
    B(Ras_SetShading, "?SetShading@GERasterizer@@UAEXKK@Z");
    B(Ras_SetShadingColorSource, "?SetShadingColorSource@GERasterizer@@UAEXKK@Z");
    B(Ras_SetSpecular, "?SetSpecular@GERasterizer@@UAEXKK@Z");
    B(Ras_SetViewport, "?SetViewport@GERasterizer@@UAEXABVGEViewport@@K@Z");
    B(Ras_SetWaitForVSync, "?SetWaitForVSync@GERasterizer@@UAEX_NK@Z");
    B(Ras_SetZBuffer, "?SetZBuffer@GERasterizer@@UAEXKK@Z");
    B(Ras_SetZCompare, "?SetZCompare@GERasterizer@@UAEXKK@Z");
    B(Ras_GetScreenCount, "?GetScreenCount@GERasterizer@@QBEKXZ");
    B(Ras_Activate, "?Activate@GERasterizer@@QAEJXZ");
    B(Ras_sActive, "?sActiveRasterizer@GERasterizer@@1PAV1@A");
    B(URef_Dereference, "?Dereference@UReferenceCounter@@QAEXXZ");
    B(Tex_Dereference, "?Dereference@GETexture@@QAEXXZ");
    B(Tex_Promote, "?Promote@GETexture@@QAEJXZ");
    B(PackColor, "?GEPackColor@@YAKKABVGEColor@@M@Z");
    B(PackColor4, "?GEPackColor@@YAKKKKKK@Z");
    B(UnpackRed, "?GEUnpackRed@@YAEKK@Z");
    B(UnpackGreen, "?GEUnpackGreen@@YAEKK@Z");
    B(UnpackBlue, "?GEUnpackBlue@@YAEKK@Z");
    B(UnpackAlpha, "?GEUnpackAlpha@@YAEKK@Z");
    B(Xform_Apply, "?Apply@GETransformation@@QBEXABV1@AAV1@@Z");
    B(Color_Normalize, "?Normalize@GEColor@@QAEXXZ");
    B(Plane_IsBelow, "?IsPointOnOrBelowPlane@GE3DPlane@@QBE_NABVGE3DPoint@@@Z");
    B(Xform_ApplyPt, "?Apply@GETransformation@@QBEXABVGE3DPoint@@AAV2@@Z");
    B(Mesh_VisibleRows, "?GetNumVisibleTileRows@GETerrainMesh@@QBEKXZ");
    B(Ras_IsPerspModelVisible, "?IsPerspectiveModelVisible@GERasterizer@@IAEXPAVGEModel@@MPAVGEViewport@@AAVGETransformation@@AA_N3@Z");
    B(Ras_IsOrthoModelVisible, "?IsOrthographicModelVisible@GERasterizer@@IAEXPAVGEModel@@PAVGEViewport@@AAVGETransformation@@AA_N3@Z");
    B(Ras_GetPixelSize, "?GetPixelSize@GERasterizer@@QAEMPAVGEModel@@PAVGEViewport@@AAVGETransformation@@M_N@Z");
    B(Ras_sTransformStack, "?sTransformStack@GERasterizer@@1V?$vector@UTransformStack@GERasterizer@@V?$allocator@UTransformStack@GERasterizer@@@std@@@std@@A");
    B(FontBitmap_Draw, "?Draw@GEFontBitmap@@QAEJPAVGEText@@ABVGERectangle@@PAVGERasterizer@@K@Z");
    B(Window_GetClientOrigin, "?GetClientOrigin@GEWindow@@QAEABVGE2DPoint@@XZ");
    B(TMGetTime, "?TMGetTime@@YAKXZ");
    B(GEScreen_sInstance, "?sInstance@GEScreen@@0PAUHINSTANCE__@@A");
#undef B
    /* slot 57 is inherited from the engine unchanged */
    ras_vtbl[57] = (void *)E.Ras_SetProjectionMode;
    return ok;
}

/* one-time setup: done on the first plug-in call, not in DllMain */
int d9_init(void)
{
    if (InterlockedCompareExchange(&g_inited, 1, 0) != 0) return g_init_ok;
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s\\d3d9-renderer", g_dir);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof path, "%s\\d3d9-renderer\\log.txt", g_dir);
    g_log = fopen(path, "w");
    d9log("EE D3D9 renderer (test build) loaded from %s", g_dir);
    if (!bind_engine()) { d9log("ERROR: engine binding failed, refusing to run"); return 0; }
    InitializeCriticalSection(&g_ras.cs);
    E.UString_ctor(g_name, RENDERER_NAME);
    E.Ras_ctor(&g_ras, g_name);           /* engine base constructor */
    g_ras.base.vt = ras_vtbl;              /* our vtable over the engine's */
    d9log("rasterizer %p constructed (base %u bytes, ours %u)", (void *)&g_ras,
          (unsigned)sizeof(GERasterizerBase), (unsigned)sizeof(Ras));
    g_init_ok = 1;
    return 1;
}

/* ---------------------------------------------------------------- plug-in exports */
__declspec(dllexport) void *PIMGetName(void)  { d9_init(); return g_name; }
__declspec(dllexport) unsigned long PIMGetType(void) { return 0x72617374; /* 'rast' */ }
int dx7pass_on(void);
void *dx7pass_rasterizer(const char *name);
unsigned char dx7pass_is_valid(void);
void sdlin_install(void);
__declspec(dllexport) void *RPIMGetRasterizer(void)
{
    if (!d9_init()) return NULL;
    sdlin_install();                       /* keyboard and mouse through SDL (sdlin.c), before the engine creates its devices */
    return dx7pass_on() ? dx7pass_rasterizer(RENDERER_NAME) : &g_ras;    /* D9R_DX7=1: the real DX7 renderer (dx7pass.c) */
}

__declspec(dllexport) unsigned char PIMIsValid(void)
{
    if (!d9_init()) return 0;
    if (dx7pass_on()) return dx7pass_is_valid();
    unsigned char ok = 0;
    if (E.Ras_Activate(&g_ras) == 0 && E.Ras_GetScreenCount(&g_ras) > 0) ok = 1;
    ((long (TC *)(void *))ras_vtbl[12])(&g_ras);   /* Deactivate */
    d9log("PIMIsValid -> %d", ok);
    return ok;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_logcs);
        GetModuleFileNameA(inst, g_dir, MAX_PATH);
        char *p = strrchr(g_dir, '\\');
        if (p) *p = 0;
        /* the engine FreeLibrary()s plug-ins it is not using; vtables may still be referenced */
        HMODULE pin;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           (LPCSTR)DllMain, &pin);
    } else if (reason == DLL_PROCESS_DETACH && reserved) {
        dump_unimpl_counts();
        d9log("process exit");
    }
    return TRUE;
}
