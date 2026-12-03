#include "common.h"
#include "threads.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Game threads on one core (from HSFrameFix and HPFrameFix; as SilentPatch's
// SingleProcAffinity for NFS3): the main thread and every thread the game
// creates (its sound library's, the streaming ones: CreateThread at 0x55F478,
// 0x55F650, 0x58E4BF, 0x5A2B13) run on one core; threads of Windows/Wine and of
// this mod keep all cores. Code of the single-core era shares data between its
// threads with no locking that holds up on several cores. Pinning the whole
// process instead would also put DirectSound's mixer on that core.
// ---------------------------------------------------------------------------
typedef HANDLE (WINAPI *CreateThread_t)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
static CreateThread_t o_CreateThread = nullptr;
static volatile DWORD_PTR g_gameCore = 0;
// The game's threads, kept so they can be put back on their core (AffinityWatch).
static CRITICAL_SECTION g_gtLock; static bool g_gtLockInit = false;
static HANDLE g_gameThreads[64]; static int g_gameThreadN = 0;
static void NoteGameThread(HANDLE h) {
    HANDLE d = nullptr;
    if (!g_gtLockInit || !DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
    EnterCriticalSection(&g_gtLock);
    for (int i = 0; i < g_gameThreadN; )          // (threads that have ended make room)
        if (WaitForSingleObject(g_gameThreads[i], 0) == WAIT_OBJECT_0) { CloseHandle(g_gameThreads[i]); g_gameThreads[i] = g_gameThreads[--g_gameThreadN]; }
        else i++;
    if (g_gameThreadN < 64) g_gameThreads[g_gameThreadN++] = d; else CloseHandle(d);
    LeaveCriticalSection(&g_gtLock);
}
static HANDLE WINAPI HkCreateThread(LPSECURITY_ATTRIBUTES sa, SIZE_T stack, LPTHREAD_START_ROUTINE fn, LPVOID arg,
                                    DWORD flags, LPDWORD id) {
    HANDLE h = o_CreateThread(sa, stack, fn, arg, flags | CREATE_SUSPENDED, id);
    if (h) {
        // (Under the lock: AffinityWatch either sees this thread in the list or has finished before it's pinned.)
        EnterCriticalSection(&g_gtLock);
        SetThreadAffinityMask(h, g_gameCore);
        NoteGameThread(h);
        LeaveCriticalSection(&g_gtLock);
        if (!(flags & CREATE_SUSPENDED)) ResumeThread(h);
    }
    return h;
}
// Something else can pin the whole process to one core after this mod has
// loaded: a DirectDraw or Direct3D wrapper's "single core" option does that
// when the game starts its renderer. That puts the system's sound threads and
// this mod's own on the game's core after all, and leaves the game's threads
// with a core of ours that the process no longer has. Looked at once a second
// (the writer thread): if the process has come down to one core, it gets all
// of them back (widenAffinity), the game's threads go to the core the other
// one picked, and this mod's threads get every core again.
void AffinityWatch() {
    if (!g_gameCore || !g_cfg.widenAffinity || !g_gtLockInit) return;
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) || !proc) return;
    if ((proc & (proc - 1)) || !(sys & (sys - 1))) return;        // (not pinned, or there is only one core)
    static int times = 0;
    EnterCriticalSection(&g_gtLock);              // (no game thread is created and pinned half way through this)
    if (!SetProcessAffinityMask(GetCurrentProcess(), sys)) {
        LeaveCriticalSection(&g_gtLock);
        if (times++ < 3) Logf("threads: the process was pinned to one core (mask %lX) after the mod loaded - couldn't be widened\n", (unsigned long)proc);
        return;
    }
    g_gameCore = proc;
    int n = 0;
    for (int i = 0; i < g_gameThreadN; i++) if (SetThreadAffinityMask(g_gameThreads[i], proc)) n++;
    LeaveCriticalSection(&g_gtLock);
    for (int i = 0; i < g_modThreadN; i++) SetThreadAffinityMask(g_modThreads[i], sys);
    if (times++ < 8) Logf("threads: something pinned the whole process to one core (mask %lX) after the mod loaded - "
                          "all cores given back, the game's %d thread(s) kept on that core\n", (unsigned long)proc, n);
}
void InstallGameThreadsOneCore() {
    if (!g_cfg.gameThreadsOneCore) { Logf("threads: all cores\n"); return; }
    DWORD_PTR proc = 0, sys = 0;
    if (!GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys) || !proc) { Logf("threads: affinity unknown - all cores\n"); return; }
    // A process that's already on one core has the system's threads on that core
    // too (under Wine, DirectSound's mixer and the audio driver's threads), which
    // then wait behind the game's thread whenever it's busy, and the sound pops.
    // It gets all the system's cores back, and from here on it's the usual
    // arrangement: the game's own threads on the core it was on, the rest free.
    DWORD_PTR was = proc;
    if (!(proc & (proc - 1))) {
        if (!g_cfg.widenAffinity || !(sys & (sys - 1)) || !SetProcessAffinityMask(GetCurrentProcess(), sys)) {
            Logf("threads: the game already has one core (process mask %lX, system mask %lX)%s\n", (unsigned long)proc, (unsigned long)sys,
                 !g_cfg.widenAffinity ? "" : (sys & (sys - 1)) ? " - couldn't be widened" : " - the system shows only one");
            return;
        }
        Logf("threads: the process was on one core (mask %lX) - given all of them (mask %lX)\n", (unsigned long)proc, (unsigned long)sys);
        proc = sys;
    }
    g_gameCore = (was & (was - 1)) ? proc & (~proc + 1) : was;   // (the core it was pinned to, if it was)
    InitializeCriticalSection(&g_gtLock); g_gtLockInit = true;   // (before the hook: HkCreateThread uses it)
    IatHook ct[] = { { 0x5B217C, (void*)&HkCreateThread, (void**)&o_CreateThread, "CreateThread" } };
    if (!HookImports(ct, 1, "threads")) {
        if (was != proc) SetProcessAffinityMask(GetCurrentProcess(), was);   // (can't pin the game's threads: as it was)
        g_gameCore = 0; return;
    }
    SetThreadAffinityMask(GetCurrentThread(), g_gameCore);      // DllMain runs on the game's main thread
    NoteGameThread(GetCurrentThread());
    int core = 0; while (!((g_gameCore >> core) & 1)) core++;
    Logf("threads: the game's threads on core %d, the rest on all cores\n", core);
}
