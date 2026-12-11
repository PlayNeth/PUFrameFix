#include "common.h"
#include "log.h"
#include "config.h"
#include "helpers.h"
#include "threads.h"

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------
FILE* g_log = nullptr;
static CRITICAL_SECTION g_logLock;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    EnterCriticalSection(&g_logLock);
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(g_log, "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fflush(g_log);
    LeaveCriticalSection(&g_logLock);
}

// Log lines from the game's threads during a race go through a queue and are
// written by the writer thread, so the game never waits on the disk.
static CRITICAL_SECTION g_qLock;
static HANDLE g_qEvent = nullptr;
static char g_q[64][512];
static int g_qHead = 0, g_qTail = 0;
// A line cut short by its buffer still ends the line.
static void EndLine(char* b, size_t size) {
    size_t l = strlen(b);
    if (!l || b[l - 1] == '\n') return;
    if (l + 1 < size) { b[l] = '\n'; b[l + 1] = 0; } else b[l - 1] = '\n';
}
void LogfAsync(const char* fmt, ...) {
    if (!g_log) return;
    if (!g_qEvent) {                                  // (no writer thread: written right away)
        char buf[512];
        va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
        EndLine(buf, sizeof buf);
        Logf("%s", buf);
        return;
    }
    char buf[512];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = snprintf(buf, sizeof(buf), "[%02d:%02d:%02d.%03d] ", st.wHour, st.wMinute, st.wSecond,
                     st.wMilliseconds);
    va_list ap; va_start(ap, fmt);
    vsnprintf(buf + n, sizeof(buf) - n, fmt, ap);
    va_end(ap);
    EndLine(buf, sizeof buf);
    EnterCriticalSection(&g_qLock);
    int next = (g_qHead + 1) % 64;
    if (next != g_qTail) { memcpy(g_q[g_qHead], buf, sizeof(buf)); g_qHead = next; }
    LeaveCriticalSection(&g_qLock);
    SetEvent(g_qEvent);
}
static void DrainLogQueue() {
    for (;;) {
        char line[512];
        EnterCriticalSection(&g_qLock);
        bool any = g_qTail != g_qHead;
        if (any) { memcpy(line, g_q[g_qTail], sizeof(line)); g_qTail = (g_qTail + 1) % 64; }
        LeaveCriticalSection(&g_qLock);
        if (!any) break;
        EnterCriticalSection(&g_logLock);
        fputs(line, g_log); fflush(g_log);
        LeaveCriticalSection(&g_logLock);
    }
}

// Writes queued log lines and saves the FOV hotkeys' results and the race
// resolution, off the game's threads.
static DWORD WINAPI WriterThread(LPVOID) {
    for (;;) {
        WaitForSingleObject(g_qEvent, 1000);
        AffinityWatch();
        if (g_log) DrainLogQueue();
        if (g_iniDirty) {
            Sleep(500);                                   // let a burst of key presses settle
            InterlockedExchange(&g_iniDirty, 0);
            ReplaceIniLine("fovOffset", g_cfg.fovOffset);
            ReplaceIniLine("fovOffsetInCar", g_cfg.fovOffsetInCar);
            ReplaceIniLine("fovOffsetBumper", g_cfg.fovOffsetBumper);
            ReplaceIniLine("fovOffsetChase", g_cfg.fovOffsetChase);
            ReplaceIniLine("fovOffsetHeli", g_cfg.fovOffsetHeli);
            ReplaceIniLine("wsRaceWidth", g_cfg.wsRaceWidth);
            ReplaceIniLine("wsRaceHeight", g_cfg.wsRaceHeight);
            ReplaceIniLine("wsRaceDepth", g_cfg.wsRaceDepth);
        }
    }
}
void StartWriterThread() {
    InitializeCriticalSection(&g_qLock);
    HANDLE ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!ev) return;
    g_qEvent = ev;
    if (!StartModThread(WriterThread)) { g_qEvent = nullptr; CloseHandle(ev); }
}

void OpenLog() {
    InitializeCriticalSection(&g_logLock);
    if (!g_cfg.logToFile && !g_cfg.profile) return;
    char path[MAX_PATH];
    snprintf(path, sizeof(path), "%sPUFrameFix.log", g_gameDir);
    g_log = fopen(path, "w");
    Logf("PUFrameFix v" PUFF_VERSION " | interpolate=%d preciseTicks=%d targetFPS=%d interpDelay=%.2f "
         "maxStepDistance=%.1f maxStepAngle=%.0f\n", g_cfg.interpolate, g_cfg.preciseTicks, g_cfg.targetFPS,
         g_cfg.interpDelay, g_cfg.maxStepDistance, g_cfg.maxStepAngle);
}
