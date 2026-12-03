#include "common.h"
#include "compat.h"
#include "timing.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// Fixes for running on NT that dd2d9 makes for every game (heapzero,
// safeterminate, safetimers), here so they don't depend on the wrapper.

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

// ---------------------------------------------------------------------------
// A thread the game terminates isn't killed while it holds the loader's lock
// (safeTerminate, as dd2d9's safeterminate). A thread starts and ends under
// that lock (the DLLs are told of both), and one killed there keeps it for
// ever: no thread of the process can start or end after that, nor a DLL be
// loaded. The game's thread functions end threads that way (TerminateThread
// at 0x55F6F2). NFS III, which does the same with its movie thread, froze on
// more than one core when the thread was caught in the middle of its ending.
// The thread gets a moment to end by itself, and is then terminated with the
// lock held here, so that it can't be the one holding it.
// ---------------------------------------------------------------------------
typedef BOOL (WINAPI *TerminateThread_t)(HANDLE, DWORD);
typedef LONG (NTAPI *LdrLockLoaderLock_t)(ULONG flags, ULONG* disposition, ULONG_PTR* cookie);
typedef LONG (NTAPI *LdrUnlockLoaderLock_t)(ULONG flags, ULONG_PTR cookie);
typedef LONG (NTAPI *NtQueryInformationThread_t)(HANDLE, int infoClass, void* info, ULONG size, ULONG* returned);
static TerminateThread_t o_TerminateThread = nullptr;
static LdrLockLoaderLock_t g_lockLoader = nullptr;
static LdrUnlockLoaderLock_t g_unlockLoader = nullptr;
static NtQueryInformationThread_t g_queryThread = nullptr;
static const DWORD kEndingMs = 20;      // what a thread on its way out gets to finish
static const int kLoaderTries = 50;     // ms the lock is tried for (a thread stuck with it: killed anyway)
static BOOL WINAPI HkTerminateThread(HANDLE thread, DWORD code) {
    static volatile LONG logged = 0;
    if (!InterlockedExchange(&logged, 1)) LogfAsync("safeTerminate: the game terminates a thread - not while it holds the loader's lock\n");
    // The thread terminating itself, or one that can't be told from it, must not
    // take the lock with it; another process's thread has that process's lock,
    // not this one's. Both as Windows does them.
    struct {
        LONG exitStatus;
        void* teb;
        HANDLE process, id;
        ULONG_PTR affinity;
        LONG priority, basePriority;
    } basic = {};                         // THREAD_BASIC_INFORMATION
    if (g_queryThread(thread, 0, &basic, sizeof(basic), nullptr) < 0 || (DWORD)(ULONG_PTR)basic.id == GetCurrentThreadId() ||
        (DWORD)(ULONG_PTR)basic.process != GetCurrentProcessId())
        return o_TerminateThread(thread, code);
    WaitForSingleObject(thread, kEndingMs);   // (ended by itself in that time: the call below finds it ended)
    ULONG_PTR cookie = 0;
    bool locked = false;
    for (int i = 0; i < kLoaderTries && !locked; i++) {
        ULONG got = 0;                    // 1: acquired, 2: not (LDR_LOCK_LOADER_LOCK_FLAG_TRY_ONLY)
        if (g_lockLoader(2, &got, &cookie) < 0) break;
        locked = got == 1;
        if (!locked) Sleep(1);
    }
    BOOL ok = o_TerminateThread(thread, code);
    DWORD err = GetLastError();
    if (locked) g_unlockLoader(0, cookie);
    SetLastError(err);
    return ok;
}
void InstallSafeTerminate() {
    if (!g_cfg.safeTerminate) { Logf("safeTerminate: off\n"); return; }
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (ntdll) {
        g_lockLoader = (LdrLockLoaderLock_t)(void*)GetProcAddress(ntdll, "LdrLockLoaderLock");
        g_unlockLoader = (LdrUnlockLoaderLock_t)(void*)GetProcAddress(ntdll, "LdrUnlockLoaderLock");
        g_queryThread = (NtQueryInformationThread_t)(void*)GetProcAddress(ntdll, "NtQueryInformationThread");
    }
    if (!g_lockLoader || !g_unlockLoader || !g_queryThread) { Logf("safeTerminate: ntdll's loader lock functions not found - off\n"); return; }
    IatHook tt[] = { { 0x5B2180, (void*)&HkTerminateThread, (void**)&o_TerminateThread, "TerminateThread" } };
    if (HookImports(tt, 1, "safeTerminate")) Logf("safeTerminate: on\n");
}

