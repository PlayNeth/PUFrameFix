// What the other parts use from helpers.cpp.
#pragma once
#include "common.h"

bool Matches(DWORD addr, const BYTE* bytes, size_t n);
void WriteMem(DWORD addr, const void* data, size_t n);
void WriteJmp(DWORD at, void* to);
void WriteCall(DWORD at, void* to);
void PutRel(BYTE* p, DWORD at, BYTE op, DWORD to);   // E8/E9 rel32 into a buffer that goes to `at`

// An import of the exe, by its slot's address.
struct IatHook { DWORD slot; void* hook; void** orig; const char* name; };
DWORD FindImportSlot(const char* name);
DWORD FindImportSlotIn(HMODULE mod, const char* name);

// This mod's own threads: on every core the process has, even when the game's
// threads are pinned to one (gameThreadsOneCore). The handles are kept.
extern HANDLE g_modThreads[4];
extern int g_modThreadN;
HANDLE StartModThread(LPTHREAD_START_ROUTINE fn);
bool HookImports(IatHook* hooks, size_t n, const char* what);

bool GameHasFocus();
bool CheckExe();    // logs which exe it is; false = leave the game alone
