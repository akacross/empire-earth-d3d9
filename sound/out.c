#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include "out.h"

static const SndOut *g_cur;

/* the backends to try, in order; D9R_AUDIO=sdl3 or sdl2 picks one */
static int list(const SndOut **l)
{
    char want[16] = "";
    GetEnvironmentVariableA("D9R_AUDIO", want, sizeof want);
    int n = 0;
#ifdef SND_HAVE_SDL3
    if (lstrcmpiA(want, "sdl2")) l[n++] = &snd_sdl3;
#endif
#ifdef SND_HAVE_SDL2
    if (lstrcmpiA(want, "sdl3")) l[n++] = &snd_sdl2;
#endif
    return n;
}
static int load(const SndOut *o, const char *dir)
{
    char path[MAX_PATH * 2];
    snprintf(path, sizeof path, "%s\\d3d9-renderer\\%s.dll", dir, o->name);
    return o->load(path);
}
int snd_out_probe(const char *dir)
{
    const SndOut *l[2];
    int n = list(l);
    for (int i = 0; i < n; i++) if (load(l[i], dir)) return 1;
    return 0;
}
const SndOut *snd_out_open(const char *dir, unsigned *rate, MixFn mix, char *desc, size_t dn)
{
    const SndOut *l[2];
    int n = list(l);
    for (int i = 0; i < n; i++) {
        unsigned r = *rate;
        if (load(l[i], dir) && l[i]->open(&r, mix)) {
            *rate = r; g_cur = l[i];
            snprintf(desc, dn, "%s %s", l[i]->name, l[i]->version());
            return l[i];
        }
    }
    return NULL;
}
void snd_out_close(void) { if (g_cur) g_cur->close(); g_cur = NULL; }
