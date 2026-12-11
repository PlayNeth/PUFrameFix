// PUFrameFix.asi
// Interpolated frame rate, camera FOV, a portable install and fixes for Need
// for Speed: Porsche Unleashed (PC).
//
// Supported exe: the 3.50 patch's game, unprotected (PE timestamp 0x393C2E8F,
// image base 0x400000). Every patch site is byte-checked first, and the
// imports are found by name. On any other exe the ASI does nothing, unless
// exeCheck=0 (then each site's own check still decides).
//
// How the game keeps time (race loop 0x4152E0):
//  - The sound library's 128 Hz timer (0x565030: a chain of one-shot
//    timeSetEvent calls, callback 0x564EB0) wakes its thread, which runs the
//    race's tick (0x4A45D0): [0x6559EC] counts up at 64 Hz.
//  - The loop runs a simulation step (0x414FF0) for each 64 Hz count, then
//    draws (0x4689C0). With no new count it doesn't draw, so frames are at
//    most 64 a second.
//
// The parts, one file each under src/:
//  - config:      PUFrameFix.ini (kIniText, in sections; a setting an older
//                 file lacks is added at its end with its notes).
//  - log:         PUFrameFix.log, and the writer thread (queued log lines from
//                 the game's threads, the FOV hotkeys' saves).
//  - helpers:     patching, import hooks, the exe check.
//  - portable:    install.txt, fe.txt, the registry key in the ini, the
//                 renderer default (portableInstall, portableRegistry).
//  - threads:     the game's threads on one core (gameThreadsOneCore,
//                 widenAffinity).
//  - compat:      fixes for NT, as dd2d9 makes them: heap memory zeroed
//                 (heapZero), threads not terminated holding the loader's lock
//                 (safeTerminate), the timer callback's registers kept
//                 (safeTimers).
//  - gimme:       the player profile's picture converter (fixDriverPicture).
//  - hardware:    CPU speed and memory sizes, TSC-timed animations
//                 (fixHardwareDetection).
//  - renderer:    the driver and its Direct3D device: 2D vertices half a pixel
//                 up and left (alternatePixelCenter), the menus' mapping.
//  - widescreen:  Hor+ in races, menus at the race's resolution (widescreen,
//                 wsFixFOV, wsMenus...).
//  - fov:         per-camera FOV offsets and hotkeys.
//  - timing:      clocks, waiting, and the precise 128 Hz timer (preciseTicks).
//  - interp:      the interpolated frames (interpolate, targetFPS, interpDelay,
//                 maxStepDistance, maxStepAngle).
//  - unlocks:     every car and track outside Evolution (unlockQuickRace).
//  - crashlog:    with the log on: exceptions, fatal errors, message boxes and
//                 exits.
//
// Built with MinGW-w64, 32-bit, from the repository's folder:
//   i686-w64-mingw32-g++ -std=c++17 -O2 -shared -s -static-libgcc
//     -static-libstdc++ -o PUFrameFix.asi PUFrameFix.cpp src/*.cpp -lwinmm
#include "src/common.h"
#include "src/config.h"
#include "src/log.h"
#include "src/helpers.h"
#include "src/timing.h"
#include "src/portable.h"
#include "src/hardware.h"
#include "src/renderer.h"
#include "src/fov.h"
#include "src/interp.h"
#include "src/crashlog.h"
#include "src/unlocks.h"
#include "src/widescreen.h"
#include "src/threads.h"
#include "src/compat.h"
#include "src/perf.h"

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_iniLock);
        QueryPerformanceFrequency(&g_qpf);
        LoadConfig();
        OpenLog();
        if (!CheckExe()) return TRUE;
        InstallCrashLog();
        InstallGameThreadsOneCore();
        InstallHeapZero();
        InstallSafeTerminate();
        InstallHardwareFix();
        InstallPerf();
        InstallRenderer();
        InstallFov();
        InstallWidescreen();
        InstallPreciseTicks();
        InstallSafeTimers();
        InstallInterpolation();
        InstallPortable();
        InstallUnlocks();
        StartWriterThread();
    }
    return TRUE;
}
