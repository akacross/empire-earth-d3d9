/* SDL Sound Mixer: a sound plug-in for Empire Earth (Low-Level Engine 'snd ' PIM module) that replaces
 * "Miles Sound System Mixer.dll". It implements the same flat SPIM* interface, decodes the game's WAV and MP3
 * samples itself (dr_wav, dr_mp3) and mixes them in float at 48 kHz, played through SDL3 (or SDL2).
 * The Miles mixer opened a 22,050 Hz 16-bit device, so everything was played at half the assets' rate.
 *
 * Interface notes (from the Miles mixer and Low-Level Engine.dll; see analysis/audio.md):
 *  - SESample is a UString (16 bytes, name text at +4) followed by: +0x10 shared wave data (a reference-counted
 *    object, freed through vtable slot 0 by UReferenceCounter::Dereference), +0x14 mixer, +0x18 pan (-1..1),
 *    +0x1c pitch, +0x20 volume (0..1), +0x24 channel (-1: none), +0x28 data size in bytes, +0x2c size /
 *    granularity, +0x30 granularity, +0x34 playback rate, +0x38 looping.
 *  - channel status: 5 playing, 6 not playing, 10 bad channel; errors 2 (busy / nothing to stop), 3 (no sample),
 *    13 (sample already on another channel).
 *  - the game takes mixer 0 from SEMixer::GetMixer; the engine lists sound plug-ins in directory order, so the
 *    EXE's import of GetMixer is pointed at a function that lists this mixer first.
 *
 * Environment: D9R_AUDIO=miles keeps the Miles mixer (this one reports itself invalid); D9R_AUDIO_VOICES sets the
 * number of channels (default 32, at most 64); D9R_AUDIO_RATE the output rate (default 48000). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <math.h>

#define DR_WAV_IMPLEMENTATION
#define DR_WAV_NO_STDIO
#include "external/dr_wav.h"
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "external/dr_mp3.h"
#include "out.h"

#define TC __attribute__((thiscall))
#define EXPORT __declspec(dllexport)
#define MIXER_NAME "SDL Sound Mixer"
#define MAX_VOICES 64

/* ---------------------------------------------------------------- log */
static char g_dir[MAX_PATH];
static FILE *g_log;
static CRITICAL_SECTION g_logcs;
void sndlog(const char *fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_logcs);
    va_list a; va_start(a, fmt);
    fprintf(g_log, "[%lu] ", GetTickCount());
    vfprintf(g_log, fmt, a);
    fputc('\n', g_log); fflush(g_log);
    va_end(a);
    LeaveCriticalSection(&g_logcs);
}

/* ---------------------------------------------------------------- engine functions */
static struct {
    void (TC *UString_ctor)(void *self, const char *s);
    void *(TC *UString_assign)(void *self, const void *other);
    void (TC *Dereference)(void *self);
    void *(TC *Sample_copy)(void *self, const void *other);
    const void *(TC *File_GetVolume)(const void *self);
    const void *(TC *File_GetDirectory)(const void *self);
    const void *(TC *File_GetFile)(const void *self);
    long (TC *Mem_GetLength)(const void *self, unsigned long *len);
    const uint8_t *(TC *Mem_GetData)(const void *self);
    const void *(TC *Mixer_GetName)(void *self);
    long (__cdecl *GetMixer)(unsigned long i, void **out);
    unsigned long (__cdecl *GetCount)(void);
    void *Mem_vtable;
    void *(__cdecl *op_new)(size_t);
} E;
static int g_bound;
static const char *ustr(const void *u) { return u ? *(const char *const *)((const uint8_t *)u + 4) : NULL; }

static int bind_engine(void)
{
    if (g_bound) return g_bound > 0;
    HMODULE lle = GetModuleHandleA("Low-Level Engine.dll"), crt = GetModuleHandleA("msvcrt.dll");
    g_bound = -1;
    if (!lle || !crt) return 0;
    int ok = 1;
#define B(f, n) if (!(*(void **)&E.f = (void *)GetProcAddress(lle, n))) { sndlog("missing engine export %s", n); ok = 0; }
    B(UString_ctor, "??0UString@@QAE@PBD@Z");
    B(UString_assign, "??4UString@@QAEAAV0@ABV0@@Z");
    B(Dereference, "?Dereference@UReferenceCounter@@QAEXXZ");
    B(Sample_copy, "??0SESample@@QAE@ABV0@@Z");
    B(File_GetVolume, "?GetVolume@FSBasicFile@@UBEABVUString@@XZ");
    B(File_GetDirectory, "?GetDirectory@FSBasicFile@@UBEABVUString@@XZ");
    B(File_GetFile, "?GetFile@FSBasicFile@@UBEABVUString@@XZ");
    B(Mem_GetLength, "?GetLength@FSMemoryFile@@UBEJAAK@Z");
    B(Mem_GetData, "?GetData@FSMemoryFile@@QBEPBEXZ");
    B(Mixer_GetName, "?GetName@SEMixer@@QAEABVUString@@XZ");
    B(GetMixer, "?GetMixer@SEMixer@@SAJKAAPAV1@@Z");
    B(GetCount, "?GetCount@SEMixer@@SAKXZ");
    B(Mem_vtable, "??_7FSMemoryFile@@6B@");
#undef B
    if (!(*(void **)&E.op_new = (void *)GetProcAddress(crt, "??2@YAPAXI@Z"))) { sndlog("missing msvcrt operator new"); ok = 0; }
    g_bound = ok ? 1 : -1;
    return ok;
}

