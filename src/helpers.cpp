#include "common.h"
#include "helpers.h"
#include "log.h"

// ---------------------------------------------------------------------------
// Patching
// ---------------------------------------------------------------------------
bool Matches(DWORD addr, const BYTE* bytes, size_t n) {
    if (IsBadReadPtr((void*)addr, n)) return false;
    return memcmp((void*)addr, bytes, n) == 0;
}
void WriteMem(DWORD addr, const void* data, size_t n) {
    DWORD old;
    VirtualProtect((void*)addr, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void*)addr, data, n);
    VirtualProtect((void*)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
}
void PutRel(BYTE* p, DWORD at, BYTE op, DWORD to) {
    p[0] = op;
    *(DWORD*)(p + 1) = to - (at + 5);
}
void WriteJmp(DWORD at, void* to) {
    BYTE j[5];
    PutRel(j, at, 0xE9, (DWORD)to);
    WriteMem(at, j, 5);
}
void WriteCall(DWORD at, void* to) {
    BYTE c[5];
    PutRel(c, at, 0xE8, (DWORD)to);
    WriteMem(at, c, 5);
}

// Every slot must already hold a resolved function, or none is changed.
bool HookImports(IatHook* hooks, size_t n, const char* what) {
    for (size_t i = 0; i < n; i++)
        if (IsBadReadPtr((void*)hooks[i].slot, 4) || !*(void**)hooks[i].slot) {
            Logf("%s: import slot 0x%06lX (%s) isn't resolved - left alone\n", what,
                 (unsigned long)hooks[i].slot, hooks[i].name);
            return false;
        }
    for (size_t i = 0; i < n; i++) {
        *hooks[i].orig = *(void**)hooks[i].slot;
        WriteMem(hooks[i].slot, &hooks[i].hook, 4);
    }
    return true;
}

bool GameHasFocus() {
    HWND w = GetForegroundWindow(); DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

// The 3.50 patch's game, unprotected: PE timestamp 0x393C2E8F, image base
// 0x400000, and the install.txt reader where it should be.
bool IsSupportedExe() {
    static const BYTE kInstallLoadBytes[] = { 0x56, 0x57, 0x6A, 0x00, 0x68, 0x08, 0x6F, 0x5D, 0x00, 0xE8 };
    BYTE* base = (BYTE*)GetModuleHandleA(nullptr);
    if ((DWORD)base != 0x400000) return false;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    return nt->FileHeader.TimeDateStamp == 0x393C2E8F && Matches(0x4B6FF0, kInstallLoadBytes, sizeof kInstallLoadBytes);
}
