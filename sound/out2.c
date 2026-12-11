#ifdef SND_HAVE_SDL2
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <stdio.h>
#include "out.h"

#define FN(n) static __typeof__(n) *p_##n;
FN(SDL_InitSubSystem) FN(SDL_QuitSubSystem) FN(SDL_OpenAudioDevice) FN(SDL_PauseAudioDevice) FN(SDL_CloseAudioDevice)
FN(SDL_GetError) FN(SDL_GetVersion) FN(SDL_SetMainReady) FN(SDL_GetCurrentAudioDriver)
#undef FN
static HMODULE g_mod;
static SDL_AudioDeviceID g_dev;
static MixFn g_mix;

static int load(const char *dll)
{
    if (g_mod) return 1;
    HMODULE m = LoadLibraryA(dll);
    if (!m) return 0;
#define GET(n) if (!(p_##n = (__typeof__(p_##n))(void *)GetProcAddress(m, #n))) { FreeLibrary(m); return 0; }
    GET(SDL_InitSubSystem) GET(SDL_QuitSubSystem) GET(SDL_OpenAudioDevice) GET(SDL_PauseAudioDevice) GET(SDL_CloseAudioDevice)
    GET(SDL_GetError) GET(SDL_GetVersion) GET(SDL_SetMainReady) GET(SDL_GetCurrentAudioDriver)
#undef GET
    g_mod = m;
    return 1;
}
static void SDLCALL cb(void *ud, Uint8 *stream, int len) { g_mix((float *)stream, len / (int)(2 * sizeof(float))); }
static int open_(unsigned *rate, MixFn mix)
{
    p_SDL_SetMainReady();
    if (p_SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) { sndlog("SDL2 audio init failed: %s", p_SDL_GetError()); return 0; }
    g_mix = mix;
    SDL_AudioSpec want = {0}, have;
    want.freq = (int)*rate; want.format = AUDIO_F32SYS; want.channels = 2; want.samples = 1024; want.callback = cb;
    g_dev = p_SDL_OpenAudioDevice(NULL, 0, &want, &have, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
    if (!g_dev) { sndlog("SDL2 can't open the audio device: %s", p_SDL_GetError()); p_SDL_QuitSubSystem(SDL_INIT_AUDIO); return 0; }
    *rate = (unsigned)have.freq;
    sndlog("SDL2 audio driver %s, %d Hz, %d-frame buffer", p_SDL_GetCurrentAudioDriver(), have.freq, have.samples);
    p_SDL_PauseAudioDevice(g_dev, 0);
    return 1;
}
static void close_(void)
{
    if (g_dev) { p_SDL_CloseAudioDevice(g_dev); g_dev = 0; p_SDL_QuitSubSystem(SDL_INIT_AUDIO); }
}
static const char *version(void)
{
    static char v[32];
    SDL_version x;
    p_SDL_GetVersion(&x);
    snprintf(v, sizeof v, "%d.%d.%d", x.major, x.minor, x.patch);
    return v;
}
const SndOut snd_sdl2 = {"SDL2", load, open_, close_, version};
#endif
