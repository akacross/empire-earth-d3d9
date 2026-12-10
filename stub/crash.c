/*
 * Crash recorder for the renderer stub.
 *
 * Proton runs games with WINEDEBUG=-all, so a crash leaves no trace. This
 * appends to rasterizer-stub\crash_log.txt:
 *   - each launch (start line)
 *   - fatal-looking exceptions (first chance, via a vectored handler): code,
 *     faulting module+offset, registers, the last renderer method entered,
 *     and code addresses found on the stack, as module+offset
 *   - a clean process exit (DLL_PROCESS_DETACH with ExitProcess)
 * A launch with a "start" line but no "exit" line ended by being killed.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "slots.h"

#define CRASH_FILE     "crash_log.txt"
#define MAX_REPORTS    25
#define STACK_DWORDS   256

volatile LONG stub_last_slot = -1;   /* written by every thunk */
static HANDLE g_file = INVALID_HANDLE_VALUE;
static volatile LONG g_reports;
static DWORD g_t0;

static void out(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    if (g_file == INVALID_HANDLE_VALUE) return;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof buf - 1) n = sizeof buf - 1;
    DWORD w;
    WriteFile(g_file, buf, (DWORD)n, &w, NULL);
}

/* "module+0xoffset" for an address, or NULL if it is not inside a module */
static const char *where(void *addr, char *buf, size_t len)
{
    HMODULE mod;
    char path[MAX_PATH];
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &mod))
        return NULL;
    if (!GetModuleFileNameA(mod, path, sizeof path)) return NULL;
    const char *base = strrchr(path, '\\');
    base = base ? base + 1 : path;
    snprintf(buf, len, "%s+0x%lx", base, (unsigned long)((char *)addr - (char *)mod));
    return buf;
}

static int is_code(void *p)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return 0;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

static int is_fatal(DWORD code)
{
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION: case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_STACK_OVERFLOW: case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
    case EXCEPTION_IN_PAGE_ERROR: case EXCEPTION_BREAKPOINT:
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: case EXCEPTION_FLT_INVALID_OPERATION:
    case 0xc0000374: /* heap corruption */
    case 0xc0000409: /* stack buffer overrun / fail fast */
        return 1;
    }
    return 0;
}

static LONG CALLBACK veh(EXCEPTION_POINTERS *ep)
{
    EXCEPTION_RECORD *er = ep->ExceptionRecord;
    CONTEXT *c = ep->ContextRecord;
    char b1[MAX_PATH + 32], b2[MAX_PATH + 32];

    if (!is_fatal(er->ExceptionCode)) return EXCEPTION_CONTINUE_SEARCH;
    const char *loc = where(er->ExceptionAddress, b1, sizeof b1);
    /* kernelbase's IsBad*Ptr probes fault on purpose: not interesting */
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && loc && !_strnicmp(loc, "kernelbase.dll", 14))
        return EXCEPTION_CONTINUE_SEARCH;
    LONG n = InterlockedIncrement(&g_reports);
    if (n > MAX_REPORTS) return EXCEPTION_CONTINUE_SEARCH;

    SYSTEMTIME st;
    GetLocalTime(&st);
    out("\n=== exception #%ld at %02d:%02d:%02d (+%lu s), thread %lu (first chance; a crash if it is the last entry) ===\n",
        (long)n, st.wHour, st.wMinute, st.wSecond, (unsigned long)((GetTickCount() - g_t0) / 1000),
        (unsigned long)GetCurrentThreadId());
    out("code %08lx at %p  %s\n", (unsigned long)er->ExceptionCode, er->ExceptionAddress, loc ? loc : "(no module)");
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        out("access violation: %s address %p\n",
            er->ExceptionInformation[0] == 0 ? "read" : er->ExceptionInformation[0] == 1 ? "write" : "execute",
            (void *)er->ExceptionInformation[1]);
    out("eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx\nesp=%08lx ebp=%08lx eip=%08lx efl=%08lx\n",
        c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Esp, c->Ebp, c->Eip, c->EFlags);
    LONG last = stub_last_slot;
    if (last >= 0 && last < STUB_TOTAL_SLOTS)
        out("last renderer method entered (any thread): %s\n", stub_slot_names[last]);

    out("code addresses on the stack (most recent first):\n");
    DWORD *sp = (DWORD *)c->Esp;
    int shown = 0;
    for (int i = 0; i < STACK_DWORDS && shown < 40; i++) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(sp + i, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            break;
        void *v = (void *)sp[i];
        if (!is_code(v)) continue;
        const char *w = where(v, b2, sizeof b2);
        if (!w) continue;
        out("  [esp+%03x] %p  %s\n", i * 4, v, w);
        shown++;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void crash_init(const char *dir)
{
    char path[2 * MAX_PATH];
    snprintf(path, sizeof path, "%s\\%s", dir, CRASH_FILE);
    g_file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    g_t0 = GetTickCount();
    SYSTEMTIME st;
    GetLocalTime(&st);
    out("\n##### start %04d-%02d-%02d %02d:%02d:%02d pid %lu #####\n", st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, (unsigned long)GetCurrentProcessId());
    AddVectoredExceptionHandler(1, veh);
}

void crash_on_detach(int process_exit)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    out("##### exit %02d:%02d:%02d (+%lu s), %s #####\n", st.wHour, st.wMinute, st.wSecond,
        (unsigned long)((GetTickCount() - g_t0) / 1000),
        process_exit ? "process exiting normally (ExitProcess)" : "stub unloaded (FreeLibrary)");
}
