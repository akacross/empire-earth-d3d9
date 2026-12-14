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
typedef struct { int id; const char *name; int *var; int nv; int vals[8]; const char *fmt; const char *key; const char *tip; } Opt;
static Opt OPTS[] = {
    {39001, "Borderless Window", &g_opt_borderless, 2, {0, 1}, NULL, "borderless", "Show the game in a borderless window covering the whole monitor (when it runs in a window)."},
    {39003, "Frame Cap", &g_opt_cap, 6, {0, 60, 75, 120, 144, 240}, "%d", "frame_cap", "Limit the frame rate. Each click picks the next limit."},
    {39002, "Anisotropic Filter", &g_opt_af, 5, {0, 2, 4, 8, 16}, "%dx", "anisotropy", "Sharper textures on surfaces seen at an angle, such as distant terrain. Each click picks the next level."},
    {39006, "Water", &g_opt_water, 4, {0, 1, 2, 3}, "%d", "water", "Water: Classic is the original look; Shader adds moving waves, sun glints and sky reflection; Reflections also mirrors the shore; Source adds true mirrored reflections of ships and buildings, refraction and depth."},
    {39004, "Gamma", &g_opt_gamma, 7, {100, 110, 120, 130, 140, 80, 90}, "%d.%02d", "gamma", "Brighten or darken the picture (only the game, not the desktop). Each click picks the next value."},
    {39005, "Render Scale", &g_opt_scale, 6, {100, 75, 50, 125, 150, 200}, "%d%%", "render_scale", "Draw at this percentage of the resolution, then scale to the screen. 100% matches the original. Lower is faster and higher is sharper. The interface stays put."},
};
#define NOPTS (int)(sizeof OPTS / sizeof OPTS[0])
#define ENTRY_ALLOC 0x400                         /* UIControlsTable is smaller than this (fields up to ~0x160) */

/* the label: "Name: value". The clones carry fake string ids (label = control id, tooltip = id + 100) and
 * Low-Level Engine.dll's LoadStringA import answers them when the form builds its controls (every time the screen
 * opens); after a click UICheckBox::SetText relabels the box. */
