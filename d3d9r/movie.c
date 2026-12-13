/* Bink movies (intro logos, campaign cutscenes). Ported from DX7HRTnLDisplay.dll, decompiles in
 * re-work/gh/out/:
 *   CreateMovie (slot 8 with a destination rectangle, slot 9 full screen)   0x1000aa74 / 0x1000aa52
 *   DX7Movie::Initialize 0x10002535, CreateFrameBuffer 0x1000243f, PlayBink 0x10002765,
 *   RenderFrame 0x10002666, Stop 0x10002962, the Get* accessors 0x10002131.. and the destructor.
 *
 * DX7 decoded on its own thread (PlayBink) straight into a system-memory DX7Surface the size of the
 * movie, signalled an event per frame, and RenderFrame (main thread) waited for that event and then
 * CopyTo'd the surface onto the back buffer, stretched over all of it: the rectangle constructor sets byte
 * 0x5d ("use my rectangle") and then calls Initialize, which clears it, so the rectangle is never used.
 * Sound goes through Bink's DirectSound output on the engine mixer's IDirectSound (SEMixer vt+0xa8).
 *
 * Here the thread decodes into a private 32-bit buffer under a critical section; RenderFrame copies it
 * into a memory Surf and draws that onto the back buffer with the same textured-quad blit the engine's
 * own CopyTo uses (ras_blit_to_back, filtered). */
#include "d9r.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>

#define VT(obj) (*(void ***)(obj))

/* binkw32.dll (shipped with the game), loaded on first use */
typedef struct { uint32_t Width, Height, Frames, FrameNum; } BinkHead;
static struct {
    int tried, ok;
    void *(WINAPI *Open)(const char *name, uint32_t flags);
    void (WINAPI *Close)(void *bink);
    int (WINAPI *Wait)(void *bink);
    int (WINAPI *DoFrame)(void *bink);
    void (WINAPI *NextFrame)(void *bink);
    int (WINAPI *CopyToBuffer)(void *bink, void *dest, int pitch, uint32_t height, uint32_t x, uint32_t y, uint32_t flags);
    int (WINAPI *SetSoundSystem)(void *open, uintptr_t param);
    void *OpenDirectSound;
} BK;
#define BINKSURFACE32 3

static int bink_load(void)
{
    if (BK.tried) return BK.ok;
    BK.tried = 1;
    HMODULE m = GetModuleHandleA("binkw32.dll");
    if (!m) m = LoadLibraryA("binkw32.dll");
    if (!m) { d9log("movie: binkw32.dll not found"); return 0; }
#define G(f, n) (*(FARPROC *)&BK.f = GetProcAddress(m, n))
    G(Open, "_BinkOpen@8"); G(Close, "_BinkClose@4"); G(Wait, "_BinkWait@4"); G(DoFrame, "_BinkDoFrame@4");
    G(NextFrame, "_BinkNextFrame@4"); G(CopyToBuffer, "_BinkCopyToBuffer@28");
    G(SetSoundSystem, "_BinkSetSoundSystem@8");
#undef G
    BK.OpenDirectSound = (void *)GetProcAddress(m, "_BinkOpenDirectSound@4");
    BK.ok = BK.Open && BK.Close && BK.Wait && BK.DoFrame && BK.NextFrame && BK.CopyToBuffer;
    if (!BK.ok) d9log("movie: binkw32.dll is missing exports");
    return BK.ok;
}

/* the engine mixer's IDirectSound, as DX7 did: SEMixer::sActiveMixer, then a call through the pointer
 * held at mixer+0xa8 (not a vtable slot; no arguments) */
static void *engine_dsound(void)
{
    HMODULE m = GetModuleHandleA("Low-Level Engine.dll");
    void **pmixer = m ? (void **)GetProcAddress(m, "?sActiveMixer@SEMixer@@0PAV1@A") : NULL;
    if (!pmixer || !*pmixer) return NULL;
    void *(*get)(void) = *(void *(**)(void))((uint8_t *)*pmixer + 0xa8);
    return get ? get() : NULL;
}
static void *g_ds_set;

