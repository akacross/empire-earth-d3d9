/* Renderer options in the game's own Video Settings screen (Game Settings form 5).
 *
 * The game's UI is data-driven: Low-Level Engine.dll parses db\dbuicontrols.dat into UIControlsTable entries
 * (exported vector UIControlsTable::sUIControlsArray) and builds each form's controls from them. An entry
 * holds the control id (+0x104), form id (+0x108), the rectangle in screen fractions (+0x14 left, +0x18 right,
 * +0x1c top, +0x20 bottom), the label string id (+0x128) and the visible flag (+0x14c, record byte 0x350).
 * See analysis/settings-ui.md. */
#include "d9r.h"
#include <stdio.h>
#include <string.h>

typedef struct { uint8_t *e; } Ent;
#define EI(e, o) (*(int32_t *)((e) + (o)))
#define EF(e, o) (*(float *)((e) + (o)))

static uint8_t **ui_entries(size_t *n)
{
    HMODULE m = GetModuleHandleA("Low-Level Engine.dll");
    uint8_t *v = m ? (uint8_t *)GetProcAddress(m, "?sUIControlsArray@UIControlsTable@@0V?$vector@PAVUIControlsTable@@V?$allocator@PAVUIControlsTable@@@std@@@std@@A") : NULL;
    if (!v) { *n = 0; return NULL; }
    /* VC6 std::vector: {allocator (padded to 4 bytes), first, last, end} */
    uint8_t **first = *(uint8_t ***)(v + 4), **last = *(uint8_t ***)(v + 8);
    *n = first && last >= first ? (size_t)(last - first) : 0;
    return first;
}
static uint8_t *ui_find(uint8_t **a, size_t n, int32_t id)
{
    for (size_t i = 0; i < n; i++) if (a[i] && EI(a[i], 0x104) == id) return a[i];
    return NULL;
}
static void ui_log(const char *what, uint8_t *e)
{
    if (!e) { d9log("ui: %s missing", what); return; }
    d9log("ui: %s id %d form %d rect %.3f %.3f %.3f %.3f str %d visible %d/%d", what, EI(e, 0x104), EI(e, 0x108),
          EF(e, 0x14), EF(e, 0x18), EF(e, 0x1c), EF(e, 0x20), EI(e, 0x128), e[0x14c], e[0x14d]);
}

/* show the game's hidden "Fullscreen Antialiasing" checkbox (control 3287) right of Vertical Sync */
static int g_applied;
int uiopts_apply(void)
{
    size_t n; uint8_t **a = ui_entries(&n);
    if (!a || !n) { d9log("ui: controls table not loaded"); return 0; }
    uint8_t *vs = ui_find(a, n, 3029), *sh = ui_find(a, n, 3030), *aa = ui_find(a, n, 3287);
    d9log("ui: %u control entries", (unsigned)n);
    ui_log("vsync", vs); ui_log("shadows", sh); ui_log("antialias", aa);
    if (!vs || !sh || !aa) return 0;
    EF(aa, 0x14) = EF(sh, 0x14); EF(aa, 0x18) = EF(sh, 0x18);
    EF(aa, 0x1c) = EF(vs, 0x1c); EF(aa, 0x20) = EF(vs, 0x20);
    aa[0x14c] = 1;
    ui_log("antialias now", aa);
    g_applied = 1;
    return 1;
}