/* ---------------------------------------------------------------- sample data */
typedef struct Wave {
    int mp3;
    float *pcm;                 /* PCM: decoded frames, interleaved */
    uint8_t *bytes;             /* MP3: the file */
    size_t nbytes;
    uint64_t frames;            /* MP3: 0 until known */
    unsigned ch, rate, gran;    /* gran: bytes per frame of the original data (Miles' "granularity") */
    size_t srcbytes;            /* original data size: positions are reported in these bytes */
} Wave;

/* the reference-counted holder the engine keeps at SESample+0x10: {vtable, count, wave} */
typedef struct Holder { void **vt; long ref; Wave *w; } Holder;
static void wave_free(Wave *w)
{
    if (!w) return;
    free(w->pcm);
    free(w->bytes);
    free(w);
}
static void *TC holder_delete(Holder *h, int flags)
{
    wave_free(h->w); h->w = NULL;
    if (flags & 1) free(h);
    return h;
}
static void *g_holder_vt[1] = { (void *)holder_delete };

#define S_FIELD(s, off, T) (*(T *)((uint8_t *)(s) + (off)))
#define S_NAME(s)    ustr(s)
#define S_HOLDER(s)  S_FIELD(s, 0x10, Holder *)
#define S_PAN(s)     S_FIELD(s, 0x18, float)
#define S_PITCH(s)   S_FIELD(s, 0x1c, float)
#define S_VOL(s)     S_FIELD(s, 0x20, float)
#define S_CHAN(s)    S_FIELD(s, 0x24, int)
#define S_SIZE(s)    S_FIELD(s, 0x28, uint32_t)
#define S_COUNT(s)   S_FIELD(s, 0x2c, uint32_t)
#define S_GRAN(s)    S_FIELD(s, 0x30, uint32_t)
#define S_RATE(s)    S_FIELD(s, 0x34, uint32_t)
#define S_LOOP(s)    S_FIELD(s, 0x38, char)
static Wave *s_wave(void *s) { Holder *h = S_HOLDER(s); return h ? h->w : NULL; }

/* ---------------------------------------------------------------- voices */
#define MP3_WIN 2048
typedef struct Voice {
    void *smp;                  /* SESample on this channel, or NULL */
    Wave *w;
    int playing, loop;
    double pos;                 /* in source frames */
    float gl, gr;               /* gains */
    double step;                /* source frames per output frame */
    /* MP3: a window of decoded frames [base, base + n), with 3 frames of history before it */
    drmp3 *dec;
    float *win;                 /* (3 + MP3_WIN) * ch floats */
    uint64_t base, n;
    int ended;
} Voice;

static CRITICAL_SECTION g_cs;
static Voice g_v[MAX_VOICES];
static unsigned g_nvoices, g_maxvoices = 32, g_rate = 48000;
static float g_master = 1.0f, g_master_movie = 1.0f;   /* movies play at full level, as through Miles' DirectSound */
static int g_active;
static const SndOut *g_out;
static char g_outdesc[64];

static void voice_close_dec(Voice *v)
{
    if (v->dec) { drmp3_uninit(v->dec); free(v->dec); v->dec = NULL; }
    free(v->win); v->win = NULL;
    v->base = v->n = 0; v->ended = 0;
}
static void voice_gains(Voice *v)
{
    void *s = v->smp;
    if (!s) return;
    float vol = S_VOL(s), pan = S_PAN(s);
    if (vol < 0) vol = 0; else if (vol > 1) vol = 1;
    if (pan < -1) pan = -1; else if (pan > 1) pan = 1;
    /* balance: full level on both sides at the centre, the far side fading out towards a hard pan */
    float p = (pan + 1) * 0.5f;
    v->gl = vol * (p > 0.5f ? 2 * (1 - p) : 1);
    v->gr = vol * (p < 0.5f ? 2 * p : 1);
}
static void voice_step(Voice *v)
{
    if (!v->smp || !v->w) return;
    float pitch = S_PITCH(v->smp);
    if (!(pitch > 0)) pitch = 1;
    v->step = (double)v->w->rate * pitch / (double)g_rate;
}

/* MP3: make source frame i readable (with 1 frame of history and 2 ahead); returns the window pointer for
 * frame i, or NULL past the end */
static int mp3_open(Voice *v)
{
    if (v->dec) return 1;
    v->dec = calloc(1, sizeof *v->dec);
    if (!v->dec || !drmp3_init_memory(v->dec, v->w->bytes, v->w->nbytes, NULL)) { free(v->dec); v->dec = NULL; return 0; }
    v->win = calloc((3 + MP3_WIN) * v->w->ch, sizeof(float));
    v->base = v->n = 0; v->ended = 0;
    return v->win != NULL;
}
static unsigned g_mp3_seeks;
static void mp3_fill(Voice *v, uint64_t from)
{
    unsigned ch = v->w->ch;
    if (from != v->base + v->n) {               /* seek (loop, offset): restart the window there */
        drmp3_seek_to_pcm_frame(v->dec, from);
        g_mp3_seeks++;
        memset(v->win, 0, 3 * ch * sizeof(float));
        v->ended = 0;
    } else if (v->n >= 3) {
        memmove(v->win, v->win + (v->n) * ch, 3 * ch * sizeof(float));   /* keep the last 3 frames */
    }
    v->base = from;
    v->n = v->ended ? 0 : drmp3_read_pcm_frames_f32(v->dec, MP3_WIN, v->win + 3 * ch);
    if (v->n < MP3_WIN) {
        v->ended = 1;
        if (!v->w->frames) v->w->frames = from + v->n;
    }
}
/* sample (channel c) of source frame i */
static inline float frame_at(Voice *v, int64_t i, unsigned c)
{
    Wave *w = v->w;
    if (i < 0) i = 0;
    if (!w->mp3) {
        if ((uint64_t)i >= w->frames) {
            if (!v->loop || !w->frames) return 0;
            i %= (int64_t)w->frames;
        }
        return w->pcm[(size_t)i * w->ch + c];
    }
    if ((uint64_t)i < v->base) { if ((uint64_t)i + 3 >= v->base) return v->win[(3 - (v->base - i)) * w->ch + c]; return 0; }
    if ((uint64_t)i >= v->base + v->n) return 0;
    return v->win[(3 + (i - v->base)) * w->ch + c];
}

