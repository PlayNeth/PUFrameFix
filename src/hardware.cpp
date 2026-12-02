#include "common.h"
#include "hardware.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Hardware detection
// ---------------------------------------------------------------------------
// The game picks its default settings from the CPU's speed and the memory
// size (audio quality at 0x44E580: high from 450 MHz and 64 MB; textures and
// detail from the same values), and both overflow on today's PCs:
//  - The speed (0x555BC0 -> 0x555FA0 with a performance counter) is the TSC
//    count over a fifth of a second times 5, in 32 bits, kept in hertz as a
//    signed int ([0x5CE908], via 0x555A10's rounding). Above 2.147 GHz it's
//    negative, so every "fast enough" check fails. 0x555FA0 is replaced by a
//    64-bit measurement, capped at 2 GHz (kept below what the rounding's
//    signed arithmetic can take).
//  - The memory sizes come from GlobalMemoryStatus (0x53C3B0...), read as
//    signed: each one is capped at 2 GB - 1.
// [0x5CE908] also converts TSC counts to time in one place (0x438DD9...), so
// with the cap those times are off by the real clock / 2 GHz there (they were
// meaningless before).
static const DWORD kCpuMeasure = 0x555FA0;
static const BYTE  kCpuMeasureBytes[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x38, 0x53, 0x56 };
static const unsigned long long kCpuCap = 2000000000ULL;
// The game measures again every time it rechecks the hardware (several
// times a session), so the first result is kept.
static double g_tscScale = 1.0;                  // reported / real clock
static int __cdecl MeasureCpu() {
    static int cached = 0;
    if (cached) return cached;
    LARGE_INTEGER f, a, b;
    if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return cached = (int)kCpuCap;
    HANDLE th = GetCurrentThread();
    DWORD_PTR old = SetThreadAffinityMask(th, 1);   // one core's TSC
    QueryPerformanceCounter(&a);
    unsigned long long t0 = __builtin_ia32_rdtsc();
    Sleep(50);
    QueryPerformanceCounter(&b);
    unsigned long long t1 = __builtin_ia32_rdtsc();
    if (old) SetThreadAffinityMask(th, old);
    double secs = (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart;
    unsigned long long hz = secs > 0 ? (unsigned long long)((double)(t1 - t0) / secs) : kCpuCap;
    unsigned long long reported = hz > kCpuCap ? kCpuCap : hz;
    Logf("hardware: CPU %llu MHz, reported to the game as %llu MHz\n", hz / 1000000, reported / 1000000);
    cached = (int)reported;
    if (hz > 0) g_tscScale = (double)reported / (double)hz;
    return cached;
}

typedef VOID (WINAPI *TGlobalMemoryStatus)(LPMEMORYSTATUS);
static TGlobalMemoryStatus o_GlobalMemoryStatus;
static VOID WINAPI HkGlobalMemoryStatus(LPMEMORYSTATUS ms) {
    o_GlobalMemoryStatus(ms);
    MEMORYSTATUSEX ex{}; ex.dwLength = sizeof ex;
    const SIZE_T cap = 0x7FFFFFFF;
    if (GlobalMemoryStatusEx(&ex)) {
        auto c = [&](DWORDLONG v) { return (SIZE_T)(v > cap ? cap : v); };
        ms->dwTotalPhys = c(ex.ullTotalPhys);         ms->dwAvailPhys = c(ex.ullAvailPhys);
        ms->dwTotalPageFile = c(ex.ullTotalPageFile); ms->dwAvailPageFile = c(ex.ullAvailPageFile);
        ms->dwTotalVirtual = c(ex.ullTotalVirtual);   ms->dwAvailVirtual = c(ex.ullAvailVirtual);
    } else {
        SIZE_T* f[] = { &ms->dwTotalPhys, &ms->dwAvailPhys, &ms->dwTotalPageFile, &ms->dwAvailPageFile, &ms->dwTotalVirtual, &ms->dwAvailVirtual };
        for (SIZE_T* p : f) if (*p > cap) *p = cap;
    }
    static bool logged = false;
    if (!logged) { logged = true; Logf("hardware: memory %lu MB as the game sees it\n", (unsigned long)(ms->dwTotalPhys >> 20)); }
}
// The game also times some animations with the TSC (0x438390, from 0x43E537:
// the driver's gear shift among them): it takes the TSC at the start, a
// duration of seconds * [0x5CE908] ticks, and compares the TSC against it.
// With the clock reported lower than it is, those would play faster by the
// same factor, so where it reads the TSC (six times, each "cmp [0x5DEB24], 0;
// je; rdtsc", 11 bytes) it gets the TSC scaled to the reported clock instead.
extern "C" DWORD __cdecl ScaledTsc() {
    if (g_tscScale == 1.0) MeasureCpu();         // (normally measured long before)
    return (DWORD)(unsigned long long)((double)__builtin_ia32_rdtsc() * g_tscScale);
}
extern "C" void ScaledTscStub();
asm(".text\n"
    ".globl _ScaledTscStub\n"
    "_ScaledTscStub:\n"
    "    pushl %ecx\n"
    "    pushl %edx\n"
    "    call _ScaledTsc\n"
    "    popl %edx\n"
    "    popl %ecx\n"
    "    ret\n");
static void ScaleAnimationTsc() {
    static const DWORD kSites[] = { 0x438B89, 0x438DBB, 0x438F0A, 0x438FA0, 0x439169, 0x4391BD };
    static const BYTE kBytes[] = { 0x83, 0x3D, 0x24, 0xEB, 0x5D, 0x00, 0x00, 0x74, 0x02, 0x0F, 0x31 };
    for (DWORD a : kSites) if (!Matches(a, kBytes, sizeof kBytes)) {
        Logf("hardware: 0x%06lX isn't as expected - animation timing left as it is\n", (unsigned long)a);
        return;
    }
    for (DWORD a : kSites) {
        WriteCall(a, (void*)&ScaledTscStub);
        static const BYTE nops[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        WriteMem(a + 5, nops, sizeof nops);
    }
}
void InstallHardwareFix() {
    if (!g_cfg.fixHardwareDetection) { Logf("hardware: the game's own detection\n"); return; }
    ScaleAnimationTsc();
    if (Matches(kCpuMeasure, kCpuMeasureBytes, sizeof kCpuMeasureBytes)) WriteJmp(kCpuMeasure, (void*)&MeasureCpu);
    else Logf("hardware: 0x%06lX isn't as expected - CPU speed left to the game\n", (unsigned long)kCpuMeasure);
    IatHook mem[] = { { 0x5B2140, (void*)&HkGlobalMemoryStatus, (void**)&o_GlobalMemoryStatus, "GlobalMemoryStatus" } };
    HookImports(mem, 1, "hardware");
}
