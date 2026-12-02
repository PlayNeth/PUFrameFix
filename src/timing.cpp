#include "common.h"
#include "timing.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Clocks and waiting
// ---------------------------------------------------------------------------
LARGE_INTEGER g_qpf;

HANDLE CreateHiResTimer() {
    typedef HANDLE (WINAPI* CreateTimerEx_t)(LPSECURITY_ATTRIBUTES, LPCSTR, DWORD, DWORD);
    auto createEx = (CreateTimerEx_t)(void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateWaitableTimerExA");
    HANDLE t = createEx ? createEx(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS) : nullptr;
    if (!t) t = CreateWaitableTimerA(nullptr, FALSE, nullptr);
    return t;
}
void WaitUntil(HANDLE timer, LONGLONG deadline) {
    for (;;) {
        LONGLONG rem = deadline - Qpc();
        if (rem <= 0) return;
        double ms = (double)rem * 1000.0 / (double)g_qpf.QuadPart;
        if (ms > 2.0 && timer) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((ms - 1.5) * 10000.0);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(timer, INFINITE); continue;
            }
        }
        if (ms > 1.0) Sleep(0); else YieldProcessor();
    }
}

// ---------------------------------------------------------------------------
// Precise ticks
// ---------------------------------------------------------------------------
// The game's clock is the sound library's timer (set up at 0x565030 for
// 128 Hz): a chain of one-shot timeSetEvent calls, each armed by the callback
// (0x564EB0) for the next tick, rounded to whole milliseconds against
// GetTickCount. The callback wakes the library's thread (0x565270), which runs
// the race's tick (0x4A45D0) once per wake. So ticks come 7 or 8 ms apart and
// the steps every 15 or 16 ms, which the interpolator has to wait out.
// As in HSFrameFix, timeSetEvent and timeKillEvent are hooked in the imports:
// when the game arms its own callback, the mod's thread calls it instead, on
// an exact grid of the game's period ([0x6A5BF8], ms in 16.16) from a
// high-resolution waitable timer. Other timeSetEvent calls go to winmm.
static const DWORD kTimerCallback = 0x564EB0;   // TIMECALLBACK (stdcall, ret 0x14)
static const BYTE  kTimerCallbackBytes[] = { 0xA1, 0xF8, 0x5B, 0x6A, 0x00, 0x8B, 0x0D, 0x00, 0x5C, 0x6A, 0x00, 0x03 };
static const DWORD kTimerPeriod = 0x6A5BF8;
static const DWORD kIatSetEvent = 0x5B2348, kIatKillEvent = 0x5B2344;
typedef MMRESULT (WINAPI* timeSetEvent_t)(UINT, UINT, LPTIMECALLBACK, DWORD_PTR, UINT);
typedef MMRESULT (WINAPI* timeKillEvent_t)(UINT);
static timeSetEvent_t o_timeSetEvent;
static timeKillEvent_t o_timeKillEvent;
static const UINT kFakeTimerId = 0x50554646;
static HANDLE g_tickWake = nullptr;
static volatile LONG g_tickArmed = 0, g_tickFirstDelay = 0;
volatile LONG g_tickFires = 0, g_tickResyncs = 0;

LONGLONG TickPeriodQpc() {
    DWORD fx = *(DWORD*)kTimerPeriod;
    if (fx < 0x10000 || fx > 1000u * 0x10000u) fx = (1000u << 16) / 128;
    return (LONGLONG)((double)fx / 65536.0 * (double)g_qpf.QuadPart / 1000.0 + 0.5);
}
static DWORD WINAPI TickThread(LPVOID) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    HANDLE timer = CreateHiResTimer();
    LONGLONG next = 0;
    auto cb = (void (WINAPI*)(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR))kTimerCallback;
    for (;;) {
        if (!g_tickArmed) { WaitForSingleObject(g_tickWake, INFINITE); next = 0; continue; }
        LONGLONG period = TickPeriodQpc(), now = Qpc();
        if (!next) next = now + (LONGLONG)g_tickFirstDelay * g_qpf.QuadPart / 1000;
        if (now - next > period * 8) { next = now; InterlockedIncrement(&g_tickResyncs); }   // stalled: no burst
        WaitUntil(timer, next);
        if (!InterlockedExchange(&g_tickArmed, 0)) continue;      // killed while waiting
        InterlockedIncrement(&g_tickFires);
        cb(kFakeTimerId, 0, 0, 0, 0);                              // arms the next one through timeSetEvent
        next += period;
    }
}
static MMRESULT WINAPI HkTimeSetEvent(UINT delay, UINT res, LPTIMECALLBACK cb, DWORD_PTR user, UINT flags) {
    if ((DWORD)cb == kTimerCallback) {
        InterlockedExchange(&g_tickFirstDelay, (LONG)delay);
        InterlockedExchange(&g_tickArmed, 1);
        SetEvent(g_tickWake);
        return kFakeTimerId;
    }
    return o_timeSetEvent(delay, res, cb, user, flags);
}
static MMRESULT WINAPI HkTimeKillEvent(UINT id) {
    if (id == kFakeTimerId) { InterlockedExchange(&g_tickArmed, 0); return TIMERR_NOERROR; }
    return o_timeKillEvent(id);
}
void InstallPreciseTicks() {
    if (!g_cfg.preciseTicks) { Logf("precise ticks: off (the game's timer)\n"); return; }
    // (The slots are the exe's winmm imports; ones another hook already holds are used as they are.)
    void* realSet = IsBadReadPtr((void*)kIatSetEvent, 4) ? nullptr : *(void**)kIatSetEvent;
    void* realKill = IsBadReadPtr((void*)kIatKillEvent, 4) ? nullptr : *(void**)kIatKillEvent;
    if (!Matches(kTimerCallback, kTimerCallbackBytes, sizeof kTimerCallbackBytes) || !realSet || !realKill) {
        Logf("precise ticks: NOT installed (the timer or its imports aren't as expected)\n");
        return;
    }
    g_tickWake = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = g_tickWake ? CreateThread(nullptr, 0, TickThread, nullptr, 0, nullptr) : nullptr;
    if (!t) { Logf("precise ticks: NOT installed (no thread)\n"); return; }
    CloseHandle(t);
    o_timeSetEvent = (timeSetEvent_t)realSet;
    o_timeKillEvent = (timeKillEvent_t)realKill;
    void* h = (void*)&HkTimeSetEvent; WriteMem(kIatSetEvent, &h, 4);
    h = (void*)&HkTimeKillEvent;      WriteMem(kIatKillEvent, &h, 4);
    Logf("precise ticks: on (%.4f ms a tick)\n", (double)TickPeriodQpc() * 1000.0 / (double)g_qpf.QuadPart);
}