/* ---------------------------------------------------------------- Bink movie audio
 * Bink plays movie sound through a "sound system": BinkSetSoundSystem(sysopen, param) calls sysopen(param), which
 * returns an open function; Bink calls open(bs, rate, bits, channels, flags, bink) with its BINKSND struct, and the
 * open function fills in 8 stdcall callbacks and the format (layout from binkw32.dll's waveOut output):
 *   [0] Ready(bs) [1] Lock(bs, &addr, &len) [2] Unlock(bs, filled) [3] Volume(bs, 0..65536, 32768 normal)
 *   [4] Pan(bs, 0..65536, 32768 centre) [5] Pause(bs, on) [6] SetOnOff(bs, 1 on / 0 off / other: query) [7] Close(bs)
 *   [8] best buffer size (in 16-bit terms) [9] sound dropped out [10] on/off [11] latency [13] rate [14] bits
 *   [15] channels; 0x48 onwards is the output's own (the struct is at least 0xc0 bytes).
 * The renderer's movie player (d3d9r/movie.c) uses this when this mixer is the active one (SndBinkSoundSystem). */
#define MAX_STREAMS 4
typedef struct Stream {
    int used, on, paused;
    unsigned rate, bits, ch, bpf;               /* bpf: bytes per frame */
    uint8_t *ring, *stage;
    size_t cap, rd, fill, chunk;                /* in bytes */
    double pos;                                 /* fraction of a frame past rd */
    float hist[3][2];                           /* the 3 frames before rd, for interpolation */
    float gain, pan;
    uint32_t *bs;
} Stream;
static Stream g_st[MAX_STREAMS];

static float st_sample(Stream *t, size_t frame, unsigned c)
{
    size_t off = (t->rd + frame * t->bpf) % t->cap;
    unsigned sc = t->ch > 1 ? c : 0;
    if (t->bits == 16) {
        size_t o = (off + sc * 2) % t->cap;
        int16_t v = (int16_t)(t->ring[o] | (t->ring[(o + 1) % t->cap] << 8));
        return v / 32768.0f;
    }
    return (t->ring[(off + sc) % t->cap] - 128) / 128.0f;
}
static void mix_streams(float *out, int frames)
{
    for (int k = 0; k < MAX_STREAMS; k++) {
        Stream *t = &g_st[k];
        if (!t->used || !t->on || t->paused) continue;
        double step = (double)t->rate / g_rate;
        float p = (t->pan + 1) * 0.5f, gl = t->gain * (p > 0.5f ? 2 * (1 - p) : 1) * g_master_movie, gr = t->gain * (p < 0.5f ? 2 * p : 1) * g_master_movie;
        for (int f = 0; f < frames; f++) {
            if (t->fill < 3 * t->bpf) { if (t->bs) t->bs[9] = 1; break; }   /* underrun: Bink is told */
            float tt = (float)t->pos;
            for (unsigned c = 0; c < 2; c++) {
                float y0 = t->hist[2][c], y1 = st_sample(t, 0, c), y2 = st_sample(t, 1, c), y3 = st_sample(t, 2, c);
                float v = y1 + 0.5f * tt * (y2 - y0 + tt * (2 * y0 - 5 * y1 + 4 * y2 - y3 + tt * (3 * (y1 - y2) + y3 - y0)));
                out[2 * f + c] += v * (c ? gr : gl);
            }
            t->pos += step;
            while (t->pos >= 1.0 && t->fill >= t->bpf) {
                t->hist[0][0] = t->hist[1][0]; t->hist[0][1] = t->hist[1][1];
                t->hist[1][0] = t->hist[2][0]; t->hist[1][1] = t->hist[2][1];
                t->hist[2][0] = st_sample(t, 0, 0); t->hist[2][1] = st_sample(t, 0, 1);
                t->rd = (t->rd + t->bpf) % t->cap; t->fill -= t->bpf; t->pos -= 1.0;
            }
        }
    }
}

