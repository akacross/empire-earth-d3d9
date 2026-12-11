/* SDL3 input backend for sdlin.c, SDL3.dll loaded at run time. */
#ifdef D9R_HAVE_SDL3
#include <SDL3/SDL.h>
#include <stdio.h>
#include "sdlin.h"

void d9log(const char *fmt, ...);

#define FN(n) static __typeof__(n) *p_##n;
FN(SDL_Init) FN(SDL_SetHint) FN(SDL_CreateProperties) FN(SDL_SetPointerProperty) FN(SDL_DestroyProperties)
FN(SDL_CreateWindowWithProperties) FN(SDL_PumpEvents) FN(SDL_PeepEvents) FN(SDL_SetWindowRelativeMouseMode)
FN(SDL_HideCursor) FN(SDL_ShowCursor) FN(SDL_GetError) FN(SDL_GetVersion)
#undef FN

static HMODULE g_mod;
static SDL_Window *g_win;

static int load(const char *dll)
{
    if (g_mod) return 1;
    HMODULE m = LoadLibraryA(dll);
    if (!m) return 0;
#define GET(n) if (!(p_##n = (__typeof__(p_##n))(void *)GetProcAddress(m, #n))) { d9log("sdl input: %s has no %s", dll, #n); FreeLibrary(m); return 0; }
    GET(SDL_Init) GET(SDL_SetHint) GET(SDL_CreateProperties) GET(SDL_SetPointerProperty) GET(SDL_DestroyProperties)
    GET(SDL_CreateWindowWithProperties) GET(SDL_PumpEvents) GET(SDL_PeepEvents) GET(SDL_SetWindowRelativeMouseMode)
    GET(SDL_HideCursor) GET(SDL_ShowCursor) GET(SDL_GetError) GET(SDL_GetVersion)
#undef GET
    g_mod = m;
    return 1;
}

/* SDL_Init here, from the game loop's first poll (see attach_now in sdlin.c), not when loading */
static int attach(HWND hwnd)
{
    /* the game runs its own message loop; SDL only sees what the game dispatches to its window */
    p_SDL_SetHint(SDL_HINT_WINDOWS_ENABLE_MESSAGELOOP, "0");
    p_SDL_SetHint(SDL_HINT_WINDOWS_CLOSE_ON_ALT_F4, "0");
    p_SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    if (!p_SDL_Init(SDL_INIT_VIDEO)) { d9log("sdl input: SDL3 SDL_Init failed: %s", p_SDL_GetError()); return 0; }
    SDL_PropertiesID p = p_SDL_CreateProperties();
    p_SDL_SetPointerProperty(p, SDL_PROP_WINDOW_CREATE_WIN32_HWND_POINTER, hwnd);
    g_win = p_SDL_CreateWindowWithProperties(p);
    p_SDL_DestroyProperties(p);
    if (!g_win) d9log("sdl input: SDL3 can't wrap the window: %s", p_SDL_GetError());
    return g_win != NULL;
}

static void pump(int window_thread)
{
    if (window_thread) p_SDL_PumpEvents();
    SDL_Event ev[64];
    int n;
    while ((n = p_SDL_PeepEvents(ev, 64, SDL_GETEVENT, SDL_EVENT_FIRST, SDL_EVENT_LAST)) > 0) {
        for (int i = 0; i < n; i++) {
            SDL_Event *e = &ev[i];
            switch (e->type) {
            case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
                if (!e->key.repeat) sdlin_ev_key((int)e->key.scancode, e->key.down);
                break;
            case SDL_EVENT_MOUSE_MOTION: sdlin_ev_motion(e->motion.x, e->motion.y, e->motion.xrel, e->motion.yrel); break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: sdlin_ev_button(e->button.button, e->button.down); break;
            case SDL_EVENT_MOUSE_WHEEL:
                sdlin_ev_wheel(e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e->wheel.y : e->wheel.y);
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED: sdlin_ev_focus(1); break;
            case SDL_EVENT_WINDOW_FOCUS_LOST: sdlin_ev_focus(0); break;
            default: break;
            }
        }
        if (n < 64) break;
    }
}

static void set_relative(int on) { if (g_win) p_SDL_SetWindowRelativeMouseMode(g_win, on != 0); }
static void show_cursor(int on) { if (on) p_SDL_ShowCursor(); else p_SDL_HideCursor(); }
static const char *version(void)
{
    static char v[32];
    int x = p_SDL_GetVersion();
    snprintf(v, sizeof v, "%d.%d.%d", x / 1000000, x / 1000 % 1000, x % 1000);
    return v;
}

const SdlBackend sdl3_backend = {"SDL3", load, attach, pump, set_relative, show_cursor, version};
#endif
