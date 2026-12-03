#include "common.h"
#include "heap.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Heap memory comes zeroed (heapZero, as dd2d9's heapzero). On Windows 9x,
// where the game was tested, fresh heap memory was often zeroed; since NT the
// heap hands back blocks that other code freed, with their old contents, and
// the game reads some of its memory before writing it. The game's HeapAlloc
// (the exe's import, through which its C library's malloc goes) and the
// renderer DLL's get HEAP_ZERO_MEMORY added. HeapReAlloc is left alone, as in
// dd2d9.
// ---------------------------------------------------------------------------
typedef LPVOID (WINAPI *HeapAlloc_t)(HANDLE, DWORD, SIZE_T);
static HeapAlloc_t o_HeapAlloc = nullptr;
static LPVOID WINAPI HkHeapAlloc(HANDLE heap, DWORD flags, SIZE_T bytes) {
    return o_HeapAlloc(heap, flags | HEAP_ZERO_MEMORY, bytes);
}
void InstallHeapZero() {
    if (!g_cfg.heapZero) { Logf("heap: as Windows gives it\n"); return; }
    IatHook ha[] = { { 0x5B21DC, (void*)&HkHeapAlloc, (void**)&o_HeapAlloc, "HeapAlloc" } };
    if (HookImports(ha, 1, "heap")) Logf("heap: the game's memory comes zeroed\n");
}
void HeapZeroModule(HMODULE mod) {
    if (!o_HeapAlloc || !mod) return;
    DWORD slot = FindImportSlotIn(mod, "HeapAlloc");
    if (!slot || *(void**)slot == (void*)&HkHeapAlloc) return;
    if (*(void**)slot != (void*)o_HeapAlloc) {      // (not kernel32's own, as the exe has it: left alone)
        Logf("heap: the renderer's HeapAlloc isn't the system's - left alone\n");
        return;
    }
    void* hook = (void*)&HkHeapAlloc;
    WriteMem(slot, &hook, 4);
    Logf("heap: the renderer's memory comes zeroed too\n");
}
