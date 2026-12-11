#include "common.h"
#include "fov.h"
#include "config.h"
#include "log.h"
#include "helpers.h"
#include "widescreen.h"

// ---------------------------------------------------------------------------
// Camera FOV
// ---------------------------------------------------------------------------
// Each player's camera state is 0x10C bytes from 0x627E68. Its type is the
// word at +0xD4 (0x627F3C), the same numbers as the names fe.txt's camera list
// uses (0x5D6470): 0 BumperCam, 1 BumperCam2, 2 to 4 TailCam0 to 2, 5 to 7
// HeliCam0 to 2, 8 and up the replay and TV cameras. Type 0 is placed at the
// driver's eyes (its table entry at 0x5CF610 sets the flag that 0x464F80
// tests), so it's the in-car view, and type 1 the bumper. Its half angle of
// view in degrees is the float at +0x70 (0x627ED8; 37.5, so 75 degrees,
// unless a TV camera zooms).
//
// The race view is set up by 0x464F80 (and once by 0x4654A0, from the race
// loop at 0x4A8150), which copies that half angle into the view's +0x130,
// times 1.2 when the game's WIDESCREEN option ([0x657D5C]) is on and the
// camera isn't type 1. 0x466F30 then hands twice that to the projection
// (0x5391B0). 0x464F80's third argument is 1 for the rear-view mirror.
//
// Both copies are replaced by a call to FovApply, which does the same and adds
// fovOffset plus the camera's own offset (in degrees of the whole angle) for
// types 0 to 7. The mirror and the replay cameras are left as the game has
// them. F8 / F7 / F6 (fovKeyUp / fovKeyDown / fovKeyReset) change the offset
// of player 1's camera during a race; the writer thread saves the result to the ini.
static const DWORD kFovSetA = 0x4653CB;          // in 0x464F80, up to 0x465413
static const BYTE  kFovSetABytes[] = {
    0xA1, 0x5C, 0x7D, 0x65, 0x00, 0x83, 0xC4, 0x08, 0x85, 0xC0, 0x8B, 0x44, 0x24, 0x40, 0xBF, 0x01,
    0x00, 0x00, 0x00, 0x74, 0x21, 0x66, 0x39, 0xB8, 0x3C, 0x7F, 0x62, 0x00, 0x74, 0x18, 0xD9, 0x80,
    0xD8, 0x7E, 0x62, 0x00, 0xD8, 0x0D, 0x80, 0x24, 0x5B, 0x00, 0x8B, 0x4C, 0x24, 0x24, 0xD9, 0x99,
    0x30, 0x01, 0x00, 0x00, 0xEB, 0x12, 0xD9, 0x80, 0xD8, 0x7E, 0x62, 0x00, 0x8B, 0x54, 0x24, 0x24,
    0xD9, 0x9A, 0x30, 0x01, 0x00, 0x00, 0x8B, 0xCA };
static const DWORD kFovSetB = 0x465687;          // in 0x4654A0, up to 0x4656C8
static const BYTE  kFovSetBBytes[] = {
    0xA1, 0x5C, 0x7D, 0x65, 0x00, 0x83, 0xC4, 0x08, 0x85, 0xC0, 0x5F, 0x74, 0x22, 0x66, 0x83, 0xBD,
    0x3C, 0x7F, 0x62, 0x00, 0x01, 0x74, 0x18, 0xD9, 0x85, 0xD8, 0x7E, 0x62, 0x00, 0xD8, 0x0D, 0x80,
    0x24, 0x5B, 0x00, 0x8B, 0x4C, 0x24, 0x10, 0xD9, 0x99, 0x30, 0x01, 0x00, 0x00, 0xEB, 0x12, 0xD9,
    0x85, 0xD8, 0x7E, 0x62, 0x00, 0x8B, 0x44, 0x24, 0x10, 0xD9, 0x98, 0x30, 0x01, 0x00, 0x00, 0x8B,
    0xC8 };

static int* FovSlot(int type) {
    switch (type) {
        case 0: return &g_cfg.fovOffsetInCar;
        case 1: return &g_cfg.fovOffsetBumper;
        case 2: case 3: case 4: return &g_cfg.fovOffsetChase;
        case 5: case 6: case 7: return &g_cfg.fovOffsetHeli;
    }
    return nullptr;
}
static const char* FovName(int type) {
    static const char* const kNames[] = { "in-car (BumperCam)", "bumper (BumperCam2)", "chase (TailCam0)",
        "chase (TailCam1)", "chase (TailCam2)", "heli (HeliCam0)", "heli (HeliCam1)", "heli (HeliCam2)" };
    return type >= 0 && type < 8 ? kNames[type] : "replay or TV";
}

static int g_fovType = -1;                       // player 1's camera, whose offset the keys change
static unsigned g_fovSeen = 0;                   // the camera types already logged

static void FovHotkeys() {
    static bool prev[3] = {};
    const int keys[3] = { g_cfg.fovKeyUp, g_cfg.fovKeyDown, g_cfg.fovKeyReset };
    bool focus = GameHasFocus();
    for (int k = 0; k < 3; k++) {
        bool down = focus && keys[k] > 0 && keys[k] < 256 && (GetAsyncKeyState(keys[k]) & 0x8000);
        if (down && !prev[k]) {
            int* own = FovSlot(g_fovType);
            int* slot = own ? own : &g_cfg.fovOffset;
            if (k == 0) *slot += g_cfg.fovStep; else if (k == 1) *slot -= g_cfg.fovStep; else *slot = 0;
            if (*slot > 60) *slot = 60;
            if (*slot < -50) *slot = -50;
            InterlockedExchange(&g_iniDirty, 1);          // saved by the writer thread
            LogfAsync("FOV hotkey: %s offset now %+d\n", own ? FovName(g_fovType) : "global", *slot);
        }
        prev[k] = down;
    }
}