static FILE *g_dump;
static void mix(float *out, int frames)
{
    memset(out, 0, sizeof(float) * 2 * frames);
    EnterCriticalSection(&g_cs);
    for (unsigned k = 0; k < g_nvoices; k++) {
        Voice *v = &g_v[k];
        if (!v->playing || !v->w) continue;
        Wave *w = v->w;
        if (w->mp3 && !mp3_open(v)) { v->playing = 0; continue; }
        float gl = v->gl * g_master, gr = v->gr * g_master;
        for (int f = 0; f < frames; f++) {
            int64_t i = (int64_t)v->pos;
            if (w->mp3) {
                /* frames i-1 .. i+2 are read; the window holds [base-3, base+n) (3 frames of history) */
                uint64_t u = (uint64_t)i, end = v->base + v->n;
                if (v->ended && u >= end) {
                    if (v->loop && w->frames) { v->pos -= (double)w->frames; if (v->pos < 0) v->pos = 0; i = (int64_t)v->pos; mp3_fill(v, (uint64_t)i); }
                    else { v->playing = 0; break; }
                } else if (i - 1 < (int64_t)v->base - 3 || u > end) {
                    mp3_fill(v, u ? u - 1 : 0);                         /* outside the window (offset): seek */
                } else if (u + 2 >= end && !v->ended) {
                    mp3_fill(v, end);                                   /* the next block, keeping history */
                }
            } else if ((uint64_t)i >= w->frames) {
                if (v->loop && w->frames) { while (v->pos >= (double)w->frames) v->pos -= (double)w->frames; i = (int64_t)v->pos; }
                else { v->playing = 0; break; }
            }
            float t = (float)(v->pos - (double)i);
            for (unsigned c = 0; c < 2; c++) {
                unsigned sc = w->ch > 1 ? c : 0;
                /* 4-point cubic (Catmull-Rom) interpolation */
                float y0 = frame_at(v, i - 1, sc), y1 = frame_at(v, i, sc), y2 = frame_at(v, i + 1, sc), y3 = frame_at(v, i + 2, sc);
                float s = y1 + 0.5f * t * (y2 - y0 + t * (2 * y0 - 5 * y1 + 4 * y2 - y3 + t * (3 * (y1 - y2) + y3 - y0)));
                out[2 * f + c] += s * (c ? gr : gl);
            }
            v->pos += v->step;
        }
    }
    mix_streams(out, frames);
    LeaveCriticalSection(&g_cs);
    for (int i = 0; i < 2 * frames; i++) {
        float s = out[i];
        out[i] = s > 1 ? 1 : s < -1 ? -1 : s;
    }
    if (g_dump) {                               /* D9R_AUDIO_DUMP: raw float stereo of the first 2 minutes */
        static size_t written;
        if (written < (size_t)g_rate * 120) { fwrite(out, sizeof(float) * 2, frames, g_dump); written += frames; }
        else { fclose(g_dump); g_dump = NULL; sndlog("dump closed"); }
    }
}

/* ---------------------------------------------------------------- loading */
static Wave *decode(const char *name, const uint8_t *data, size_t n)
{
    Wave *w = calloc(1, sizeof *w);
    if (!w) return NULL;
    const char *dot = name ? strrchr(name, '.') : NULL;
    int mp3 = (dot && !lstrcmpiA(dot, ".mp3")) || (n > 3 && !memcmp(data, "ID3", 3)) ||
              (n > 2 && data[0] == 0xff && (data[1] & 0xe0) == 0xe0 && memcmp(data, "RIFF", 4));
    if (!mp3) {
        drwav wav;
        if (drwav_init_memory(&wav, data, n, NULL)) {
            w->ch = wav.channels; w->rate = wav.sampleRate; w->gran = wav.fmt.blockAlign ? wav.fmt.blockAlign : 1;
            w->frames = wav.totalPCMFrameCount;
            w->srcbytes = (size_t)(w->frames * w->gran);
            if (w->ch >= 1 && w->ch <= 2 && w->frames && (w->pcm = malloc((size_t)w->frames * w->ch * sizeof(float))))
                w->frames = drwav_read_pcm_frames_f32(&wav, w->frames, w->pcm);
            drwav_uninit(&wav);
            if (w->pcm && w->frames) return w;
        }
        free(w->pcm);
        memset(w, 0, sizeof *w);
    }
    drmp3 d;
    if (drmp3_init_memory(&d, data, n, NULL)) {
        w->mp3 = 1; w->ch = d.channels; w->rate = d.sampleRate; w->gran = 1;
        drmp3_uninit(&d);
        if (w->ch >= 1 && w->ch <= 2 && (w->bytes = malloc(n))) {
            memcpy(w->bytes, data, n); w->nbytes = n; w->srcbytes = n;
            return w;
        }
    }
    free(w);
    return NULL;
}

/* MP3 length, decoded once on demand */
static uint64_t wave_frames(Wave *w)
{
    if (w->frames || !w->mp3) return w->frames;
    drmp3 d;
    if (drmp3_init_memory(&d, w->bytes, w->nbytes, NULL)) { w->frames = drmp3_get_pcm_frame_count(&d); drmp3_uninit(&d); }
    return w->frames;
}
/* positions are reported in bytes of the original data, as Miles did */
static uint32_t frames_to_bytes(Wave *w, double pos)
{
    if (!w->mp3) return (uint32_t)(pos * w->gran);
    uint64_t total = wave_frames(w);
    return total ? (uint32_t)(pos / (double)total * (double)w->srcbytes) : 0;
}
static double bytes_to_frames(Wave *w, uint32_t b)
{
    if (!w->mp3) return (double)(b / (w->gran ? w->gran : 1));
    uint64_t total = wave_frames(w);
    return w->srcbytes ? (double)b / (double)w->srcbytes * (double)total : 0;
}

/* ---------------------------------------------------------------- SPIM interface */
static void *g_window;
static uint8_t g_name[16] __attribute__((aligned(8)));
static int g_name_built;

static int valid_ch(unsigned c) { return c < g_nvoices; }

