// What the other parts use from heap.cpp.
#pragma once
#include "common.h"

void InstallHeapZero();             // heapZero: the exe's HeapAlloc
void HeapZeroModule(HMODULE mod);   // and the renderer DLL's, once it's loaded