// view: the view object; cam: the player's offset in the camera states;
// mirror: 1 for the rear-view mirror.
extern "C" void __cdecl FovApply(DWORD view, DWORD cam, int mirror) {
    float half = *(float*)(0x627ED8 + cam);
    int type = *(short*)(0x627F3C + cam);
    if (*(int*)0x657D5C && type != 1) half *= 1.2f;          // the game's WIDESCREEN option
    if (mirror != 1) {
        if (cam == 0) {
            g_fovType = type;
            if (g_cfg.fovHotkeys) FovHotkeys();
        }
        if (int* slot = FovSlot(type)) {
            int add = g_cfg.fovOffset + *slot;
            if (!(g_fovSeen & (1u << type))) {
                g_fovSeen |= 1u << type;
                LogfAsync("camera type %d, %s: game FOV %.1f, offset %+d\n", type, FovName(type), half * 2, add);
            }
            if (add) {
                float full = half * 2 + add;
                if (full < 20) full = 20;
                if (full > 150) full = 150;
                half = full / 2;
            }
        }
    }
    *(float*)(view + 0x130) = WsWidenHalf(half);
}

void InstallFov() {
    if (g_cfg.fovStep <= 0) g_cfg.fovStep = 1;
    if (!g_cfg.fovHotkeys && !g_cfg.fovOffset && !g_cfg.fovOffsetInCar && !g_cfg.fovOffsetBumper &&
        !g_cfg.fovOffsetChase && !g_cfg.fovOffsetHeli && !(g_cfg.widescreen && g_cfg.wsFixFOV)) {
        Logf("camera FOV: the game's (no offsets, hotkeys off)\n");
        return;
    }
    if (!Matches(kFovSetA, kFovSetABytes, sizeof kFovSetABytes) || !Matches(kFovSetB, kFovSetBBytes, sizeof kFovSetBBytes)) {
        Logf("camera FOV: NOT hooked (0x%06lX or 0x%06lX isn't as expected)\n", (unsigned long)kFovSetA, (unsigned long)kFovSetB);
        return;
    }
    // In 0x464F80. After the call: eax = the camera offset, ecx = the view,
    // edi = 1, as the code at 0x465413 expects.
    BYTE a[sizeof kFovSetABytes];
    memset(a, 0x90, sizeof a);
    static const BYTE a0[] = {
        0x83, 0xC4, 0x08,                          // add esp, 8 (the game's)
        0x8B, 0x44, 0x24, 0x40,                    // mov eax, [esp+0x40]: the camera offset
        0xFF, 0xB4, 0x24, 0xBC, 0x00, 0x00, 0x00,  // push dword [esp+0xBC]: the third argument
        0x50,                                      // push eax
        0xFF, 0x74, 0x24, 0x2C };                  // push dword [esp+0x2C]: the view
    static const BYTE a1[] = {
        0x83, 0xC4, 0x0C,                          // add esp, 12
        0x8B, 0x44, 0x24, 0x40,                    // mov eax, [esp+0x40]
        0x8B, 0x4C, 0x24, 0x24,                    // mov ecx, [esp+0x24]
        0xBF, 0x01, 0x00, 0x00, 0x00 };            // mov edi, 1
    size_t n = 0;
    memcpy(a + n, a0, sizeof a0); n += sizeof a0;
    PutRel(a + n, kFovSetA + n, 0xE8, (DWORD)&FovApply); n += 5;
    memcpy(a + n, a1, sizeof a1); n += sizeof a1;
    PutRel(a + n, kFovSetA + n, 0xE9, 0x465413);
    WriteMem(kFovSetA, a, sizeof a);
    // In 0x4654A0. After the call: ecx = the view, as 0x4656C8 expects.
    BYTE b[sizeof kFovSetBBytes];
    memset(b, 0x90, sizeof b);
    static const BYTE b0[] = {
        0x83, 0xC4, 0x08,                          // add esp, 8 (the game's)
        0x5F,                                      // pop edi (the game's)
        0x6A, 0x00,                                // push 0: not the mirror
        0x55,                                      // push ebp: the camera offset
        0xFF, 0x74, 0x24, 0x18 };                  // push dword [esp+0x18]: the view
    static const BYTE b1[] = {
        0x83, 0xC4, 0x0C,                          // add esp, 12
        0x8B, 0x4C, 0x24, 0x10 };                  // mov ecx, [esp+0x10]
    n = 0;
    memcpy(b + n, b0, sizeof b0); n += sizeof b0;
    PutRel(b + n, kFovSetB + n, 0xE8, (DWORD)&FovApply); n += 5;
    memcpy(b + n, b1, sizeof b1); n += sizeof b1;
    PutRel(b + n, kFovSetB + n, 0xE9, 0x4656C8);
    WriteMem(kFovSetB, b, sizeof b);
    Logf("camera FOV: hooked (all %+d, in-car %+d, bumper %+d, chase %+d, heli %+d, hotkeys %s)\n",
         g_cfg.fovOffset, g_cfg.fovOffsetInCar, g_cfg.fovOffsetBumper, g_cfg.fovOffsetChase,
         g_cfg.fovOffsetHeli, g_cfg.fovHotkeys ? "on" : "off");
}