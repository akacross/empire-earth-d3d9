/* test hook for driving the game from a command file (see ctl_hook in ras.c).
 * The game reads the mouse and keyboard through DirectInput and draws its own cursor, so window
 * messages and SendInput don't reach it when it isn't in front. Instead, the DirectInput device
 * vtable (shared by the game's devices) gets GetDeviceState/GetDeviceData wrappers that add
 * synthetic mouse moves, buttons and key presses. Only installed when D9R_CTL is set. */
#include "d9r.h"

#define DIDEVTYPE_MOUSE_ 2
#define DIDEVTYPE_KEYBOARD_ 3
#define DIMOFS_X_ 0
#define DIMOFS_Y_ 4
#define DIMOFS_BUTTON0_ 12

typedef long (__stdcall *GetState_t)(void *dev, DWORD cb, void *data);
typedef long (__stdcall *GetData_t)(void *dev, DWORD cbobj, void *rgdod, DWORD *inout, DWORD flags);
typedef long (__stdcall *GetCaps_t)(void *dev, void *caps);

static GetState_t o_state;
static GetData_t o_data;
static GetCaps_t o_caps;

/* pending synthetic input */
static volatile LONG p_dx, p_dy;                 /* mouse delta not yet delivered (GetDeviceState) */
static volatile LONG btn[3];                     /* current synthetic button state (0/1) */
static LONG btn_sent_state[3];                   /* what GetDeviceState last reported */
static volatile LONG key_down[256];
static LONG key_sent_data[256];

static struct { void *dev; int type; } g_devs[8];

/* synthetic input pending or held: only then is a "not acquired" error papered over, so the game's own
 * re-acquire after losing focus still works in normal play */
static LONG btn_sent_data[3];
static int injecting(void)
{
    for (int i = 0; i < 3; i++) if (btn[i] || btn_sent_data[i]) return 1;   /* held, or its release not yet delivered */
    return p_dx || p_dy;
}
static volatile LONG cur_x = -1, cur_y = -1;     /* synthetic cursor position, once a move was sent */
static unsigned n_state[4], n_data[4];

static BOOL (WINAPI *o_gcp)(POINT *);
static BOOL WINAPI h_gcp(POINT *p)
{
    static unsigned n;
    if (!n++) d9log("input hook: GetCursorPos called");
    BOOL r = o_gcp(p);
    if (cur_x >= 0 && p) { p->x = cur_x; p->y = cur_y; return TRUE; }
    return r;
}

/* point every module's GetCursorPos import at h_gcp */
static void patch_iat(HMODULE m, const char *dll, const char *fn, void *hook, void **orig)
{
    uint8_t *b = (uint8_t *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dd->VirtualAddress) return;
    void *target = (void *)GetProcAddress(GetModuleHandleA(dll), fn);
    for (IMAGE_IMPORT_DESCRIPTOR *id = (void *)(b + dd->VirtualAddress); id->Name; id++) {
        if (lstrcmpiA((char *)(b + id->Name), dll)) continue;
        for (void **slot = (void **)(b + id->FirstThunk); *slot; slot++) {
            if (*slot != target && *slot != hook) continue;
            if (*slot == hook) continue;
            DWORD old;
            if (VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) {
                if (!*orig) *orig = *slot;
                *slot = hook;
                VirtualProtect(slot, sizeof *slot, old, &old);
                char name[MAX_PATH] = "";
                GetModuleFileNameA(m, name, sizeof name);
                d9log("input hook: %s!%s patched in %s", dll, fn, name);
            }
        }
    }
}

static int dev_type(void *dev)
{
    for (int i = 0; i < 8; i++) if (g_devs[i].dev == dev) return g_devs[i].type;
    DWORD caps[11] = {0};
    caps[0] = 44;                                 /* DIDEVCAPS (DX5+) */
    int t = 0;
    if (o_caps(dev, caps) >= 0) t = caps[2] & 0xff;
    for (int i = 0; i < 8; i++) if (!g_devs[i].dev) {
        g_devs[i].dev = dev; g_devs[i].type = t;
        d9log("input hook: device %p type %d", dev, t);
        break;
    }
    return t;
}

