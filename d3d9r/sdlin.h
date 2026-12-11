/* SDL input backends (sdlin3.c, sdlin2.c) and the DirectInput stand-in they feed (sdlin.c). */
#pragma once
#include <windows.h>

typedef struct SdlBackend {
    const char *name;
    int  (*load)(const char *dll);           /* LoadLibrary + SDL_Init; 1 on success */
    int  (*attach)(HWND hwnd);               /* wrap the game's window; 1 on success */
    void (*pump)(int window_thread);         /* drain SDL's queue into the sdlin_ev_* sinks */
    void (*set_relative)(int on);            /* raw relative mouse, cursor hidden and confined */
    void (*show_cursor)(int on);
    const char *(*version)(void);
} SdlBackend;

extern const SdlBackend sdl3_backend, sdl2_backend;

/* event sinks, called from pump() */
void sdlin_ev_key(int sdl_scancode, int down);
int sdlin_key_dik(int dik, int down);             /* D9R_CTL key injection */
void sdlin_ev_motion(float x, float y, float dx, float dy);
void sdlin_ev_button(int sdl_button, int down);
void sdlin_ev_wheel(float dy);
void sdlin_ev_focus(int on);

/* called from the renderer */
void sdlin_install(void);                    /* hook DirectInputCreateA in Low-Level Engine.dll */
void sdlin_set_game_size(unsigned w, unsigned h);
void **sdlin_device_vtable(void);            /* the stand-in device vtable, or NULL when not in use */
