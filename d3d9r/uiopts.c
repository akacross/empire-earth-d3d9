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
#include <stdlib.h>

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

/* ---------------------------------------------------------------- our own options
 * Each is a checkbox cloned from the antialiasing entry (UIControlsTable copy constructor), given a new id and a
 * rectangle in the free middle column of the Model/Effect Detail box, and appended to sUIControlsArray (in a
 * buffer of our own; the old one is left to the game). A multi-valued option is a "cycle" box: every click moves
 * to the next value, its label (UICheckBox::SetText) shows the value, and it is ticked when not off. */
typedef struct { int id; const char *name; int *var; int nv; int vals[8]; const char *fmt; const char *key; } Opt;
static Opt OPTS[] = {
    {39001, "Borderless Window", &g_opt_borderless, 2, {0, 1}, NULL, "borderless"},
    {39002, "Anisotropic Filter", &g_opt_af, 5, {0, 2, 4, 8, 16}, "%dx", "anisotropy"},
    {39003, "Frame Cap", &g_opt_cap, 6, {0, 60, 75, 120, 144, 240}, "%d", "frame_cap"},
    {39004, "Gamma", &g_opt_gamma, 7, {100, 110, 120, 130, 140, 80, 90}, "%d.%02d", "gamma"},
};
#define NOPTS (int)(sizeof OPTS / sizeof OPTS[0])
#define ENTRY_ALLOC 0x400                         /* UIControlsTable is smaller than this (fields up to ~0x160) */

/* the label: "Name: value". UICheckBox::SetText crashed on these boxes (the label pointer it reads isn't one
 * here), so labels come from the string table instead: the clones carry fake string ids (= their control ids)
 * and Low-Level Engine.dll's LoadStringA import answers them. The game builds the Video form's controls each
 * time the screen opens, so a label shows the value the option had when the screen was opened. */
static void opt_label(const Opt *o, char *s, size_t n)
{
    int x = *o->var;
    if (!o->fmt) snprintf(s, n, "%s", o->name);
    else if (x == o->vals[0]) snprintf(s, n, "%s: Off", o->name);
    else if (!strcmp(o->key, "gamma")) snprintf(s, n, "%s: %d.%02d", o->name, x / 100, x % 100);
    else { char f[16]; snprintf(f, sizeof f, o->fmt, x); snprintf(s, n, "%s: %s", o->name, f); }
}
static int (WINAPI *g_LoadStringA)(HINSTANCE, UINT, LPSTR, int);
static int WINAPI my_LoadStringA(HINSTANCE h, UINT id, LPSTR buf, int n)
{
    for (int i = 0; i < NOPTS; i++)
        if ((UINT)OPTS[i].id == id && buf && n > 0) {
            char s[64]; opt_label(&OPTS[i], s, sizeof s);
            lstrcpynA(buf, s, n);
            return lstrlenA(buf);
        }
    return g_LoadStringA(h, id, buf, n);
}
static void hook_loadstring(HMODULE m)
{
    uint8_t *b = (uint8_t *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(b + dd.VirtualAddress); d->Name; d++) {
        if (_stricmp((char *)(b + d->Name), "USER32.dll")) continue;
        IMAGE_THUNK_DATA *nm = (IMAGE_THUNK_DATA *)(b + d->OriginalFirstThunk), *ia = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
        for (; nm->u1.AddressOfData; nm++, ia++) {
            if (IMAGE_SNAP_BY_ORDINAL(nm->u1.Ordinal)) continue;
            if (strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(b + nm->u1.AddressOfData))->Name, "LoadStringA")) continue;
            DWORD old;
            VirtualProtect(&ia->u1.Function, sizeof ia->u1.Function, PAGE_READWRITE, &old);
            g_LoadStringA = (void *)ia->u1.Function;
            ia->u1.Function = (ULONG_PTR)my_LoadStringA;
            VirtualProtect(&ia->u1.Function, sizeof ia->u1.Function, old, &old);
            d9log("ui: LoadStringA hooked for the option labels");
            return;
        }
    }
    d9log("ui: LoadStringA import not found; option boxes keep the antialiasing label");
}