static long __stdcall h_state(void *dev, DWORD cb, void *data)
{
    long hr = o_state(dev, cb, data);
    int t = dev_type(dev);
    if (t >= 0 && t < 4 && (++n_state[t] == 1 || n_state[t] == 1000)) d9log("input hook: GetDeviceState type %d cb %lu hr %08lx (call %u)", t, cb, hr, n_state[t]);
    if (t == DIDEVTYPE_MOUSE_ && (cb == 16 || cb == 20)) {
        if (hr < 0 && injecting()) { memset(data, 0, cb); hr = 0; }  /* not acquired (game not in front): still report ours */
        LONG *m = data; uint8_t *b = (uint8_t *)data + 12;
        /* a little per call, like a real mouse: the game calls this several times a frame and keeps only the last */
        LONG dx = p_dx, dy = p_dy;
        dx = dx > 8 ? 8 : dx < -8 ? -8 : dx;
        dy = dy > 8 ? 8 : dy < -8 ? -8 : dy;
        InterlockedExchangeAdd(&p_dx, -dx); InterlockedExchangeAdd(&p_dy, -dy);
        static int nl;
        if ((dx || dy) && nl++ < 10) d9log("input hook: state %ld,%ld + %ld,%ld", m[0], m[1], dx, dy);
        m[0] += dx; m[1] += dy;
        for (int i = 0; i < 3; i++) { if (btn[i]) b[i] = 0x80; btn_sent_state[i] = btn[i]; }
    } else if (t == DIDEVTYPE_KEYBOARD_ && cb == 256) {
        int any = 0;
        for (int i = 0; i < 256; i++) any |= key_down[i];
        if (hr < 0 && any) { memset(data, 0, cb); hr = 0; }
        uint8_t *k = data;
        for (int i = 0; i < 256; i++) if (key_down[i]) k[i] = 0x80;
    }
    return hr;
}

static long __stdcall h_data(void *dev, DWORD cbobj, void *rgdod, DWORD *inout, DWORD flags)
{
    DWORD room = inout ? *inout : 0;
    long hr = o_data(dev, cbobj, rgdod, inout, flags);
    if (!inout || cbobj < 16) return hr;
    int t = dev_type(dev);
    if (t >= 0 && t < 4 && (++n_data[t] == 1 || n_data[t] == 1000)) d9log("input hook: GetDeviceData type %d cbobj %lu n %lu/%lu flags %lx hr %08lx (call %u)", t, cbobj, *inout, room, flags, hr, n_data[t]);
    if (hr < 0) {
        if (!injecting()) return hr;
        *inout = 0; hr = 0;
    }
    if (!rgdod || (flags & 1 /* DIGDD_PEEK */)) return hr;
    DWORD n = *inout;
    static DWORD seq;                             /* injected events continue the real sequence numbers */
    for (DWORD i = 0; i < n; i++) { DWORD q = ((DWORD *)((uint8_t *)rgdod + i * cbobj))[3]; if ((LONG)(q - seq) > 0) seq = q; }
    #define PUSH(ofs, val) do { if (n < room) { DWORD *e = (DWORD *)((uint8_t *)rgdod + n * cbobj); \
        memset(e, 0, cbobj); e[0] = (ofs); e[1] = (DWORD)(val); e[2] = GetTickCount(); e[3] = ++seq; n++; } } while (0)
    if (t == DIDEVTYPE_MOUSE_) {
        /* pending synthetic movement shows in the buffer too, as with DirectInput: ISMouse::Refresh reads
         * GetDeviceState only when the buffer gave it at least one event (the stand-in in sdlin.c has no
         * real movement to fill it with) */
        if (p_dx && n < room) PUSH(DIMOFS_X_, p_dx > 8 ? 8 : p_dx < -8 ? -8 : p_dx);
        if (p_dy && n < room) PUSH(DIMOFS_Y_, p_dy > 8 ? 8 : p_dy < -8 ? -8 : p_dy);
        for (int i = 0; i < 3; i++)
            if (btn[i] != btn_sent_data[i] && n < room) { btn_sent_data[i] = btn[i]; PUSH(DIMOFS_BUTTON0_ + i, btn[i] ? 0x80 : 0); }
    } else if (t == DIDEVTYPE_KEYBOARD_) {
        for (int i = 0; i < 256; i++)
            if (key_down[i] != key_sent_data[i] && n < room) { key_sent_data[i] = key_down[i]; PUSH(i, key_down[i] ? 0x80 : 0); }
    }
    #undef PUSH
    if (n != *inout) {
        static int nl;
        if (nl++ < 40) for (DWORD i = 0; i < n; i++) {
            DWORD *e = (DWORD *)((uint8_t *)rgdod + i * cbobj);
            d9log("input hook: data type %d [%lu/%lu] ofs %lu val %ld seq %lx", t, i, n, e[0], (LONG)e[1], e[3]);
        }
    }
    *inout = n;
    return hr;
}

