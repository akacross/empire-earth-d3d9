/* Live check of layouts/ge_layout.h: read the running engine's objects through the header,
 * and compare each field with what the engine's own exported getters return. */
#include <windows.h>
#include <stdio.h>
#include "../layouts/ge_layout.h"

typedef void (*logfn)(const char *fmt, ...);

#define THISCALL __attribute__((thiscall))
typedef unsigned long THISCALL (*get_ul)(const void *);
typedef unsigned long THISCALL (*get_ul_id)(const void *, unsigned long);
typedef void *        THISCALL (*get_p_id)(const void *, unsigned long);
typedef float         THISCALL (*get_f_id)(const void *, unsigned long);
typedef float         THISCALL (*get_f)(const void *);
typedef unsigned char THISCALL (*get_b_id)(const void *, unsigned long);
typedef unsigned char THISCALL (*get_b)(const void *);
typedef void *        THISCALL (*get_p)(const void *);

static int ok_ptr(const void *p, size_t n) { return p && !IsBadReadPtr(p, n); }

int layout_check(HMODULE real, logfn log)
{
    HMODULE eng = GetModuleHandleA("Low-Level Engine.dll");
    void *(*rpim)(void) = (void *(*)(void))(void *)GetProcAddress(real, "RPIMGetRasterizer");
    if (!eng || !rpim) { log("layout: engine or RPIMGetRasterizer missing"); return -1; }
#define E(sym) ((void *)GetProcAddress(eng, sym))
#define D(sym) ((void *)GetProcAddress(real, sym))
    int bad = 0, n = 0;
#define CHECK(desc, mine, theirs, fmt) do { n++; int eq_ = ((mine) == (theirs)); bad += !eq_; \
        log("layout %-4s %-34s header=" fmt "  engine=" fmt, eq_ ? "ok" : "BAD", desc, mine, theirs); } while (0)