/* with the SDL Sound Mixer (sound/) active, Bink's sound goes into it instead of DirectSound */
static void *sdl_mixer_bink(void)
{
    HMODULE m = GetModuleHandleA("SDL Sound Mixer.dll");
    void *(*get)(void) = m ? (void *(*)(void))(void *)GetProcAddress(m, "SndBinkSoundSystem") : NULL;
    return get ? get() : NULL;
}

typedef struct Movie {
    void **vt;                   /* 0x00 */
    LONG refcount;               /* 0x04 UReferenceCounter */
    /* ---- ours */
    char path[MAX_PATH];
    unsigned long id;
    int looping, has_rect;
    GERect rect;                 /* destination when has_rect */
    volatile LONG playing, ready, just_started, stop, done;
    uint32_t w, h;
    uint32_t *buf;               /* decoded frame, w*h BGRX */
    LONG frame_seq, shown_seq;
    CRITICAL_SECTION cs;
    HANDLE thread, frame_ev;
    Surf *surf;                  /* main-thread copy, drawn onto the back buffer */
} Movie;

long ras_blit_to_back(Surf *src, const RECT *sr, Surf *dst, const RECT *dr, int use_ck, int linear);
long ras_fill_back(Surf *dst, const RECT *r, uint32_t argb);

static DWORD WINAPI play_bink(void *arg)
{
    Movie *mv = arg;
    _controlfp(_PC_53, _MCW_PC);                 /* DX7: UMSetFloatingPointPrecision(0x10000), rounding to nearest */
    _controlfp(_RC_NEAR, _MCW_RC);
    void *ds = NULL, *sdl = BK.SetSoundSystem ? sdl_mixer_bink() : NULL;
    if (sdl) {
        if (sdl != g_ds_set) { BK.SetSoundSystem(sdl, 0); g_ds_set = sdl; }
        ds = sdl;
    } else if ((ds = engine_dsound()) && ds != g_ds_set && BK.SetSoundSystem && BK.OpenDirectSound) {
        BK.SetSoundSystem(BK.OpenDirectSound, (uintptr_t)ds);
        g_ds_set = ds;
    }
    void *bk = BK.Open(mv->path, 0);
    if (!bk) {
        d9log("movie: BinkOpen('%s') failed", mv->path);
        mv->just_started = 0;
        SetEvent(mv->frame_ev);
        return 0;
    }
    BinkHead *hd = bk;
    uint32_t *buf = malloc((size_t)hd->Width * hd->Height * 4);
    if (!buf) { BK.Close(bk); mv->just_started = 0; return 0; }
    EnterCriticalSection(&mv->cs);
    mv->w = hd->Width; mv->h = hd->Height; mv->buf = buf;
    LeaveCriticalSection(&mv->cs);
    d9log("movie: playing '%s' %ux%u, %u frames%s", mv->path, hd->Width, hd->Height, hd->Frames,
          sdl ? ", sound through the SDL mixer" : ds ? ", sound through DirectSound" : " (no engine DirectSound: silent)");
    mv->playing = 1;
    mv->just_started = 0;
    while (!mv->stop && !mv->done) {
        while (BK.Wait(bk) && !mv->stop) Sleep(1);
        if (mv->stop) break;
        BK.DoFrame(bk);
        EnterCriticalSection(&mv->cs);
        BK.CopyToBuffer(bk, mv->buf, (int)(mv->w * 4), mv->h, 0, 0, BINKSURFACE32);
        mv->frame_seq++;
        mv->ready = 1;
        LeaveCriticalSection(&mv->cs);
        SetEvent(mv->frame_ev);
        if (!mv->looping && hd->FrameNum == hd->Frames) mv->done = 1;
        if (!mv->stop && !mv->done) BK.NextFrame(bk);
    }
    mv->playing = 0;
    SetEvent(mv->frame_ev);
    BK.Close(bk);
    d9log("movie: '%s' %s", mv->path, mv->done ? "finished" : "stopped");
    return 0;
}