int input_hook_install(void)
{
    static int done;
    if (done) return done > 0;
    done = -1;
    void **sdlin_device_vtable(void);
    void **svt = sdlin_device_vtable();
    if (svt) {                                    /* SDL input (sdlin.c): wrap the stand-in device's methods instead */
        o_caps = (GetCaps_t)svt[3]; o_state = (GetState_t)svt[9]; o_data = (GetData_t)svt[10];
        svt[9] = (void *)h_state; svt[10] = (void *)h_data;
        d9log("input hook: SDL input device methods wrapped");
        goto cursor;
    }
    HMODULE m = LoadLibraryA("dinput.dll");
    typedef long (__stdcall *Create_t)(HINSTANCE, DWORD, void **, void *);
    Create_t create = m ? (Create_t)GetProcAddress(m, "DirectInputCreateA") : NULL;
    void *di = NULL, *dev = NULL;
    static const GUID mouse = {0x6F1D2B60, 0xD5A0, 0x11CF, {0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
    if (!create || create(GetModuleHandleA(NULL), 0x0700, &di, NULL) < 0 || !di) { d9log("input hook: no DirectInput"); return 0; }
    typedef long (__stdcall *CreateDev_t)(void *, const GUID *, void **, void *);
    if (((CreateDev_t)(*(void ***)di)[3])(di, &mouse, &dev, NULL) < 0 || !dev) { d9log("input hook: no mouse device"); return 0; }
    void **vt = *(void ***)dev;
    DWORD old;
    if (!VirtualProtect(vt, 16 * sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) { d9log("input hook: vtable not writable"); return 0; }
    o_caps = (GetCaps_t)vt[3];
    o_state = (GetState_t)vt[9];
    o_data = (GetData_t)vt[10];
    vt[9] = (void *)h_state;
    vt[10] = (void *)h_data;
    VirtualProtect(vt, 16 * sizeof(void *), old, &old);
    d9log("input hook: device vtable %p patched", (void *)vt);
cursor:
    {
        HMODULE mods[] = {GetModuleHandleA(NULL), GetModuleHandleA("Low-Level Engine.dll"), GetModuleHandleA("dreXmod.dll")};
        for (int i = 0; i < 3; i++) if (mods[i]) patch_iat(mods[i], "user32.dll", "GetCursorPos", (void *)h_gcp, (void **)&o_gcp);
        if (!o_gcp) o_gcp = GetCursorPos;
    }
    /* our own device and DirectInput object stay alive: releasing could free a vtable the game shares */
    done = 1;
    return 1;
}

void input_move(LONG dx, LONG dy)
{
    InterlockedExchangeAdd(&p_dx, dx); InterlockedExchangeAdd(&p_dy, dy);
}
int input_busy(void) { return p_dx || p_dy; }
void input_set_pos(LONG x, LONG y) { cur_x = x; cur_y = y; }
void input_button(int i, int down) { if (i >= 0 && i < 3) btn[i] = down; }
int sdlin_key_dik(int dik, int down);
void input_key(int dik, int down) { if (sdlin_key_dik(dik, down)) return; if (dik >= 0 && dik < 256) key_down[dik] = down; }