EXPORT long SPIMStopChannel(unsigned c)
{
    if (!valid_ch(c)) return 10;
    EnterCriticalSection(&g_cs);
    Voice *v = &g_v[c];
    long r = 2;
    if (v->smp) {
        S_CHAN(v->smp) = -1;
        v->smp = NULL; v->w = NULL; v->playing = 0;
        voice_close_dec(v);
        r = 0;
    }
    LeaveCriticalSection(&g_cs);
    return r;
}
EXPORT long SPIMStopAllChannels(void)
{
    long r = 0;
    for (unsigned c = 0; c < g_nvoices; c++) r = SPIMStopChannel(c);
    return r;
}
EXPORT char SPIMIsChannelBusyPlaying(unsigned c)
{
    if (!valid_ch(c)) return 10;
    if (!g_v[c].smp) return 6;
    return g_v[c].playing ? 5 : 6;
}
EXPORT long SPIMCreateChannels(unsigned n)
{
    if (g_nvoices) return 2;
    if (n > g_maxvoices) n = g_maxvoices;
    EnterCriticalSection(&g_cs);
    memset(g_v, 0, sizeof g_v);
    g_nvoices = n;
    LeaveCriticalSection(&g_cs);
    sndlog("%u channels", n);
    return 0;
}
EXPORT long SPIMDestroyChannels(void)
{
    SPIMStopAllChannels();
    EnterCriticalSection(&g_cs);
    g_nvoices = 0;
    LeaveCriticalSection(&g_cs);
    return 0;
}
EXPORT unsigned long SPIMGetChannelCount(void) { return g_nvoices; }
EXPORT unsigned long SPIMGetMaximumChannelCount(void) { return g_active ? g_maxvoices : 0; }
/* The engine's DirectMusic player (SEConductor::InitializeConductor) initialises DirectMusic on the mixer's
 * IDirectSound, as do Bink movies when this mixer isn't the one playing them (see SndBinkSoundSystem): one is
 * created on first request; game sounds, music and movie sound with this mixer stay on SDL */
static void *g_ds;
EXPORT void *SPIMGetDirectSoundInterface(void)
{
    static int tried;
    if (g_ds || tried) return g_ds;
    tried = 1;
    {
        void *ra = __builtin_return_address(0); HMODULE hm = NULL; char mn[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, ra, &hm)) GetModuleFileNameA(hm, mn, sizeof mn);
        sndlog("DirectSound requested from %p (%s +%#lx)", ra, strrchr(mn, '\\') ? strrchr(mn, '\\') + 1 : mn, hm ? (unsigned long)((uint8_t *)ra - (uint8_t *)hm) : 0);
    }
    HMODULE m = LoadLibraryA("dsound.dll");
    long (WINAPI *create)(const GUID *, void **, void *) = m ? (void *)GetProcAddress(m, "DirectSoundCreate") : NULL;
    void *ds = NULL;
    if (!create || create(NULL, &ds, NULL) < 0 || !ds) { sndlog("no DirectSound for movies"); return NULL; }
    HWND w = g_window && IsWindow((HWND)g_window) ? (HWND)g_window : GetForegroundWindow();
    long (WINAPI *setcoop)(void *, HWND, DWORD) = (*(void ***)ds)[6];
    setcoop(ds, w ? w : GetDesktopWindow(), 2 /* DSSCL_PRIORITY */);
    g_ds = ds;
    sndlog("DirectSound %p created (window %p)", ds, (void *)w);
    return g_ds;
}
EXPORT unsigned long SPIMGetHighestTimerDelay(void) { return 0; }
EXPORT float SPIMGetCPUUsage(void) { return 0.01f; }
EXPORT char SPIMProcessMessage(void) { return 1; }
EXPORT long SPIMMixAhead(void) { return 0; }                     /* SDL pulls the mix from its own thread */
EXPORT long SPIMSetLatency(unsigned long ms) { return 0; }
EXPORT void SPIMInitializeMixer(void **window) { g_window = window ? *window : NULL; }
EXPORT float SPIMGetVolume(void) { return g_master; }
EXPORT long SPIMSetVolume(float v)
{
    if (!(v >= 0 && v <= 1)) return 10;
    if (v != g_master) sndlog("master volume %.3f", v);
    g_master = v;
    return 0;
}

