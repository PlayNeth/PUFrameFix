// What the other parts use from perf.cpp.
#pragma once
#include "common.h"

// dx7zBigBatches, dx7zSkipSameState: the 3.50 dx7z.dll, once it's loaded.
void PatchDx7zPerf(HMODULE dx7z);
// The device's state calls (the state cache, and profile's counts), once per vtable.
void PerfHookDevice(void** vt);
// The device's state as the cache knows it is forgotten (a new mode, a restore).
void PerfForgetStates();
// profile: the renderer's other exports timed (pageflip is timed by PerfFlip).
FARPROC PerfWrapThrash(const char* name, FARPROC p);

extern bool g_prof;                     // profile is on
extern bool g_profHook;                 // the device's state calls are hooked (profile or the state cache)
static inline unsigned long long Tsc() { return __builtin_ia32_rdtsc(); }
// Around the device's draw calls (renderer.cpp).
void PerfDraw(unsigned long long t0, DWORD verts, int method);   // method: the vtable index
// Around the renderer's page flip, once a frame: the frame's report is made here.
void PerfFlipBegin();
void PerfFlipEnd();
// From interp.cpp's stubs.
extern "C" void __cdecl ProfSimBegin();
extern "C" void __cdecl ProfSimEnd();
extern "C" void __cdecl ProfRenderBegin();
extern "C" void __cdecl ProfRenderEnd();

void InstallPerf();       // noDrawSync, and profile's sampling thread