typedef void (TC *CopyCtor_t)(void *, const void *);
static void ui_add_clones(uint8_t *aa, uint8_t *vs, uint8_t *sh, uint8_t **a, size_t n)
{
    HMODULE m = GetModuleHandleA("Low-Level Engine.dll");
    CopyCtor_t cc = (CopyCtor_t)GetProcAddress(m, "??0UIControlsTable@@QAE@ABV0@@Z");
    uint8_t *v = (uint8_t *)GetProcAddress(m, "?sUIControlsArray@UIControlsTable@@0V?$vector@PAVUIControlsTable@@V?$allocator@PAVUIControlsTable@@@std@@@std@@A");
    if (!cc || !v || ui_find(a, n, OPTS[0].id)) return;
    /* rows: the checkbox rows of the Vertical Sync column (same left edge, form 5), top to bottom */
    float tops[8], bots[8]; int nr = 0;
    for (size_t i = 0; i < n && nr < 8; i++) {
        uint8_t *e = a[i];
        if (!e || EI(e, 0x108) != 5 || EF(e, 0x14) != EF(vs, 0x14) || EF(e, 0x20) - EF(e, 0x1c) != EF(vs, 0x20) - EF(vs, 0x1c)) continue;
        int k = nr++;
        while (k > 0 && tops[k - 1] > EF(e, 0x1c)) { tops[k] = tops[k - 1]; bots[k] = bots[k - 1]; k--; }
        tops[k] = EF(e, 0x1c); bots[k] = EF(e, 0x20);
    }
    d9log("ui: %d checkbox rows in the Vertical Sync column", nr);
    if (nr < NOPTS) return;
    float left = EF(vs, 0x14) + (EF(sh, 0x14) - EF(vs, 0x14)) * 0.45f, right = EF(sh, 0x14) - 0.004f;
    if (!g_LoadStringA) hook_loadstring(m);
    size_t cap = n + NOPTS;
    uint8_t **buf = calloc(cap, sizeof *buf);
    memcpy(buf, a, n * sizeof *buf);
    for (int i = 0; i < NOPTS; i++) {
        uint8_t *e = calloc(1, ENTRY_ALLOC);
        cc(e, aa);
        EI(e, 0x104) = OPTS[i].id;
        if (g_LoadStringA) EI(e, 0x128) = OPTS[i].id;         /* fake string id, answered by my_LoadStringA */
        EF(e, 0x14) = left; EF(e, 0x18) = right;
        EF(e, 0x1c) = tops[nr - NOPTS + i]; EF(e, 0x20) = bots[nr - NOPTS + i];
        e[0x14c] = 1;
        buf[n + i] = e;
        ui_log(OPTS[i].name, e);
    }
    /* VC6 vector {alloc, first, last, end}: point it at our buffer */
    *(uint8_t ***)(v + 4) = buf; *(uint8_t ***)(v + 8) = buf + cap; *(uint8_t ***)(v + 0xc) = buf + cap;
    d9log("ui: %d option boxes added (%u entries)", NOPTS, (unsigned)cap);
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
    {   /* unfinished: the clones are created (GetControlById finds them) but not drawn, and they come up ticked;
         * kept behind D9R_UIOPTS=1 for whoever continues (see analysis/settings-ui.md) */
        char e[4] = ""; GetEnvironmentVariableA("D9R_UIOPTS", e, sizeof e);
        if (e[0] == '1') ui_add_clones(aa, vs, sh, a, n);
    }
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
    for (int i = 0; i < NOPTS; i++) {
        int x = GetPrivateProfileIntA("video", OPTS[i].key, OPTS[i].vals[0], p), ok = 0;
        for (int j = 0; j < OPTS[i].nv; j++) ok |= OPTS[i].vals[j] == x;
        if (!strcmp(OPTS[i].key, "frame_cap") && x >= 20 && x <= 1000) ok = 1;      /* any cap typed into the ini */
        if (!strcmp(OPTS[i].key, "gamma") && x >= 50 && x <= 250) ok = 1;
        *OPTS[i].var = ok ? x : OPTS[i].vals[0];
        if (*OPTS[i].var != OPTS[i].vals[0]) d9log("settings: %s %d", OPTS[i].key, *OPTS[i].var);
    }
}
static void ini_save(void)
{
    char p[MAX_PATH + 40], v[16]; ini_path(p, sizeof p);
    snprintf(v, sizeof v, "%d", g_aa_on);
    WritePrivateProfileStringA("video", "antialiasing", v, p);
    snprintf(v, sizeof v, "%d", g_aa_samples);
    WritePrivateProfileStringA("video", "antialiasing_samples", v, p);
}
static void ini_save_opt(const Opt *o)
{
    char p[MAX_PATH + 40], v[16]; ini_path(p, sizeof p);
    snprintf(v, sizeof v, "%d", *o->var);
    WritePrivateProfileStringA("video", o->key, v, p);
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
typedef void (TC *SetText_t)(void *, const void *, void *);
typedef void (TC *WStr_t)(void *, const char *);
typedef void (TC *WStrDtor_t)(void *);
static struct { GetFormByID_t form; IsFormVisible_t vis; GetControlById_t ctl; GetIsChecked_t get; SetChecked_t set; SetText_t text; WStr_t ws; WStrDtor_t wsd; int ok; } U;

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
    U.text = (SetText_t)GetProcAddress(m, "?SetText@UICheckBox@@QAEXABVUWideString@@PAVGEFont@@@Z");
    U.ws = (WStr_t)GetProcAddress(m, "??0UWideString@@QAE@PBD@Z");
    U.wsd = (WStrDtor_t)GetProcAddress(m, "??1UWideString@@UAE@XZ");
    char exe[MAX_PATH]; GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *b = strrchr(exe, '\\'); b = b ? b + 1 : exe;
    U.ok = U.form && U.vis && U.ctl && U.get && U.set && !_stricmp(b, "EE-AOC.exe") ? 1 : -1;
    if (U.ok < 0) d9log("ui: settings checkbox not wired (%s)", b);
    return U.ok > 0;
}