/* ---------------------------------------------------------------- settings.ini */
static int g_aa_on = -1, g_aa_samples = 4;
static void ini_path(char *p, size_t n) { snprintf(p, n, "%s\\d3d9-renderer\\settings.ini", g_dir); }
static void ini_load(void)
{
    char p[MAX_PATH + 40]; ini_path(p, sizeof p);
    g_aa_on = GetPrivateProfileIntA("video", "antialiasing", 0, p) != 0;
    g_aa_samples = GetPrivateProfileIntA("video", "antialiasing_samples", 4, p);
    if (g_aa_samples < 2) g_aa_samples = 2;
    if (g_aa_samples > 16) g_aa_samples = 16;
    g_msaa_want = g_aa_on ? g_aa_samples : 0;
    d9log("settings: antialiasing %d (%dx) from %s", g_aa_on, g_aa_samples, p);
}
static void ini_save(void)
{
    char p[MAX_PATH + 40], v[16]; ini_path(p, sizeof p);
    snprintf(v, sizeof v, "%d", g_aa_on);
    WritePrivateProfileStringA("video", "antialiasing", v, p);
    snprintf(v, sizeof v, "%d", g_aa_samples);
    WritePrivateProfileStringA("video", "antialiasing_samples", v, p);
}

/* ---------------------------------------------------------------- the live checkbox
 * EE-AOC.exe keeps its UIManager at 0x93191c; the Game Settings form is id 5. The checkbox is read every
 * frame while the form is up: a change applies at once (the MSAA target is switched between frames) and is
 * saved. Opening the form sets the box from the saved setting. */
#define UIMGR_PTR ((void **)0x93191c)
typedef void *(TC *GetFormByID_t)(void *, unsigned long);
typedef unsigned char (TC *IsFormVisible_t)(void *, void *);
typedef void *(TC *GetControlById_t)(void *, unsigned long);
typedef unsigned char (TC *GetIsChecked_t)(void *);
typedef void (TC *SetChecked_t)(void *, unsigned char);
static struct { GetFormByID_t form; IsFormVisible_t vis; GetControlById_t ctl; GetIsChecked_t get; SetChecked_t set; int ok; } U;

static int bind_ui(void)
{
    if (U.ok) return U.ok > 0;
    HMODULE m = GetModuleHandleA("Low-Level Engine.dll");
    if (!m) return 0;
    U.form = (GetFormByID_t)GetProcAddress(m, "?GetFormByID@UIManager@@QBEPAVUIForm@@K@Z");
    U.vis = (IsFormVisible_t)GetProcAddress(m, "?IsFormVisible@UIManager@@QAE_NPAVUIForm@@@Z");
    U.ctl = (GetControlById_t)GetProcAddress(m, "?GetControlById@UIForm@@QAEPAVUIControl@@K@Z");
    U.get = (GetIsChecked_t)GetProcAddress(m, "?GetIsChecked@UICheckBox@@QBE_NXZ");
    U.set = (SetChecked_t)GetProcAddress(m, "?SetChecked@UICheckBox@@QAEX_N@Z");
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *b = strrchr(exe, '\\'); b = b ? b + 1 : exe;
    U.ok = U.form && U.vis && U.ctl && U.get && U.set && !_stricmp(b, "EE-AOC.exe") ? 1 : -1;
    if (U.ok < 0) d9log("ui: settings checkbox not wired (%s)", b);
    return U.ok > 0;
}

void uiopts_frame(void)
{
    if (g_aa_on < 0) ini_load();
    if (!g_applied) {
        static unsigned tries;
        if (tries++ % 30) return;                 /* the controls table loads after the device */
        if (!uiopts_apply()) return;
    }
    if (!bind_ui()) return;
    void *mgr = *UIMGR_PTR;
    if (!mgr) return;
    void *form = U.form(mgr, 5);
    static int was_up;
    int up = form && U.vis(mgr, form);
    void *box = up ? U.ctl(form, 3287) : NULL;
    if (!box) { was_up = 0; return; }
    if (!was_up) { U.set(box, (unsigned char)g_aa_on); was_up = 1; d9log("ui: settings open, antialiasing box set to %d", g_aa_on); return; }
    int c = U.get(box) != 0;
    if (c != g_aa_on) {
        g_aa_on = c;
        g_msaa_want = c ? g_aa_samples : 0;
        ini_save();
        d9log("ui: antialiasing %s (%dx), saved", c ? "on" : "off", g_aa_samples);
    }
}
