// What the other parts use from log.cpp.
#pragma once
#include "common.h"

extern FILE* g_log;
void Logf(const char* fmt, ...);
void LogfAsync(const char* fmt, ...);   // from the game's threads: written by the writer thread
void OpenLog();
void StartWriterThread();