static Movie *movie_create(const char *path, unsigned long id, const GERect *rect, int looping);
static Movie *movie_new(const uint8_t *spec, unsigned long id, const GERect *rect, int looping)
{
    if (!bink_load()) return NULL;
    /* FSFileSpec: vt+0x28, +0x14, +0x1c each return a UString whose +4 is the text */
    const char *a = *(const char **)((uint8_t *)((void *(TC *)(const void *))VT(spec)[0x28 / 4])(spec) + 4);
    const char *b = *(const char **)((uint8_t *)((void *(TC *)(const void *))VT(spec)[0x14 / 4])(spec) + 4);
    const char *c = *(const char **)((uint8_t *)((void *(TC *)(const void *))VT(spec)[0x1c / 4])(spec) + 4);
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s%s%s", a ? a : "", b ? b : "", c ? c : "");
    return movie_create(path, id, rect, looping);
}
static Movie *movie_create(const char *path, unsigned long id, const GERect *rect, int looping)
{
    if (!bink_load()) return NULL;
    Movie *mv = calloc(1, sizeof *mv);
    if (!mv) return NULL;
    mv->vt = mov_vtbl;
    mv->refcount = 1;
    snprintf(mv->path, sizeof mv->path, "%s", path);
    mv->id = id;
    mv->looping = looping;
    if (rect) { mv->has_rect = 1; mv->rect = *rect; }
    mv->just_started = 1;
    InitializeCriticalSection(&mv->cs);
    mv->frame_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    mv->thread = CreateThread(NULL, 0, play_bink, mv, 0, NULL);
    d9log("CreateMovie('%s', id %lu, %s%s)", mv->path, id, rect ? "rect" : "full screen", looping ? ", looping" : "");
    if (!mv->thread) { mv->just_started = 0; d9log("movie: CreateThread failed"); }
    return mv;
}

/* CreateMovie(FSFileSpec const &, id, GERectangle const &, bool looping) */
void *TC SLOT(ras, 8)(void *self, const uint8_t *spec, unsigned long id, const GERect *rect, unsigned char looping)
{ (void)self; return movie_new(spec, id, rect, looping); }
/* CreateMovie(FSFileSpec const &, id) */
void *TC SLOT(ras, 9)(void *self, const uint8_t *spec, unsigned long id)
{ (void)self; return movie_new(spec, id, NULL, 0); }

#define M ((Movie *)self)

void *TC SLOT(mov, 0)(void *self, unsigned int flags)      /* scalar deleting destructor */
{
    M->stop = 1;
    if (M->thread) { WaitForSingleObject(M->thread, 5000); CloseHandle(M->thread); }
    if (M->frame_ev) CloseHandle(M->frame_ev);
    if (M->surf) ((void *(TC *)(void *, unsigned))VT(M->surf)[0])(M->surf, 1);
    free(M->buf);
    DeleteCriticalSection(&M->cs);
    if (flags & 1) free(self);
    return self;
}
void *TC SLOT(mov, 1)(void *self, void *ret)               /* GetFilename: UString by hidden pointer */
{
    E.UString_ctor(ret, M->path);
    return ret;
}
unsigned char TC SLOT(mov, 2)(void *self) { return (unsigned char)M->looping; }
unsigned char TC SLOT(mov, 3)(void *self) { return (unsigned char)(M->playing != 0); }
unsigned char TC SLOT(mov, 4)(void *self) { return (unsigned char)(M->ready != 0); }
unsigned char TC SLOT(mov, 5)(void *self) { return (unsigned char)(M->just_started != 0); }
/* Stop: DX7 0x10002962 sets the stop flag and waits (INFINITE) for the event PlayBink sets as its last act, after
   clearing "playing", BinkClose and clearing "just started". Waiting for our thread to end gives the same state. */
void TC SLOT(mov, 7)(void *self)
{
    M->stop = 1;
    if (M->thread) WaitForSingleObject(M->thread, 10000);
    M->just_started = 0;
}

