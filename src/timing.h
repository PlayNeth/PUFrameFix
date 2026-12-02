// What the other parts use from timing.cpp.
#pragma once
#include "common.h"

extern LARGE_INTEGER g_qpf;
static inline LONGLONG Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
HANDLE CreateHiResTimer();
void WaitUntil(HANDLE timer, LONGLONG deadline);   // with the timer when it's 2 ms or more away
LONGLONG TickPeriodQpc();
extern volatile LONG g_tickFires, g_tickResyncs;
extern bool g_preciseTicksOn;     // the game's timer runs on the exact grid
void InstallPreciseTicks();    // preciseTicks