static void opt_label(const Opt *o, char *s, size_t n)
{
    int x = *o->var;
    if (!o->fmt) snprintf(s, n, "%s", o->name);
    else if (!strcmp(o->key, "render_scale")) snprintf(s, n, "%s: %d%%", o->name, x);
    else if (x == o->vals[0]) snprintf(s, n, "%s: %s", o->name, strcmp(o->key, "water") ? "Off" : "Classic");
    else if (!strcmp(o->key, "water")) snprintf(s, n, "%s: %s", o->name, x == 1 ? "Shader" : x == 2 ? "Reflections" : "Source");
    else if (!strcmp(o->key, "gamma")) snprintf(s, n, "%s: %d.%02d", o->name, x / 100, x % 100);
    else { char f[16]; snprintf(f, sizeof f, o->fmt, x); snprintf(s, n, "%s: %s", o->name, f); }
}
static int (WINAPI *g_LoadStringA)(HINSTANCE, UINT, LPSTR, int);
static int WINAPI my_LoadStringA(HINSTANCE h, UINT id, LPSTR buf, int n)
{
    for (int i = 0; i < NOPTS; i++)
        if ((UINT)OPTS[i].id + 100 == id && buf && n > 0) { lstrcpynA(buf, OPTS[i].tip, n); return lstrlenA(buf); }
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

static int g_clone_key[8] = {-1};               /* index of each clone in sUIControlsArray */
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
    d9log("ui: %d rows in the Vertical Sync column", nr);
    if (nr != 4) return;
    /* that column's controls with this height: High, Low (radios), Hi-Res Lighting, Vertical Sync. The middle
     * column gets five rows: High, Medium (halfway), Low, Hi-Res Filter (= the Shadows row), Hi-Res Lighting */
    float h = bots[0] - tops[0];
    float rows[6] = {tops[0], (tops[0] + tops[1]) / 2, tops[1], EF(sh, 0x1c), tops[2], (tops[2] + tops[3]) / 2};
    if (NOPTS > 6) return;
    for (int i = 0; i < NOPTS; i++) { tops[i] = rows[i]; bots[i] = rows[i] + h; }
    nr = NOPTS;
    float left = EF(vs, 0x14) + (EF(sh, 0x14) - EF(vs, 0x14)) * 0.45f, right = EF(sh, 0x14) - 0.004f;
    /* the left column's radios and boxes have rectangles reaching into the middle column (their click area): end
     * them where the middle column starts, or they take the clicks meant for the new boxes. Only the Video tab's
     * controls (ids 3011-3032): form 5 also holds the Audio and Interface tabs, whose Network Adapter Options
     * title and Adapter Selection box (3370-3372) sit in the same rows and must keep their width. */
    for (size_t i = 0; i < n; i++) {
        uint8_t *e = a[i];
        if (!e || EI(e, 0x108) != 5 || EI(e, 0x104) < 3011 || EI(e, 0x104) > 3032) continue;
        if (EF(e, 0x14) >= left || EF(e, 0x18) <= left) continue;
        if (EF(e, 0x1c) < tops[0] - 0.01f || EF(e, 0x1c) > EF(vs, 0x1c) + 0.01f) continue;
        d9log("ui: control %d right edge %.3f -> %.3f", EI(e, 0x104), EF(e, 0x18), left - 0.002f);
        EF(e, 0x18) = left - 0.002f;
    }
    if (!g_LoadStringA) hook_loadstring(m);
    /* the tooltip string id: wherever the antialiasing entry holds 8602 (its tooltip) */
    int tip_off = -1;
    for (int o = 0x100; o < 0x200; o += 4) if (o != 0x128 && EI(aa, o) == 8602) { tip_off = o; break; }
    d9log("ui: tooltip id at entry +0x%x", tip_off);
    size_t cap = n + NOPTS;
    uint8_t **buf = calloc(cap, sizeof *buf);
    memcpy(buf, a, n * sizeof *buf);
    for (int i = 0; i < NOPTS; i++) {
        uint8_t *e = calloc(1, ENTRY_ALLOC);
        cc(e, aa);
        EI(e, 0x104) = OPTS[i].id;
        if (g_LoadStringA) {
            EI(e, 0x128) = OPTS[i].id;            /* fake string ids, answered by my_LoadStringA */
            if (tip_off > 0) EI(e, tip_off) = OPTS[i].id + 100;
        }
        EF(e, 0x14) = left; EF(e, 0x18) = right;
        EF(e, 0x1c) = tops[nr - NOPTS + i]; EF(e, 0x20) = bots[nr - NOPTS + i];
        e[0x14c] = 1;
        e[0x14d] = 0;                             /* not ticked when built; opt_show sets the state */
        buf[n + i] = e;
        g_clone_key[i] = (int)(n + i);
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
    {   char e[4] = ""; GetEnvironmentVariableA("D9R_UIOPTS", e, sizeof e);    /* D9R_UIOPTS=0: no option boxes */
        if (e[0] != '0') ui_add_clones(aa, vs, sh, a, n);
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
        if (!strcmp(OPTS[i].key, "render_scale") && x >= 25 && x <= 200) ok = 1;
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

static void hook_button_up(HMODULE m);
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
    if (U.ok > 0) hook_button_up(m);
    if (U.ok < 0) d9log("ui: settings checkbox not wired (%s)", b);
    return U.ok > 0;
}

/* UIForm::GetControlById returns slot[-1] (garbage) for an id that isn't there, so look the control up here:
 * form+0xf8 is the form's control array (form+0x170 slots), a control's id is at +0x80 */
static void *form_ctl(void *form, int id)
{
    uint8_t *f = form;
    int cnt = EI(f, 0x170);
    void **arr = *(void ***)(f + 0xf8);
    for (int i = 0; arr && i < cnt; i++) if (arr[i] && EI((uint8_t *)arr[i], 0x80) == id) return arr[i];
    return NULL;
}
/* How a form gets its controls (Low-Level Engine.dll): UIForm::Open (0x10072834) walks the form's UICDatabase
 * list (form+0x48 vector, 8-byte {index into sUIControlsArray, control}) and for each builds the control
 * (UIControlsTable::CreateControl), stores it, calls UIForm::AddControl(control, entry+0x10c group) and sets its
 * visibility from entry+0x14c. AddControl puts it at form+0xf8[control+0x7c]; the slot index comes from the
 * entry (+0x114). The slot arrays (form+0xf8 and +0xfc) are allocated in UIForm::Init with form+0x170 slots.
 * So for the clones: grow both arrays (with the engine's allocator, 0x100847f0, as Init does), give each clone the
 * next slot, and add them to the form's list with UIForm::AddDatabaseControl. Done once per form object, while
 * the form is closed. */
static void *g_patched_form;
typedef void (TC *AddDb_t)(void *, const void *);
static void form_patch(void *form)
{
    if (form == g_patched_form || g_clone_key[0] < 0) return;
    HMODULE m = GetModuleHandleA("Low-Level Engine.dll");
    AddDb_t adddb = (AddDb_t)GetProcAddress(m, "?AddDatabaseControl@UIForm@@QAEXABUUICDatabase@@@Z");
    void *(*eng_alloc)(size_t) = (void *(*)(size_t))((uint8_t *)m + 0x847f0);
    size_t n; uint8_t **a = ui_entries(&n);
    if (!adddb || !a) return;
    uint8_t *f = form;
    int cnt = EI(f, 0x170);
    void **o8 = *(void ***)(f + 0xf8), **oc = *(void ***)(f + 0xfc);
    void **n8 = eng_alloc((cnt + NOPTS) * 4), **nc = eng_alloc((cnt + NOPTS) * 4);
    if (!n8 || !nc || !o8 || !oc) return;
    memcpy(n8, o8, cnt * 4); memcpy(nc, oc, cnt * 4);
    for (int i = 0; i < NOPTS; i++) { n8[cnt + i] = NULL; nc[cnt + i] = NULL; }
    *(void ***)(f + 0xf8) = n8; *(void ***)(f + 0xfc) = nc; EI(f, 0x170) = cnt + NOPTS;
    for (int i = 0; i < NOPTS; i++) {
        uint8_t *e = a[g_clone_key[i]];
        EI(e, 0x114) = cnt + i;
        uint32_t db[2] = {(uint32_t)g_clone_key[i], 0};
        adddb(form, db);
    }
    g_patched_form = form;
    d9log("ui: Game Settings form %p: %d control slots -> %d, option boxes added to its list", form, cnt, cnt + NOPTS);
}

/* label and tick for an option box; first: also log what was found */
static void opt_show(void *form, Opt *o, int first)
{
    void *box = form_ctl(form, o->id);
    if (!box) { if (first) d9log("ui: option box %d not on the form", o->id); return; }
    int x = *o->var;
    if (!first && U.text && U.ws && U.wsd) {      /* live relabel (at open the label already came from LoadStringA) */
        char s[64]; opt_label(o, s, sizeof s);
        uint8_t w[64] = {0};
        U.ws(w, s); U.text(box, w, NULL); U.wsd(w);
    }
    U.set(box, (unsigned char)(x != o->vals[0]));
}
static void opt_poll(void *form, Opt *o)
{
    void *box = form_ctl(form, o->id);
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

/* GS Cancel Button is control 164, GS Restore Defaults Button is 229 (dbuicontrols.dat, form 5).
   The boxes apply on click, so Cancel restores the values from when the form opened and Reset Defaults
   puts back each option's off value. OK (163) keeps what was clicked. */
#define GS_CANCEL 164
#define GS_RESET  229
static int snap_aa, snap_opt[8], snap_ok;
static void opt_refresh(void *form)
{
    void *box = form_ctl(form, 3287);
    if (box) U.set(box, (unsigned char)g_aa_on);
    for (int i = 0; i < NOPTS; i++) opt_show(form, &OPTS[i], 0);
}
static void opt_save_all(void)
{
    ini_save();
    for (int i = 0; i < NOPTS; i++) ini_save_opt(&OPTS[i]);
}
static void *g_opt_form, *g_cancel_btn, *g_reset_btn;
static void (TC *g_btn_up_orig)(void *);
static void do_cancel(void *form)
{
    if (!snap_ok) return;
    g_aa_on = snap_aa; g_msaa_want = snap_aa ? g_aa_samples : 0;
    for (int i = 0; i < NOPTS && i < 8; i++) *OPTS[i].var = snap_opt[i];
    opt_save_all();
    if (form) opt_refresh(form);
    d9log("ui: Cancel, options restored");
}
static void do_reset(void *form)
{
    g_aa_on = 0; g_msaa_want = 0;
    for (int i = 0; i < NOPTS; i++) *OPTS[i].var = OPTS[i].vals[0];
    opt_save_all();
    if (form) opt_refresh(form);
    d9log("ui: Reset Defaults");
}
/* Cancel closes the form in the same input turn as the click, before the next poll. ButtonUp still runs
   first, on the shared UIButton vtable, so the restore happens before the game's own handler. */
static void TC on_button_up(void *self)
{
    if (self && self == g_cancel_btn) do_cancel(g_opt_form);
    else if (self && self == g_reset_btn) do_reset(g_opt_form);
    if (g_btn_up_orig) g_btn_up_orig(self);
}
static void hook_button_up(HMODULE m)
{
    if (g_btn_up_orig) return;
    void **vt = (void **)GetProcAddress(m, "??_7UIButton@@6B@");
    void *up = GetProcAddress(m, "?ButtonUp@UIButton@@MAEXXZ");
    if (!vt || !up) return;
    for (int i = 0; i < 48; i++) {
        if (vt[i] != up) continue;
        DWORD old;
        if (!VirtualProtect(&vt[i], sizeof vt[i], PAGE_READWRITE, &old)) return;
        g_btn_up_orig = (void (TC *)(void *))vt[i];
        vt[i] = (void *)on_button_up;
        VirtualProtect(&vt[i], sizeof vt[i], old, &old);
        d9log("ui: UIButton::ButtonUp hooked (slot %d)", i);
        return;
    }
    d9log("ui: UIButton::ButtonUp was not in its vtable");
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
    if (form && !up) form_patch(form);
    void *box = up ? form_ctl(form, 3287) : NULL;
    if (!box) { was_up = 0; g_cancel_btn = g_reset_btn = g_opt_form = NULL; return; }
    if (!was_up) {
        U.set(box, (unsigned char)g_aa_on); was_up = 1; d9log("ui: settings open (form %p), antialiasing box set to %d", form, g_aa_on);
        snap_aa = g_aa_on; snap_ok = 1;
        for (int i = 0; i < NOPTS && i < 8; i++) { opt_show(form, &OPTS[i], 1); snap_opt[i] = *OPTS[i].var; }
        g_opt_form = form; g_cancel_btn = form_ctl(form, GS_CANCEL); g_reset_btn = form_ctl(form, GS_RESET);
        d9log("ui: cancel button %p, reset button %p", g_cancel_btn, g_reset_btn);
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