__attribute__((optimize("no-partial-inlining")))
long TC SLOT(mov, 6)(void *self)                           /* RenderFrame */
{
    if (!M->just_started && !M->playing) return 7;
    WaitForSingleObject(M->frame_ev, 100);           /* DX7 waited (forever) for the next decoded frame */
    if (!M->playing || !M->ready) return GE_OK;
    DevState *s = dst(&g_ras, M->id);
    if (!s->dev || !s->back) return GE_OK;
    EnterCriticalSection(&M->cs);
    if (!M->surf || M->surf->desc.width != M->w || M->surf->desc.height != M->h) {
        if (M->surf) ((void *(TC *)(void *, unsigned))VT(M->surf)[0])(M->surf, 1);
        GESurfDesc d = {0};
        d.type = 4; d.fmt = 1; d.width = M->w; d.height = M->h; d.depth = 32;
        M->surf = surf_new(s->back->screen, &d, SK_MEM);
    }
    long rv = GE_OK;
    if (M->surf && M->shown_seq != M->frame_seq) {
        Surf *f = M->surf;
        if (((long (TC *)(void *))srf_vtbl[26])(f) == GE_OK) {
            for (uint32_t y = 0; y < M->h; y++) memcpy(f->bits + y * f->pitch, M->buf + y * M->w, M->w * 4);
            ((long (TC *)(void *))srf_vtbl[31])(f);
        }
        M->shown_seq = M->frame_seq;
    }
    LeaveCriticalSection(&M->cs);
    if (!M->surf) return GE_FAIL;
    RECT sr = {0, 0, (LONG)M->w, (LONG)M->h}, dr = {0, 0, (LONG)s->bbw, (LONG)s->bbh};   /* DX7: always the whole back surface */
    /* Deliberate deviation from DX7 (asked for by the user): the intro (EE-AOC 0x5439b5, rectangle 0,0-640,480,
     * the only movie the engine plays) is scaled to fit the screen with its aspect kept, centred, black bars.
     * DX7 stretches it over the whole screen (see above). */
    if (M->has_rect && lroundf(M->rect.left) == 0 && lroundf(M->rect.top) == 0 && lroundf(M->rect.right) == 640 &&
        lroundf(M->rect.bottom) == 480 && (s->bbw > 640 || s->bbh > 480)) {
        float k = fminf((float)s->bbw / 640.0f, (float)s->bbh / 480.0f);
        LONG w = lroundf(640.0f * k), h = lroundf(480.0f * k);
        LONG x = ((LONG)s->bbw - w) / 2, y = ((LONG)s->bbh - h) / 2;
        RECT bars[4] = {{0, 0, x, (LONG)s->bbh}, {x + w, 0, (LONG)s->bbw, (LONG)s->bbh},
                        {x, 0, x + w, y}, {x, y + h, x + w, (LONG)s->bbh}};
        for (int i = 0; i < 4; i++)
            if (bars[i].right > bars[i].left && bars[i].bottom > bars[i].top) ras_fill_back(s->back, &bars[i], 0xff000000);
        dr = (RECT){x, y, x + w, y + h};
    }
    rv = ras_blit_to_back(M->surf, &sr, s->back, &dr, 0, 1);
    static int n;
    if (n++ < 3) d9log("movie: frame drawn %ldx%ld -> %ld,%ld-%ld,%ld (%ld)", sr.right, sr.bottom, dr.left, dr.top, dr.right, dr.bottom, rv);
    return rv;
}

/* Test hook: with D9R_TESTMOVIE=<path> in the environment, the first frames after start-up play that
 * movie through the same object and methods the engine's intro uses. Only for checking playback when
 * the game's own intro is switched off (dreXmod SkipIntroMovie). Like the intro (EE-AOC 0x5439b5, which
 * plays Movies\Sierra.bik, MadDocSoftware.bik and Empire Earth.bik through CreateMovie with the
 * rectangle 0,0-640,480 and no looping) it uses that rectangle; D9R_TESTMOVIE_FULL=1 uses the full screen
 * form (slot 9) instead. */
void movie_test_hook(unsigned long id)
{
    static int state;                            /* 0 unchecked, 1 playing, 2 done/off */
    static Movie *mv;
    if (state == 2) return;
    if (state == 0) {
        char p[MAX_PATH];
        DWORD n = GetEnvironmentVariableA("D9R_TESTMOVIE", p, sizeof p);
        if (!n || n >= sizeof p) { state = 2; return; }
        static const GERect intro = {480.0f, 0.0f, 640.0f, 0.0f};      /* bottom, left, right, top */
        char full[8];
        int is_full = GetEnvironmentVariableA("D9R_TESTMOVIE_FULL", full, sizeof full) && full[0] == '1';
        mv = movie_create(p, id, is_full ? NULL : &intro, 0);
        if (!mv) { state = 2; return; }
        state = 1;
    }
    void *self = mv;
    if (SLOT(mov, 6)(self) == 7) {
        d9log("movie test: done");
        SLOT(mov, 0)(self, 1);
        mv = NULL; state = 2;
    }
}
