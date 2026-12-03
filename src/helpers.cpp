#include "common.h"
#include "helpers.h"
#include "log.h"
#include "config.h"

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

// A module's import slot for a function (the exe's, for FindImportSlot), found
// by its name in the import table (any DLL). 0 if it isn't imported by name.
DWORD FindImportSlot(const char* name) { return FindImportSlotIn(GetModuleHandleA(nullptr), name); }
DWORD FindImportSlotIn(HMODULE mod, const char* name) {
    BYTE* base = (BYTE*)mod;
    if (!base) return 0;
    auto nt = (PIMAGE_NT_HEADERS)(base + ((PIMAGE_DOS_HEADER)base)->e_lfanew);
    DWORD rva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!rva) return 0;
    for (auto imp = (PIMAGE_IMPORT_DESCRIPTOR)(base + rva); imp->Name; ++imp) {
        auto th = (PIMAGE_THUNK_DATA)(base + imp->FirstThunk);
        auto on = (PIMAGE_THUNK_DATA)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; th->u1.Function; ++th, ++on) {
            if (IMAGE_SNAP_BY_ORDINAL(on->u1.Ordinal)) continue;
            auto nm = (PIMAGE_IMPORT_BY_NAME)(base + on->u1.AddressOfData);
            if (!strcmp((const char*)nm->Name, name)) return (DWORD)&th->u1.Function;
        }
    }
    return 0;
}

// Each slot is looked up by the function's name (the address given is the
// 3.50 exe's, logged if it differs). Every one must be found and already hold
// a resolved function, or none is changed.
bool HookImports(IatHook* hooks, size_t n, const char* what) {
    for (size_t i = 0; i < n; i++) {
        DWORD slot = FindImportSlot(hooks[i].name);
        if (!slot || IsBadReadPtr((void*)slot, 4) || !*(void**)slot) {
            Logf("%s: the exe's import of %s wasn't found - left alone\n", what, hooks[i].name);
            return false;
        }
        if (slot != hooks[i].slot) {
            Logf("%s: %s imported at 0x%06lX (0x%06lX in 3.50)\n", what, hooks[i].name,
                 (unsigned long)slot, (unsigned long)hooks[i].slot);
            hooks[i].slot = slot;
        }
    }
    for (size_t i = 0; i < n; i++) {
        *hooks[i].orig = *(void**)hooks[i].slot;
        WriteMem(hooks[i].slot, &hooks[i].hook, 4);
    }
    return true;
}

HANDLE g_modThreads[4]; int g_modThreadN = 0;   // (DllMain only)
HANDLE StartModThread(LPTHREAD_START_ROUTINE fn) {
    HANDLE h = CreateThread(nullptr, 0, fn, nullptr, CREATE_SUSPENDED, nullptr);
    if (!h) return nullptr;
    DWORD_PTR proc = 0, sys = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) && proc) SetThreadAffinityMask(h, proc);
    if (g_modThreadN < 4) g_modThreads[g_modThreadN++] = h;
    ResumeThread(h);
    return h;
}

bool GameHasFocus() {
    HWND w = GetForegroundWindow(); DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}

// The supported exe is the 3.50 patch's game, unprotected: PE timestamp
// 0x393C2E8F, image base 0x400000. With another timestamp the mod is off,
// unless exeCheck=0: then it patches anyway, and each patch site is still
// byte-checked on its own (a site that differs is logged and left alone). Any
// other image base is never patched, since every address would be wrong.
bool CheckExe() {
    BYTE* base = (BYTE*)GetModuleHandleA(nullptr);
    if ((DWORD)base != 0x400000) {
        Logf("exe: image base 0x%08lX, not 0x400000 - nothing done\n", (unsigned long)base);
        return false;
    }
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    DWORD ts = nt->FileHeader.TimeDateStamp;
    if (ts == 0x393C2E8F) { Logf("exe: 3.50, unprotected (timestamp 0x393C2E8F)\n"); return true; }
    if (g_cfg.exeCheck) {
        Logf("exe: timestamp 0x%08lX, not the supported 3.50 (0x393C2E8F) - nothing done (exeCheck=0 patches anyway)\n",
             (unsigned long)ts);
        return false;
    }
    Logf("exe: timestamp 0x%08lX, not the supported 3.50 (0x393C2E8F) - patching anyway (exeCheck=0); "
         "each patch site is still checked\n", (unsigned long)ts);
    return true;
}
