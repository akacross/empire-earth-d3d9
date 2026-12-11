#ifdef SND_HAVE_SDL3
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include <stdio.h>
#include "out.h"

#define FN(n) static __typeof__(n) *p_##n;
FN(SDL_InitSubSystem) FN(SDL_QuitSubSystem) FN(SDL_OpenAudioDeviceStream) FN(SDL_ResumeAudioStreamDevice)
FN(SDL_DestroyAudioStream) FN(SDL_PutAudioStreamData) FN(SDL_GetError) FN(SDL_GetVersion) FN(SDL_GetAudioDeviceFormat)
FN(SDL_GetAudioStreamDevice) FN(SDL_GetCurrentAudioDriver)
#undef FN
static HMODULE g_mod;
static SDL_AudioStream *g_st;
static MixFn g_mix;

static int load(const char *dll)
{
    if (g_mod) return 1;
    HMODULE m = LoadLibraryA(dll);
    if (!m) return 0;
#define GET(n) if (!(p_##n = (__typeof__(p_##n))(void *)GetProcAddress(m, #n))) { FreeLibrary(m); return 0; }
    GET(SDL_InitSubSystem) GET(SDL_QuitSubSystem) GET(SDL_OpenAudioDeviceStream) GET(SDL_ResumeAudioStreamDevice)
    GET(SDL_DestroyAudioStream) GET(SDL_PutAudioStreamData) GET(SDL_GetError) GET(SDL_GetVersion) GET(SDL_GetAudioDeviceFormat)
    GET(SDL_GetAudioStreamDevice) GET(SDL_GetCurrentAudioDriver)
#undef GET
    g_mod = m;
    return 1;
}
static void SDLCALL cb(void *ud, SDL_AudioStream *s, int additional, int total)
{
    static float buf[2 * 1024];
    int frames = additional / (int)(2 * sizeof(float));
    while (frames > 0) {
        int n = frames > 1024 ? 1024 : frames;
        g_mix(buf, n);
        p_SDL_PutAudioStreamData(s, buf, n * 2 * (int)sizeof(float));
        frames -= n;
    }
}
static int open_(unsigned *rate, MixFn mix)
{
    if (!p_SDL_InitSubSystem(SDL_INIT_AUDIO)) { sndlog("SDL3 audio init failed: %s", p_SDL_GetError()); return 0; }
    g_mix = mix;
    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, (int)*rate };
    g_st = p_SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, cb, NULL);
    if (!g_st) { sndlog("SDL3 can't open the audio device: %s", p_SDL_GetError()); p_SDL_QuitSubSystem(SDL_INIT_AUDIO); return 0; }
    SDL_AudioSpec dev; int frames = 0;
    if (p_SDL_GetAudioDeviceFormat(p_SDL_GetAudioStreamDevice(g_st), &dev, &frames))
        sndlog("SDL3 audio driver %s, device %d Hz %d ch, %d-frame buffer (mixing at %u Hz)", p_SDL_GetCurrentAudioDriver(), dev.freq, dev.channels, frames, *rate);
    p_SDL_ResumeAudioStreamDevice(g_st);
    return 1;
}
static void close_(void)
{
    if (g_st) { p_SDL_DestroyAudioStream(g_st); g_st = NULL; p_SDL_QuitSubSystem(SDL_INIT_AUDIO); }
}
static const char *version(void)
{
    static char v[32];
    int x = p_SDL_GetVersion();
    snprintf(v, sizeof v, "%d.%d.%d", x / 1000000, x / 1000 % 1000, x % 1000);
    return v;
}
const SndOut snd_sdl3 = {"SDL3", load, open_, close_, version};
#endif
