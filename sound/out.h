/* Audio output for the SDL Sound Mixer: SDL3, then SDL2, loaded at run time from the game's d3d9-renderer
 * folder (the same DLLs the renderer uses for input). */
#pragma once
#include <stddef.h>
typedef void (*MixFn)(float *out, int frames);   /* fill frames of interleaved float stereo */
typedef struct SndOut {
    const char *name;
    int (*load)(const char *dll);
    int (*open)(unsigned *rate, MixFn mix);      /* opens and starts the default device; rate in/out */
    void (*close)(void);
    const char *(*version)(void);
} SndOut;
extern const SndOut snd_sdl3, snd_sdl2;
int snd_out_probe(const char *dir);
const SndOut *snd_out_open(const char *dir, unsigned *rate, MixFn mix, char *desc, size_t n);
void snd_out_close(void);
void sndlog(const char *fmt, ...);
