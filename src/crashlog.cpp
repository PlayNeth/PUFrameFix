#include "common.h"
#include "crashlog.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Crash log
// ---------------------------------------------------------------------------
// The first exceptions the game raises are logged with where they
// happened (first chance, so ones the game handles itself show up too): the
// module and offset of the address, the registers, and the top of the stack,
// with the values that point into a module named (return addresses, mostly).
// Each part is one line of the log.
static int ModuleOf(DWORD addr, char* out, int size) {   // "name+0xoffset", or nothing
    HMODULE m = nullptr;
    out[0] = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)addr, &m) || !m)
        return 0;
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(m, path, sizeof path);
    if (!n || n >= sizeof path) return 0;
    const char* name = strrchr(path, '\\');
    name = name ? name + 1 : path;
    return snprintf(out, size, "%s+0x%lX", name, (unsigned long)(addr - (DWORD)m));
}
static LONG CALLBACK LogException(EXCEPTION_POINTERS* ep) {
    static volatile LONG count = 0;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == 0x406D1388 || code == DBG_PRINTEXCEPTION_C) return EXCEPTION_CONTINUE_SEARCH;   // thread names, debug output
    if (InterlockedIncrement(&count) > 8) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = ep->ContextRecord;
    char line[1024], mod[MAX_PATH + 16];
    int n = snprintf(line, sizeof line, "exception %08lX at 0x%08lX", (unsigned long)code, (unsigned long)c->Eip);
    if (ModuleOf(c->Eip, mod, sizeof mod) > 0) n += snprintf(line + n, sizeof line - n, " (%s)", mod);
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        n += snprintf(line + n, sizeof line - n, ", %s 0x%08lX", ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                      (unsigned long)ep->ExceptionRecord->ExceptionInformation[1]);
    Logf("%s\n", line);
    Logf("  eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX\n",
         c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    if (!IsBadReadPtr((void*)c->Esp, 32 * 4)) {
        const DWORD* st = (const DWORD*)c->Esp;
        n = snprintf(line, sizeof line, "  stack:");
        for (int i = 0; i < 16 && n < (int)sizeof line; i++) n += snprintf(line + n, sizeof line - n, " %08lX", (unsigned long)st[i]);
        Logf("%s\n", line);
        for (int i = 0; i < 32; i++)               // (what in the top of the stack points into a module)
            if (ModuleOf(st[i], mod, sizeof mod) > 0) Logf("  stack+0x%02X: %08lX %s\n", i * 4, (unsigned long)st[i], mod);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// The game's fatal-error handler ([0x5DEBF0], set to 0x59FBC0 at 0x4A5424;
// [0x5DEB74]/[0x5DEB78] hold the source file and line), its debug output,
// message boxes and exits are logged too.
typedef void (__cdecl *TFatal)(const char*, ...);
static const TFatal o_Fatal = (TFatal)0x59FBC0;
static void __cdecl HkFatal(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt ? fmt : "", ap); va_end(ap);
    const char* file = *(const char**)0x5DEB74;
    Logf("FATAL ERROR: %s [%s, line %d]\n", buf, file && !IsBadStringPtrA(file, 260) ? file : "?", *(int*)0x5DEB78);
    o_Fatal("%s", buf);
}
typedef VOID (WINAPI *TExitProcess)(UINT);
typedef BOOL (WINAPI *TTerminateProcess)(HANDLE, UINT);
typedef VOID (WINAPI *TOutputDebugStringA)(LPCSTR);
typedef int  (WINAPI *TMessageBoxA)(HWND, LPCSTR, LPCSTR, UINT);
static TExitProcess o_ExitProcess; static TTerminateProcess o_TerminateProcess;
static TOutputDebugStringA o_OutputDebugStringA; static TMessageBoxA o_MessageBoxA;
static VOID WINAPI HkExitProcess(UINT code) {
    Logf("ExitProcess(%u) called from 0x%08lX\n", code, (unsigned long)__builtin_return_address(0));
    o_ExitProcess(code);
}
static BOOL WINAPI HkTerminateProcess(HANDLE h, UINT code) {
    Logf("TerminateProcess(%u) called from 0x%08lX\n", code, (unsigned long)__builtin_return_address(0));
    return o_TerminateProcess(h, code);
}
static VOID WINAPI HkOutputDebugStringA(LPCSTR s) {
    static volatile LONG n = 0;
    if (s && InterlockedIncrement(&n) <= 500) Logf("debug: %s%s", s, s[0] && s[strlen(s) - 1] == '\n' ? "" : "\n");
    o_OutputDebugStringA(s);
}
static int WINAPI HkMessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type) {
    Logf("message box from 0x%08lX: [%s] %s\n", (unsigned long)__builtin_return_address(0), cap ? cap : "", text ? text : "");
    return o_MessageBoxA(w, text, cap, type);
}
static IatHook g_diagHooks[] = {
    { 0x5B21A8, (void*)&HkExitProcess,        (void**)&o_ExitProcess,        "ExitProcess" },
    { 0x5B216C, (void*)&HkTerminateProcess,   (void**)&o_TerminateProcess,   "TerminateProcess" },
    { 0x5B2208, (void*)&HkOutputDebugStringA, (void**)&o_OutputDebugStringA, "OutputDebugStringA" },
    { 0x5B2270, (void*)&HkMessageBoxA,        (void**)&o_MessageBoxA,        "MessageBoxA" },
};
// With the log on only.
void InstallCrashLog() {
    if (!g_log) return;
    AddVectoredExceptionHandler(1, LogException);
    for (auto& h : g_diagHooks) HookImports(&h, 1, "diagnostics");
    static const BYTE kSetFatal[] = { 0xC7, 0x05, 0xF0, 0xEB, 0x5D, 0x00, 0xC0, 0xFB, 0x59, 0x00 };
    if (Matches(0x4A5424, kSetFatal, sizeof kSetFatal)) {
        DWORD f = (DWORD)&HkFatal;
        WriteMem(0x4A5424 + 6, &f, 4);
    }
}
