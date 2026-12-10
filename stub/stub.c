/*
 * Empire Earth renderer logging stub ("rasterizer plug-in module").
 *
 * The engine loads every *.dll in the game folder and treats one exporting
 * PIMGetName / PIMGetType / PIMIsValid / RPIMGetRasterizer as a renderer.
 * This DLL forwards those four exports to the real DX7 TnL renderer, loaded
 * from rasterizer-stub\DX7HRTnLDisplay.dll, and redirects every vtable slot
 * of its 7 classes through counting thunks (see gen.py / thunks.S).
 *
 * It does not change rendering. It proves the vtable map is right and writes
 * rasterizer-stub\rasterizer_log.txt:
 *   - the first call of each method, in order, with `this`
 *   - every 5 s, per-method call counts and calls per frame (ShowScene)
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "slots.h"
int layout_check(HMODULE real, void (*log)(const char *fmt, ...));

void crash_init(const char *dir);
void crash_on_detach(int process_exit);

#define REAL_SUBDIR  "rasterizer-stub"
#define REAL_DLL     "DX7HRTnLDisplay.dll"
#define LOG_FILE     "rasterizer_log.txt"
#define DUMP_MS      5000

/* used by thunks.S */
volatile LONG stub_counts[STUB_TOTAL_SLOTS];
void *stub_orig[STUB_TOTAL_SLOTS];
extern void *stub_thunks[STUB_TOTAL_SLOTS];

/* real exports, jumped to by the trampolines below */
void *stub_real_PIMGetName, *stub_real_PIMGetType, *stub_real_PIMIsValid, *stub_real_RPIMGetRasterizer;

static HMODULE g_self, g_real;
static FILE *g_log;
static CRITICAL_SECTION g_cs;
static DWORD g_t0;
static LONG g_init_state; /* 0 = not yet, 1 = in progress, 2 = done, 3 = failed */
static int g_showscene_slot = -1;

static void logf_(const char *fmt, ...)
{
    va_list ap;
    if (!g_log) return;
    EnterCriticalSection(&g_cs);
    fprintf(g_log, "[%8lu ms] ", (unsigned long)(GetTickCount() - g_t0));
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    LeaveCriticalSection(&g_cs);
}

static int slot_class(int slot)
{
    for (int c = 0; c < STUB_NUM_CLASSES; c++)
        if (slot >= stub_classes[c].first && slot < stub_classes[c].first + stub_classes[c].count)
            return c;
    return 0;
}

/* called (via stub_first_call_hook) the first time any slot is hit */
void stub_log_first(int slot, void *thisp)
{
    int c = slot_class(slot);
    logf_("first call  %-24s slot %3d  this=%p  %s", stub_classes[c].cls,
          slot - stub_classes[c].first, thisp, stub_slot_names[slot]);
}

static DWORD WINAPI dump_thread(LPVOID unused)
{
    static LONG prev[STUB_TOTAL_SLOTS];
    (void)unused;
    int ticks = 0;
    for (;;) {
        Sleep(DUMP_MS);
        /* dreXmod patches the real TnL renderer at +0xdf0e (FixTnLVertexBuffer):
         * record whether that code differs from the file, to confirm it applied */
        /* verify layouts/ge_layout.h against the live engine (30 s in, then every 2 min) */
        if (ticks + 1 == 6 || (ticks + 1) % 24 == 0)
            layout_check(g_real, logf_);
        if (++ticks == 2 || ticks == 6) {
            const unsigned char *p = (const unsigned char *)g_real + 0xdf0e;
            logf_("dreXmod patch site real+0xdf0e: %02x %02x %02x %02x %02x %02x %02x %02x",
                  p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7]);
        }
        LONG delta[STUB_TOTAL_SLOTS];
        int order[STUB_TOTAL_SLOTS], n = 0;
        for (int i = 0; i < STUB_TOTAL_SLOTS; i++) {
            LONG v = stub_counts[i];
            delta[i] = v - prev[i];
            prev[i] = v;
            if (delta[i]) order[n++] = i;
        }
        if (!n) continue;
        /* sort by delta, descending (n <= 184, insertion sort is fine) */
        for (int i = 1; i < n; i++) {
            int x = order[i], j = i - 1;
            while (j >= 0 && delta[order[j]] < delta[x]) { order[j + 1] = order[j]; j--; }
            order[j + 1] = x;
        }
        LONG frames = g_showscene_slot >= 0 ? delta[g_showscene_slot] : 0;
        EnterCriticalSection(&g_cs);
        fprintf(g_log, "[%8lu ms] ---- last %d s: %ld frames (%.1f fps), %d methods called ----\n",
                (unsigned long)(GetTickCount() - g_t0), DUMP_MS / 1000, (long)frames,
                frames * 1000.0 / DUMP_MS, n);
        for (int i = 0; i < n; i++) {
            int s = order[i], c = slot_class(s);
            fprintf(g_log, "    %9ld  %7.1f/frame  %-24s %3d  %s\n", (long)delta[s],
                    frames ? (double)delta[s] / frames : 0.0, stub_classes[c].cls,
                    s - stub_classes[c].first, stub_slot_names[s]);
        }
        fflush(g_log);
        LeaveCriticalSection(&g_cs);
    }
    return 0;
}