/* label and tick for an option box; first: also log what was found */
static void opt_show(void *form, Opt *o, int first)
{
    void *box = U.ctl(form, (unsigned long)o->id);
    if (!box) { if (first) d9log("ui: option box %d not on the form", o->id); return; }
    int x = *o->var;
    U.set(box, (unsigned char)(x != o->vals[0]));
}
static void opt_poll(void *form, Opt *o)
{
    void *box = U.ctl(form, (unsigned long)o->id);
    if (!box) return;
    int c = U.get(box) != 0, want = *o->var != o->vals[0];
    if (c == want) return;
    int j = 0;
    while (j < o->nv && o->vals[j] != *o->var) j++;
    *o->var = o->vals[j < o->nv ? (j + 1) % o->nv : 0];
    ini_save_opt(o);
    opt_show(form, o, 0);
    d9log("ui: %s = %d, saved", o->key, *o->var);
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
    if (!was_up) {
        U.set(box, (unsigned char)g_aa_on); was_up = 1; d9log("ui: settings open (form %p), antialiasing box set to %d", form, g_aa_on);
        for (int i = 0; i < NOPTS; i++) opt_show(form, &OPTS[i], 1);
        return;
    }
    for (int i = 0; i < NOPTS; i++) opt_poll(form, &OPTS[i]);
    int c = U.get(box) != 0;
    if (c != g_aa_on) {
        g_aa_on = c;
        g_msaa_want = c ? g_aa_samples : 0;
        ini_save();
        d9log("ui: antialiasing %s (%dx), saved", c ? "on" : "off", g_aa_samples);
    }
}