// ---------------------------------------------------------------------------
// The game's timer callback gets back the registers it should have kept
// (safeTimers, as dd2d9's safetimers): EBX, ESI, EDI, EBP and the stack, and
// the direction flag cleared, as Windows up to XP gave them back; Windows 10
// and 11 crash after a callback that doesn't keep them. The game's only
// timeSetEvent callback is its sound library's 128 Hz tick (0x564EB0): called
// from winmm through SafeTimeProc, or, with preciseTicks, from that thread
// (timing.cpp) through CallTimeProc.
// ---------------------------------------------------------------------------
// Calls proc(id, msg, user, dw1, dw2) (stdcall) and puts back what it must have
// kept. The frame is found again through a TLS slot (g_timerTls), EBP being
// among what the callback may have lost; the slot's value before is put back
// after, so that a call made inside the callback leaves the outer one's.
extern "C" { DWORD g_timerTls = TLS_OUT_OF_INDEXES; }
extern "C" void __cdecl SafeCallTimeProc(LPTIMECALLBACK proc, UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2);
asm(".text\n"
    ".globl _SafeCallTimeProc\n"
    "_SafeCallTimeProc:\n"
    "    pushl %ebp\n"
    "    movl %esp, %ebp\n"
    "    pushl %ebx\n"
    "    pushl %esi\n"
    "    pushl %edi\n"
    "    pushl _g_timerTls\n"
    "    call *__imp__TlsGetValue@4\n"
    "    pushl %eax\n"                       // -16(%ebp): the slot's value before, put back after
    "    subl $32, %esp\n"                   // (room for a callback that takes more than its arguments off)
    "    pushl %ebp\n"
    "    pushl _g_timerTls\n"
    "    call *__imp__TlsSetValue@8\n"
    "    testl %eax, %eax\n"
    "    jz 2f\n"
    "    pushl 28(%ebp)\n"
    "    pushl 24(%ebp)\n"
    "    pushl 20(%ebp)\n"
    "    pushl 16(%ebp)\n"
    "    pushl 12(%ebp)\n"
    "    call *8(%ebp)\n"
    "    cld\n"
    "    pushl _g_timerTls\n"
    "    call *__imp__TlsGetValue@4\n"
    "    movl %eax, %ebp\n"
    "1:  pushl -16(%ebp)\n"
    "    pushl _g_timerTls\n"
    "    call *__imp__TlsSetValue@8\n"
    "    leal -12(%ebp), %esp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    popl %ebp\n"
    "    ret\n"
    "2:  pushl 28(%ebp)\n"                   // (no TLS for this thread: the frame found from the
    "    pushl 24(%ebp)\n"                   // stack, which holds for a stdcall callback)
    "    pushl 20(%ebp)\n"
    "    pushl 16(%ebp)\n"
    "    pushl 12(%ebp)\n"
    "    call *8(%ebp)\n"
    "    cld\n"
    "    leal 48(%esp), %ebp\n"
    "    jmp 1b\n");
static bool g_safeTimersOn = false;
void CallTimeProc(LPTIMECALLBACK proc, UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2) {
    if (g_safeTimersOn) SafeCallTimeProc(proc, id, msg, user, dw1, dw2);
    else proc(id, msg, user, dw1, dw2);
}
static const DWORD kTimerCallback = 0x564EB0;
typedef MMRESULT (WINAPI *timeSetEvent_t)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
static timeSetEvent_t o_timeSetEvent = nullptr;
static void CALLBACK SafeTimeProc(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2) {
    SafeCallTimeProc((LPTIMECALLBACK)kTimerCallback, id, msg, user, dw1, dw2);
}
static MMRESULT WINAPI HkTimeSetEvent(UINT delay, UINT res, LPTIMECALLBACK cb, DWORD_PTR user, UINT flags) {
    if ((DWORD)cb == kTimerCallback && !(flags & (TIME_CALLBACK_EVENT_SET | TIME_CALLBACK_EVENT_PULSE)))
        cb = SafeTimeProc;
    return o_timeSetEvent(delay, res, cb, user, flags);
}
void InstallSafeTimers() {
    if (!g_cfg.safeTimers) { Logf("safeTimers: off\n"); return; }
    g_timerTls = TlsAlloc();
    if (g_timerTls == TLS_OUT_OF_INDEXES) { Logf("safeTimers: no TLS slot - off\n"); return; }
    g_safeTimersOn = true;
    if (g_preciseTicksOn) { Logf("safeTimers: on (the precise ticks' thread)\n"); return; }
    IatHook ts[] = { { 0x5B2348, (void*)&HkTimeSetEvent, (void**)&o_timeSetEvent, "timeSetEvent" } };
    if (HookImports(ts, 1, "safeTimers")) Logf("safeTimers: on\n");
}
