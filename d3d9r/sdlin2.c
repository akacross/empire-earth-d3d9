/* SDL2 input backend for sdlin.c (the fallback when SDL3 isn't there), SDL2.dll loaded at run time. */
#ifdef D9R_HAVE_SDL2
#define SDL_MAIN_HANDLED
#include <SDL2/SDL.h>
#include <stdio.h>
#include "sdlin.h"

void d9log(const char *fmt, ...);

#define FN(n) static __typeof__(n) *p_##n;
FN(SDL_Init) FN(SDL_SetHint) FN(SDL_CreateWindowFrom) FN(SDL_PumpEvents) FN(SDL_PeepEvents)
FN(SDL_SetRelativeMouseMode) FN(SDL_ShowCursor) FN(SDL_GetError) FN(SDL_GetVersion) FN(SDL_SetMainReady)
#undef FN

static HMODULE g_mod;
static SDL_Window *g_win;

static int load(const char *dll)
{
    if (g_mod) return 1;
    HMODULE m = LoadLibraryA(dll);
    if (!m) return 0;
#define GET(n) if (!(p_##n = (__typeof__(p_##n))(void *)GetProcAddress(m, #n))) { d9log("sdl input: %s has no %s", dll, #n); FreeLibrary(m); return 0; }
    GET(SDL_Init) GET(SDL_SetHint) GET(SDL_CreateWindowFrom) GET(SDL_PumpEvents) GET(SDL_PeepEvents)
    GET(SDL_SetRelativeMouseMode) GET(SDL_ShowCursor) GET(SDL_GetError) GET(SDL_GetVersion) GET(SDL_SetMainReady)
#undef GET
    g_mod = m;
    return 1;
}

/* SDL_Init here, from the game loop's first poll (see attach_now in sdlin.c), not when loading: SDL2's video
 * init leaves messages that the game's window procedure would handle with gISMouse still NULL */
static int attach(HWND hwnd)
{
    p_SDL_SetMainReady();
    p_SDL_SetHint(SDL_HINT_WINDOWS_ENABLE_MESSAGELOOP, "0");
    p_SDL_SetHint(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, "1");
    p_SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (p_SDL_Init(SDL_INIT_VIDEO) != 0) { d9log("sdl input: SDL2 SDL_Init failed: %s", p_SDL_GetError()); return 0; }
    g_win = p_SDL_CreateWindowFrom(hwnd);
    if (!g_win) d9log("sdl input: SDL2 can't wrap the window: %s", p_SDL_GetError());
    return g_win != NULL;
}

static void pump(int window_thread)
{
    if (window_thread) p_SDL_PumpEvents();
    SDL_Event ev[64];
    int n;
    while ((n = p_SDL_PeepEvents(ev, 64, SDL_GETEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT)) > 0) {
        for (int i = 0; i < n; i++) {
            SDL_Event *e = &ev[i];
            switch (e->type) {
            case SDL_KEYDOWN: case SDL_KEYUP:
                if (!e->key.repeat) sdlin_ev_key((int)e->key.keysym.scancode, e->type == SDL_KEYDOWN);
                break;
            case SDL_MOUSEMOTION:
                sdlin_ev_motion((float)e->motion.x, (float)e->motion.y, (float)e->motion.xrel, (float)e->motion.yrel);
                break;
            case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: sdlin_ev_button(e->button.button, e->type == SDL_MOUSEBUTTONDOWN); break;
            case SDL_MOUSEWHEEL:
                sdlin_ev_wheel(e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.preciseY : e->wheel.preciseY);
                break;
            case SDL_WINDOWEVENT:
                if (e->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) sdlin_ev_focus(1);
                else if (e->window.event == SDL_WINDOWEVENT_FOCUS_LOST) sdlin_ev_focus(0);
                break;
            default: break;
            }
        }
        if (n < 64) break;
    }
}

static void set_relative(int on) { p_SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE); }
static void show_cursor(int on) { p_SDL_ShowCursor(on ? SDL_ENABLE : SDL_DISABLE); }
static const char *version(void)
{
    static char v[32];
    SDL_version x;
    p_SDL_GetVersion(&x);
    snprintf(v, sizeof v, "%d.%d.%d", x.major, x.minor, x.patch);
    return v;
}

const SdlBackend sdl2_backend = {"SDL2", load, attach, pump, set_relative, show_cursor, version};
#endif
