// What the other parts use from config.cpp.
#pragma once
#include "common.h"

struct Config {
    // [Frame rate]
    int   interpolate      = 1;
    int   preciseTicks     = 1;
    int   targetFPS        = 0;     // 0 = no limiter (use vsync)
    float interpDelay      = 1.0f;  // how far behind the newest step frames are shown (steps)
    float maxStepDistance  = 10.0f; // metres per step; larger jumps are not blended
    float maxStepAngle     = 90.0f; // degrees per step
    // [Widescreen]
    int   widescreen       = 1;     // master switch for the ws... settings
    int   wsFixFOV         = 1;     // Hor+: races keep the 4:3 view's height and show more at the sides
    int   wsMenus          = 1;     // menus at the race's resolution: 1 = 4:3 in the middle, 2 = stretched, 0 = 640x480
    int   wsMenuResolution = 1;     // 1 = the race's resolution, 2 = the desktop's
    int   wsMenuFilter     = 1;     // enlarged menus filtered (bilinear)
    int   wsUnlockResolutions = 1;  // every size from 640x480 up in the options, 32-bit first
    int   wsRaceWidth      = 0;     // the race resolution last used (kept by the mod)
    int   wsRaceHeight     = 0;
    int   wsRaceDepth      = 0;
    // [Camera]: degrees added to the game's FOV
    int   fovOffset        = 0;
    int   fovOffsetInCar   = 0;     // camera type 0
    int   fovOffsetBumper  = 0;     // type 1
    int   fovOffsetChase   = 0;     // types 2 to 4
    int   fovOffsetHeli    = 0;     // types 5 to 7
    int   fovHotkeys       = 1;
    int   fovKeyUp         = 0x77;  // F8
    int   fovKeyDown       = 0x76;  // F7
    int   fovKeyReset      = 0x75;  // F6
    int   fovStep          = 1;
    // [Graphics]
    int   alternatePixelCenter = 1; // Direct3D: every pre-transformed vertex half a pixel up and left
    int   dx7zBigBatches   = 1;     // dx7z.dll's batches use all of their room (4x the vertices)
    int   dx7zSkipSameState = 1;    // a state Direct3D already has isn't set again (nor the batch drawn for it)
    int   noDrawSync       = 1;     // races don't wait for the card to finish each frame (the game's DRAWSYNC)
    // [Fixes]
    int   fixHardwareDetection = 1; // CPU speed and memory sizes the game can count, TSC animations at their speed
    int   fixDriverPicture = 1;     // gimme.dll's picture copies at their full size (the player profile crash)
    int   heapZero         = 1;     // the game's heap memory comes zeroed, as fresh memory often was on Windows 9x
    int   safeTerminate    = 1;     // TerminateThread never kills a thread holding the loader's lock
    int   safeTimers       = 1;     // the timer callback gets back the registers it should have kept
    // [Sound]
    int   gameThreadsOneCore = 1;   // the game's threads share one core
    int   widenAffinity    = 1;     // a process pinned to one core gets all cores back; only the game's threads stay on one
    // [Gameplay]
    int   unlockQuickRace  = 1;     // every car and track in Quick Race (Evolution unchanged)
    // [Portable]
    int   portableInstall  = 1;     // install.txt and fe.txt from the game's folder
    int   portableRegistry = 1;     // the game's registry key kept in the ini's [Registry]
    // [Advanced]
    int   exeCheck         = 1;     // 1 = off on another exe, 0 = patch anyway (sites still checked)
    int   logToFile        = 0;
    int   logEverySeconds  = 10;
    int   profile          = 0;     // where each frame's time goes, in the log
};
extern Config g_cfg;
extern char g_gameDir[MAX_PATH];    // the game's folder, with a closing backslash
extern char g_iniPath[MAX_PATH];
extern CRITICAL_SECTION g_iniLock;
extern volatile LONG g_iniDirty;    // the FOV offsets or the race resolution changed: the writer thread saves them
void LoadConfig();
void ReplaceIniLine(const char* key, int value);
