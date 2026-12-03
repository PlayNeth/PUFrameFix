// What the other parts use from compat.cpp.
#pragma once
#include "common.h"

void InstallHeapZero();             // heapZero: the exe's HeapAlloc
void HeapZeroModule(HMODULE mod);   // and the renderer DLL's, once it's loaded
void InstallSafeTerminate();        // safeTerminate
void InstallSafeTimers();           // safeTimers (after InstallPreciseTicks)
// Calls a timeSetEvent callback; with safeTimers, the registers, stack and
// direction flag it should have kept are put back after.
void CallTimeProc(LPTIMECALLBACK proc, UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2);