EXPORT void SPIMSetSampleLooping(void *s, char loop)
{
    S_LOOP(s) = loop;
    EnterCriticalSection(&g_cs);
    if (S_CHAN(s) >= 0 && valid_ch((unsigned)S_CHAN(s))) g_v[S_CHAN(s)].loop = loop != 0;
    LeaveCriticalSection(&g_cs);
}
EXPORT long SPIMSetSamplePan(void *s, float pan)
{
    S_PAN(s) = pan;
    EnterCriticalSection(&g_cs);
    if (S_CHAN(s) >= 0 && valid_ch((unsigned)S_CHAN(s))) voice_gains(&g_v[S_CHAN(s)]);
    LeaveCriticalSection(&g_cs);
    return 0;
}
EXPORT long SPIMSetSampleVolume(void *s, float vol)
{
    { static int nl; Wave *w = s_wave(s); if (nl < 60 && vol != S_VOL(s)) { nl++; sndlog("volume %.3f pan %.2f on %s (%s)", vol, S_PAN(s), S_NAME(s) ?: "?", w && w->mp3 ? "MP3" : "WAV"); } }
    S_VOL(s) = vol;
    EnterCriticalSection(&g_cs);
    if (S_CHAN(s) >= 0 && valid_ch((unsigned)S_CHAN(s))) voice_gains(&g_v[S_CHAN(s)]);
    LeaveCriticalSection(&g_cs);
    return 0;
}
EXPORT long SPIMSetSamplePitch(void *s, float pitch)
{
    S_PITCH(s) = pitch;
    EnterCriticalSection(&g_cs);
    if (S_CHAN(s) >= 0 && valid_ch((unsigned)S_CHAN(s))) voice_step(&g_v[S_CHAN(s)]);
    LeaveCriticalSection(&g_cs);
    return 0;
}
EXPORT unsigned long SPIMGetSampleOffset(void *s)
{
    unsigned long r = 0;
    EnterCriticalSection(&g_cs);
    if (S_CHAN(s) >= 0 && valid_ch((unsigned)S_CHAN(s)) && g_v[S_CHAN(s)].w) r = frames_to_bytes(g_v[S_CHAN(s)].w, g_v[S_CHAN(s)].pos);
    LeaveCriticalSection(&g_cs);
    return r;
}
EXPORT long SPIMSetSampleOffset(void *s, unsigned long off)
{
    EnterCriticalSection(&g_cs);
    if (S_CHAN(s) >= 0 && valid_ch((unsigned)S_CHAN(s)) && g_v[S_CHAN(s)].w) g_v[S_CHAN(s)].pos = bytes_to_frames(g_v[S_CHAN(s)].w, off);
    LeaveCriticalSection(&g_cs);
    return 0;
}
/* total length and time left, in ms at the current playback rate */
EXPORT long SPIMGetSamplePlayBackTime(void *s, long *total, long *left)
{
    *total = *left = 0;
    if (S_CHAN(s) < 0 || !valid_ch((unsigned)S_CHAN(s))) return 1;
    EnterCriticalSection(&g_cs);
    Voice *v = &g_v[S_CHAN(s)];
    if (v->w) {
        double rate = v->step * g_rate;
        uint64_t frames = wave_frames(v->w);
        if (rate > 0) {
            *total = (long)(frames * 1000.0 / rate);
            *left = *total - (long)(v->pos * 1000.0 / rate);
            if (*left < 0) *left = 0;
        }
    }
    LeaveCriticalSection(&g_cs);
    return 0;
}

EXPORT long SPIMSetChannelSample(unsigned c, void *s)
{
    char st = SPIMIsChannelBusyPlaying(c);
    if (st != 6) return st;
    if (!s) { SPIMStopChannel(c); return 0; }
    if (S_CHAN(s) != -1) return S_CHAN(s) != (int)c ? 13 : 0;
    SPIMStopChannel(c);
    EnterCriticalSection(&g_cs);
    Voice *v = &g_v[c];
    v->smp = s; v->w = s_wave(s);
    S_CHAN(s) = (int)c;
    v->pos = 0; v->playing = 0; v->loop = S_LOOP(s) != 0;
    voice_gains(v); voice_step(v);
    LeaveCriticalSection(&g_cs);
    return 0;
}
EXPORT long SPIMPlayChannel(unsigned c)
{
    if (!valid_ch(c)) return 10;
    EnterCriticalSection(&g_cs);
    Voice *v = &g_v[c];
    long r;
    if (!v->smp || !v->w) r = 3;
    else if (v->playing) r = 2;
    else {                                      /* AIL_start_sample: from the beginning */
        v->pos = 0; v->playing = 1;
        if (v->w->mp3) { voice_close_dec(v); }
        r = 0;
    }
    LeaveCriticalSection(&g_cs);
    return r;
}

EXPORT void SPIMDeleteWaveData(void *s)
{
    if (S_CHAN(s) != -1) SPIMStopChannel((unsigned)S_CHAN(s));
    if (S_HOLDER(s)) { E.Dereference(S_HOLDER(s)); S_HOLDER(s) = NULL; }
}
EXPORT long SPIMDuplicateSample(void *s, void **out)
{
    Holder *h = S_HOLDER(s);
    void *d = E.op_new(0x3c);
    if (d) E.Sample_copy(d, s);
    if (h) h->ref++;
    if (d) S_HOLDER(d) = h;
    *out = d;
    return 0;
}

static uint8_t *read_disk(const void *file, size_t *n)
{
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s%s%s", ustr(E.File_GetVolume(file)) ?: "", ustr(E.File_GetDirectory(file)) ?: "", ustr(E.File_GetFile(file)) ?: "");
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { sndlog("can't open %s", path); return NULL; }
    DWORD sz = GetFileSize(f, NULL), got = 0;
    uint8_t *b = sz != INVALID_FILE_SIZE ? malloc(sz ? sz : 1) : NULL;
    if (b && (!ReadFile(f, b, sz, &got, NULL) || got != sz)) { free(b); b = NULL; }
    CloseHandle(f);
    *n = sz;
    return b;
}

EXPORT long SPIMLoadWaveData(void *file, void *s)
{
    const uint8_t *data = NULL; uint8_t *own = NULL; size_t n = 0;
    if (*(void **)file == E.Mem_vtable) {
        unsigned long len = 0;
        if (E.Mem_GetLength(file, &len) != 0) return 1;
        data = E.Mem_GetData(file); n = len;
    } else {
        if (!(own = read_disk(file, &n))) return 1;
        data = own;
    }
    const void *fname = E.File_GetFile(file);
    Wave *w = data ? decode(ustr(fname), data, n) : NULL;
    free(own);
    static int nl;
    if (!w) { sndlog("can't decode %s (%u bytes)", ustr(fname) ?: "?", (unsigned)n); return 9; }
    if (nl++ < 40) sndlog("loaded %s: %s %u Hz %u ch, %u bytes", ustr(fname) ?: "?", w->mp3 ? "MP3" : "WAV", w->rate, w->ch, (unsigned)n);
    Holder *h = malloc(sizeof *h);
    if (!h) { wave_free(w); return 8; }
    h->vt = g_holder_vt; h->ref = 1; h->w = w;
    E.UString_assign(s, fname);                 /* the sample takes the file's name, as with Miles */
    S_HOLDER(s) = h;
    S_SIZE(s) = (uint32_t)w->srcbytes;
    S_GRAN(s) = w->gran;
    S_COUNT(s) = (uint32_t)(w->srcbytes / w->gran);
    S_RATE(s) = w->rate;
    return 0;
}