#define INFO(desc, v, fmt) log("layout info %-34s " fmt, desc, v)

    GERasterizerBase *r = rpim();
    if (!ok_ptr(r, sizeof *r)) { log("layout: rasterizer pointer %p unreadable", (void *)r); return -1; }
    CHECK("rasterizer vtable", r->vt, D("??_7DX7TnLRasterizer@@6B@"), "%p");

    unsigned long cnt = (unsigned long)(r->screens.last - r->screens.first);
    CHECK("GetScreenCount", cnt, ((get_ul)E("?GetScreenCount@GERasterizer@@QBEKXZ"))(r), "%lu");
    CHECK("GetIsActivated", (unsigned)r->activated, (unsigned)((get_b)E("?GetIsActivated@GERasterizer@@QBE_NXZ"))(r), "%u");
    CHECK("GetAmbientIntensity", r->ambient_intensity, ((get_f)E("?GetAmbientIntensity@GERasterizer@@QBEMXZ"))(r), "%g");
    CHECK("GetAmbientColor", (void *)&r->ambient_color, ((get_p)E("?GetAmbientColor@GERasterizer@@QBEABVGEColor@@XZ"))(r), "%p");
    CHECK("GetIsPolyAreaProfiling", (unsigned)r->poly_area_profiling, (unsigned)((get_b)E("?GetIsPolyAreaProfiling@GERasterizer@@QAE_NXZ"))(r), "%u");
    INFO("culling", r->culling, "%lu");
    INFO("screen_id", r->screen_id, "%lu");
    INFO("ambient rgb", (double)r->ambient_color.r, "%g");
    if (!cnt) return bad;

    for (unsigned long id = 0; id < cnt && id < 4; id++) {
        GEScreenRecord *s = r->screens.first[id];
        log("layout ---- screen %lu record %p", id, (void *)s);
        if (!ok_ptr(s, sizeof *s)) { log("layout: record unreadable"); bad++; continue; }
        CHECK("GetViewport", (void *)s, ((get_p_id)E("?GetViewport@GERasterizer@@QBEAAVGEViewport@@K@Z"))(r, id), "%p");
        CHECK("GetScreen", s->screen, ((get_p_id)E("?GetScreen@GERasterizer@@QBEPAVGEScreen@@K@Z"))(r, id), "%p");
        CHECK("GetPrimarySurface", s->primary, ((get_p_id)E("?GetPrimarySurface@GERasterizer@@QBEPAVGESurface@@K@Z"))(r, id), "%p");
        CHECK("GetSecondarySurface", s->secondary, ((get_p_id)E("?GetSecondarySurface@GERasterizer@@QBEPAVGESurface@@K@Z"))(r, id), "%p");
        CHECK("GetRenderTarget", s->render_target, ((get_p_id)E("?GetRenderTarget@GERasterizer@@QBEPAVGESurface@@K@Z"))(r, id), "%p");
        CHECK("GetWindow", s->window, ((get_p_id)E("?GetWindow@GERasterizer@@QBEPAVGEWindow@@K@Z"))(r, id), "%p");
        CHECK("GetFramesPerSecond", s->fps, ((get_f_id)E("?GetFramesPerSecond@GERasterizer@@QBEMK@Z"))(r, id), "%g");
        CHECK("GetDrawnPolysPerFrame", s->polys_per_frame, ((get_f_id)E("?GetDrawnPolysPerFrame@GERasterizer@@QBEMK@Z"))(r, id), "%g");
        CHECK("GetScenePolysPerFrame", s->scene_polys_per_frame, ((get_f_id)E("?GetScenePolysPerFrame@GERasterizer@@QBEMK@Z"))(r, id), "%g");
        CHECK("GetTotalTextureChangesPerFrame", s->tex_changes_per_frame, ((get_f_id)E("?GetTotalTextureChangesPerFrame@GERasterizer@@QBEMK@Z"))(r, id), "%g");
        CHECK("GetAlphaTestingRefValue", s->alpha_ref, ((get_f_id)E("?GetAlphaTestingRefValue@GERasterizer@@QBEMK@Z"))(r, id), "%g");
        CHECK("GetZBuffer", s->zbuffer, ((get_ul_id)E("?GetZBuffer@GERasterizer@@QBEKK@Z"))(r, id), "%lu");
        CHECK("GetZCompare", s->zcompare, ((get_ul_id)E("?GetZCompare@GERasterizer@@QBEKK@Z"))(r, id), "%lu");
        CHECK("GetShading", s->shading, ((get_ul_id)E("?GetShading@GERasterizer@@QBEKK@Z"))(r, id), "%lu");
        CHECK("GetLighting", s->lighting, ((get_ul_id)E("?GetLighting@GERasterizer@@QBEKK@Z"))(r, id), "%lu");
        CHECK("GetFog", s->fog, ((get_ul_id)E("?GetFog@GERasterizer@@QBEKK@Z"))(r, id), "%lu");
        CHECK("GetAlphaTesting", s->alpha_testing, ((get_ul_id)E("?GetAlphaTesting@GERasterizer@@QBEKK@Z"))(r, id), "%lu");
        CHECK("GetIsScreenActivated", (unsigned)s->screen_activated, (unsigned)((get_b_id)E("?GetIsScreenActivated@GERasterizer@@QBE_NK@Z"))(r, id), "%u");

        GEScreenBase *sc = s->screen;
        if (ok_ptr(sc, sizeof *sc)) {
            CHECK("screen vtable", sc->vt, D("??_7DX7Screen@@6B@"), "%p");
            CHECK("GEScreen::GetTextureManager", sc->texture_manager, ((get_p)E("?GetTextureManager@GEScreen@@QBEPAVGETextureManager@@XZ"))(sc), "%p");
            CHECK("GERasterizer::GetTextureManager", sc->texture_manager, ((get_p_id)E("?GetTextureManager@GERasterizer@@QBEPAVGETextureManager@@K@Z"))(r, id), "%p");
            CHECK("GEScreen::GetRasterizerIndex", sc->rasterizer_index, ((get_ul)E("?GetRasterizerIndex@GEScreen@@QBEKXZ"))(sc), "%lu");
        }
        void *surfs[3] = { s->primary, s->secondary, s->render_target };
        for (int k = 0; k < 3; k++) {
            GESurfaceBase *sf = surfs[k];
            if (!ok_ptr(sf, sizeof *sf)) continue;
            char d[48]; snprintf(d, sizeof d, "surface %d vtable", k);
            CHECK(d, sf->vt, D("??_7DX7Surface@@6B@"), "%p");
            INFO("  refcount", (long)sf->refcount, "%ld");
        }
        GEWindow *w = s->window;
        if (ok_ptr(w, sizeof *w)) {
            CHECK("GEWindow::GetOSRepresentation", w->hwnd, ((get_p)E("?GetOSRepresentation@GEWindow@@QBEPAUHWND__@@XZ"))(w), "%p");
            CHECK("GEWindow::GetWidth", w->width, ((get_ul)E("?GetWidth@GEWindow@@QBEKXZ"))(w), "%lu");
            CHECK("GEWindow::GetHeight", w->height, ((get_ul)E("?GetHeight@GEWindow@@QBEKXZ"))(w), "%lu");
            RECT rc = {0};
            int iw = IsWindow((HWND)w->hwnd);
            if (iw) GetClientRect((HWND)w->hwnd, &rc);
            log("layout info  window IsWindow=%d client=%ldx%ld header=%lux%lu flags=%#lx b=%u",
                iw, rc.right, rc.bottom, w->width, w->height, w->flags, w->flag18);
        }
        INFO("frames counter", s->frames, "%lu");
        INFO("scene_polys counter", s->scene_polys, "%lu");
        INFO("tex_changes counter", s->tex_changes, "%lu");
        INFO("stats_time", s->stats_time, "%lu");
        INFO("current_texture", s->current_texture, "%p");
        INFO("wait_vsync", (unsigned)s->wait_vsync, "%u");
    }
    log("layout summary: %d checks, %d mismatches", n, bad);
    return bad;
}