/* EE_STUB_TEST_CRASH=1: crash on purpose after 10 s, to test crash_log.txt */
static DWORD WINAPI test_crash_thread(LPVOID unused)
{
    (void)unused;
    Sleep(10000);
    logf_("EE_STUB_TEST_CRASH: writing to NULL now");
    *(volatile int *)0 = 1;
    return 0;
}

static int patch_vtables(void)
{
    int patched = 0;
    for (int c = 0; c < STUB_NUM_CLASSES; c++) {
        const stub_class *k = &stub_classes[c];
        void **vt = (void **)GetProcAddress(g_real, k->vtsym);
        if (!vt) { logf_("ERROR: %s not exported by real renderer", k->vtsym); continue; }
        DWORD old;
        if (!VirtualProtect(vt, k->count * sizeof(void *), PAGE_READWRITE, &old)) {
            logf_("ERROR: VirtualProtect failed for %s (%lu)", k->cls, GetLastError());
            continue;
        }
        for (int i = 0; i < k->count; i++) {
            stub_orig[k->first + i] = vt[i];
            vt[i] = stub_thunks[k->first + i];
        }
        VirtualProtect(vt, k->count * sizeof(void *), old, &old);
        logf_("hooked %-24s vtable %p, %2d slots", k->cls, (void *)vt, k->count);
        patched++;
    }
    return patched;
}

/* cdecl; returns nonzero when the real renderer is ready */
int stub_ensure_init(void)
{
    LONG st = InterlockedCompareExchange(&g_init_state, 1, 0);
    if (st == 2) return 1;
    if (st == 3) return 0;
    if (st == 1) { while (g_init_state == 1) Sleep(1); return g_init_state == 2; }

    char dir[MAX_PATH], path[2 * MAX_PATH];
    GetModuleFileNameA(g_self, dir, sizeof dir);
    char *slash = strrchr(dir, '\\');
    if (slash) *slash = 0;

    snprintf(path, sizeof path, "%s\\%s", dir, REAL_SUBDIR);
    crash_init(path);
    snprintf(path, sizeof path, "%s\\%s\\%s", dir, REAL_SUBDIR, LOG_FILE);
    g_log = fopen(path, "w");
    logf_("EE renderer logging stub, loaded from %s", dir);

    snprintf(path, sizeof path, "%s\\%s\\%s", dir, REAL_SUBDIR, REAL_DLL);
    g_real = LoadLibraryA(path);
    if (!g_real) {
        logf_("ERROR: could not load %s (error %lu)", path, GetLastError());
        g_init_state = 3;
        return 0;
    }
    /* The engine FreeLibrary()s plug-ins at shutdown, but the real renderer
     * (loaded by us) keeps vtables pointing at our thunks: pin ourselves. */
    HMODULE pinned;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            (LPCSTR)(void *)stub_ensure_init, &pinned))
        logf_("WARNING: could not pin stub module (%lu)", GetLastError());
    stub_real_PIMGetName        = (void *)GetProcAddress(g_real, "PIMGetName");
    stub_real_PIMGetType         = (void *)GetProcAddress(g_real, "PIMGetType");
    stub_real_PIMIsValid         = (void *)GetProcAddress(g_real, "PIMIsValid");
    stub_real_RPIMGetRasterizer  = (void *)GetProcAddress(g_real, "RPIMGetRasterizer");
    if (!stub_real_PIMGetName || !stub_real_PIMGetType || !stub_real_PIMIsValid || !stub_real_RPIMGetRasterizer) {
        logf_("ERROR: real renderer is missing PIM exports");
        g_init_state = 3;
        return 0;
    }
    logf_("real renderer %s at %p", path, (void *)g_real);

    for (int i = 0; i < STUB_TOTAL_SLOTS; i++)
        if (strstr(stub_slot_names[i], "::ShowScene(") && slot_class(i) == 0)
            g_showscene_slot = i;

    int n = patch_vtables();
    logf_("%d/%d vtables hooked, %d slots", n, STUB_NUM_CLASSES, STUB_TOTAL_SLOTS);
    CloseHandle(CreateThread(NULL, 0, dump_thread, NULL, 0, NULL));
    if (GetEnvironmentVariableA("EE_STUB_TEST_CRASH", NULL, 0))
        CloseHandle(CreateThread(NULL, 0, test_crash_thread, NULL, 0, NULL));
    g_init_state = 2;
    return 1;
}

/*
 * The four plug-in exports. They take no arguments; each makes sure the real
 * renderer is loaded, then jumps to the real export so its return value and
 * calling convention pass straight through. If loading failed they return 0,
 * which makes the engine skip this plug-in.
 */
#define TRAMPOLINE(name)                                         \
    __asm__(".globl _" #name "\n"                                \
            "_" #name ":\n"                                      \
            "\tcall _stub_ensure_init\n"                         \
            "\ttestl %eax, %eax\n"                               \
            "\tjz 1f\n"                                          \
            "\tjmp *_stub_real_" #name "\n"                      \
            "1:\n"                                               \
            "\txorl %eax, %eax\n"                                \
            "\tret\n");
TRAMPOLINE(PIMGetName)
TRAMPOLINE(PIMGetType)
TRAMPOLINE(PIMIsValid)
TRAMPOLINE(RPIMGetRasterizer)

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        g_t0 = GetTickCount();
        InitializeCriticalSection(&g_cs);
        DisableThreadLibraryCalls(inst);
    } else if (reason == DLL_PROCESS_DETACH && g_init_state == 2) {
        crash_on_detach(reserved != NULL);
    }
    return TRUE;
}