static Stream *bs_stream(uint32_t *bs) { return *(Stream **)((uint8_t *)bs + 0x48); }
static int32_t WINAPI bk_ready(uint32_t *bs)
{
    Stream *t = bs_stream(bs);
    EnterCriticalSection(&g_cs);
    int r = t->on && !t->paused && t->cap - t->fill >= t->chunk;
    LeaveCriticalSection(&g_cs);
    return r;
}
static int32_t WINAPI bk_lock(uint32_t *bs, uint8_t **addr, uint32_t *len)
{
    Stream *t = bs_stream(bs);
    *addr = t->stage; *len = (uint32_t)t->chunk;
    return 1;
}
static int32_t WINAPI bk_unlock(uint32_t *bs, uint32_t filled)
{
    Stream *t = bs_stream(bs);
    EnterCriticalSection(&g_cs);
    if (filled > t->chunk) filled = (uint32_t)t->chunk;
    if (filled > t->cap - t->fill) filled = (uint32_t)(t->cap - t->fill);
    size_t wr = (t->rd + t->fill) % t->cap;
    for (uint32_t i = 0; i < filled; i++) t->ring[(wr + i) % t->cap] = t->stage[i];
    t->fill += filled;
    LeaveCriticalSection(&g_cs);
    return 1;
}
static void WINAPI bk_volume(uint32_t *bs, int32_t v)
{
    Stream *t = bs_stream(bs);
    if (v < 0) v = 0; else if (v > 65536) v = 65536;
    t->gain = v / 32768.0f;
}
static void WINAPI bk_pan(uint32_t *bs, int32_t p)
{
    Stream *t = bs_stream(bs);
    if (p < 0) p = 0; else if (p > 65536) p = 65536;
    t->pan = p / 32768.0f - 1;
}
static int32_t WINAPI bk_pause(uint32_t *bs, int32_t on) { Stream *t = bs_stream(bs); t->paused = on != 0; return t->paused; }
static int32_t WINAPI bk_onoff(uint32_t *bs, int32_t on)
{
    Stream *t = bs_stream(bs);
    EnterCriticalSection(&g_cs);
    if (on == 1 && !t->on) { t->on = 1; }
    else if (on == 0 && t->on) { t->on = 0; t->fill = 0; t->pos = 0; memset(t->hist, 0, sizeof t->hist); }
    bs[10] = t->on;
    LeaveCriticalSection(&g_cs);
    return t->on;
}
static void WINAPI bk_close(uint32_t *bs)
{
    Stream *t = bs_stream(bs);
    EnterCriticalSection(&g_cs);
    free(t->ring); free(t->stage);
    memset(t, 0, sizeof *t);
    LeaveCriticalSection(&g_cs);
    sndlog("movie sound closed");
}
static int32_t WINAPI bk_open(uint32_t *bs, uint32_t rate, int32_t bits, int32_t ch, uint32_t flags, void *bink)
{
    if (!g_active || (bits != 8 && bits != 16) || ch < 1 || ch > 2 || !rate) return 0;
    EnterCriticalSection(&g_cs);
    Stream *t = NULL;
    for (int k = 0; k < MAX_STREAMS; k++) if (!g_st[k].used) { t = &g_st[k]; break; }
    if (t) {
        memset(t, 0, sizeof *t);
        t->rate = rate; t->bits = bits; t->ch = ch; t->bpf = (bits / 8) * ch;
        size_t bps = (size_t)rate * t->bpf;
        t->chunk = ((bps / 16 + 31) & ~(size_t)31) / t->bpf * t->bpf;      /* about 1/16 s, as Bink's waveOut output */
        if (!t->chunk) t->chunk = t->bpf * 64;
        t->cap = t->chunk * 8;                                            /* about half a second queued at most */
        t->ring = malloc(t->cap); t->stage = malloc(t->chunk);
        if (t->ring && t->stage) { t->used = 1; t->on = 1; t->gain = 1; t->bs = bs; }
        else { free(t->ring); free(t->stage); t = NULL; }
    }
    LeaveCriticalSection(&g_cs);
    if (!t) return 0;
    memset(bs, 0, 0xc0);
    void *fn[8] = { (void *)bk_ready, (void *)bk_lock, (void *)bk_unlock, (void *)bk_volume, (void *)bk_pan, (void *)bk_pause, (void *)bk_onoff, (void *)bk_close };
    memcpy(bs, fn, sizeof fn);
    bs[8] = (uint32_t)(bits == 16 ? t->chunk : t->chunk * 2);
    bs[10] = 1; bs[13] = rate; bs[14] = (uint32_t)bits; bs[15] = (uint32_t)ch;
    *(Stream **)((uint8_t *)bs + 0x48) = t;
    sndlog("movie sound: %u Hz %d-bit %d ch, %u-byte chunks", rate, bits, ch, (unsigned)t->chunk);
    return 1;
}
static void *WINAPI bk_sysopen(uintptr_t param) { return (void *)bk_open; }
/* for the renderer's movie player: Bink's sound system when this mixer is active, else NULL */
EXPORT void *SndBinkSoundSystem(void) { return g_active ? (void *)bk_sysopen : NULL; }

/* ---------------------------------------------------------------- activation and plug-in exports */
static void setup(void)
{
    static int done;
    if (done) return;
    done = 1;
    InitializeCriticalSection(&g_cs);
    char v[32];
    if (GetEnvironmentVariableA("D9R_AUDIO_VOICES", v, sizeof v)) { int x = atoi(v); if (x >= 1 && x <= MAX_VOICES) g_maxvoices = x; }
    if (GetEnvironmentVariableA("D9R_AUDIO_RATE", v, sizeof v)) { int x = atoi(v); if (x >= 8000 && x <= 192000) g_rate = x; }
    if (GetEnvironmentVariableA("D9R_AUDIO_DUMP", v, sizeof v) && v[0] == '1') {
        char path[MAX_PATH * 2];
        snprintf(path, sizeof path, "%s\\d3d9-renderer\\sound-dump.f32", g_dir);
        g_dump = fopen(path, "wb");
        sndlog("dumping the mix to %s", path);
    }
}

EXPORT long SPIMActivateMixer(void)
{
    setup();
    if (g_active) return 0;
    if (!bind_engine()) return 1;
    unsigned got = g_rate;
    g_out = snd_out_open(g_dir, &got, mix, g_outdesc, sizeof g_outdesc);
    if (!g_out) { sndlog("no audio output"); return 1; }
    g_rate = got;
    g_active = 1;
    sndlog("active: %s, %u Hz float stereo, up to %u channels", g_outdesc, g_rate, g_maxvoices);
    SPIMCreateChannels(g_maxvoices);
    return 0;
}
EXPORT long SPIMDeactivateMixer(void)
{
    if (!g_active) return 0;
    SPIMDestroyChannels();
    snd_out_close();
    g_out = NULL; g_active = 0;
    if (g_ds) { ((unsigned long (WINAPI *)(void *))(*(void ***)g_ds)[2])(g_ds); g_ds = NULL; }
    sndlog("deactivated (%u MP3 seeks)", g_mp3_seeks);
    return 0;
}

/* the game uses mixer 0: list this one first (the engine lists plug-ins in directory order) */
static void *o_getmixer;
static long __cdecl h_getmixer(unsigned long i, void **out)
{
    unsigned long n = E.GetCount(), mine = n;
    for (unsigned long k = 0; k < n; k++) {
        void *m = NULL;
        if (E.GetMixer(k, &m) == 0 && m) { const char *nm = ustr(E.Mixer_GetName(m)); if (nm && !strcmp(nm, MIXER_NAME)) { mine = k; break; } }
    }
    if (mine == n || i >= n) return E.GetMixer(i, out);
    unsigned long k = i == 0 ? mine : (i <= mine ? i - 1 : i);
    static int logged;
    if (!logged++) sndlog("GetMixer(%lu): %s listed first (engine index %lu of %lu)", i, MIXER_NAME, mine, n);
    return E.GetMixer(k, out);
}
static void hook_getmixer(void)
{
    static int done;
    if (done) return;
    done = 1;
    uint8_t *b = (uint8_t *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR *d = (void *)(b + dd->VirtualAddress); dd->VirtualAddress && d->Name; d++) {
        if (lstrcmpiA((char *)(b + d->Name), "Low-Level Engine.dll")) continue;
        IMAGE_THUNK_DATA *nm = (void *)(b + d->OriginalFirstThunk), *at = (void *)(b + d->FirstThunk);
        for (; nm->u1.AddressOfData; nm++, at++) {
            if (IMAGE_SNAP_BY_ORDINAL(nm->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + nm->u1.AddressOfData))->Name, "?GetMixer@SEMixer@@SAJKAAPAV1@@Z")) continue;
            DWORD old;
            VirtualProtect(&at->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            o_getmixer = (void *)at->u1.Function;
            at->u1.Function = (ULONG_PTR)h_getmixer;
            VirtualProtect(&at->u1.Function, sizeof(void *), old, &old);
            sndlog("EE-AOC.exe's SEMixer::GetMixer import hooked");
            return;
        }
    }
    sndlog("EE-AOC.exe imports no SEMixer::GetMixer; the engine's first mixer will be used");
}

static void open_log(void)
{
    static int done;
    if (done) return;
    done = 1;
    InitializeCriticalSection(&g_logcs);
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s\\d3d9-renderer", g_dir);
    CreateDirectoryA(path, NULL);
    snprintf(path, sizeof path, "%s\\d3d9-renderer\\sound-log.txt", g_dir);
    g_log = fopen(path, "w");
    sndlog("SDL Sound Mixer loaded from %s", g_dir);
}

EXPORT void *PIMGetName(void)
{
    open_log();
    if (!g_name_built && bind_engine()) { E.UString_ctor(g_name, MIXER_NAME); g_name_built = 1; }
    return g_name;
}
EXPORT unsigned long PIMGetType(void) { return 0x20736e64; /* 'snd ' */ }
EXPORT char PIMIsValid(void)
{
    open_log();
    char v[16] = "";
    GetEnvironmentVariableA("D9R_AUDIO", v, sizeof v);
    if (!lstrcmpiA(v, "miles")) { sndlog("D9R_AUDIO=miles: not offered"); return 0; }
    if (!bind_engine()) return 0;
    if (!snd_out_probe(g_dir)) { sndlog("no SDL3.dll or SDL2.dll with audio: not offered, Miles stays"); return 0; }
    hook_getmixer();
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID r)
{
    if (why == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_dir, MAX_PATH);
        char *s = strrchr(g_dir, '\\');
        if (s) *s = 0;
    }
    return TRUE;
}
