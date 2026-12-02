#include "common.h"
#include "unlocks.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Quick Race: every car and track
// ---------------------------------------------------------------------------
// The front end builds its car lists at 0x4F3E40 from the car database
// (nfs5.car, records of 0x670 bytes in [0x6919E8]). Each car has a word at
// +0x204: 0 and 2 are in Quick Race, 1 isn't, 3 is never shown. The game type
// comes from Game.GameType: 4 is Evolution (its branch picks cars by the
// current year for the dealer), 3 the network game (the race loop treats
// FEGAME_TYPE 3 as one). Outside Evolution a car goes into the Quick Race list
// ([0x6919EC], "GenericCar.Car") at 0x4F4166 when it's 0 or 2, when the game's
// own CHEATALLCARS front-end command has set [0x691A04], or in a network game. That flag also opens Evolution's dealer to every year, so it isn't
// used: the "jne" at 0x4F4185 that skips the other cars is removed instead,
// on that non-Evolution path only (cars marked 3 stay out).
//
// The track list ([0x691D04], "Track1.Track") is built at 0x4FBC10. A track
// whose +0x6C is 3 is only in it once an Evolution tournament that uses it has
// been reached (its year up to the current one, [0x5DB764]); a network game
// (type 3) gets every track. At 0x4FBDE2, "type == 3: every track" becomes
// "type != 4": every game but Evolution gets every track (the Skidpad stays
// out, as before). Evolution and the save are left as they are.
static const DWORD kCarCheck = 0x4F4178;
static const BYTE  kCarCheckBytes[] = { 0x8A, 0x15, 0x04, 0x1A, 0x69, 0x00, 0x84, 0xD2, 0x75, 0x05,
                                        0x83, 0xFF, 0x03, 0x75, 0x30 };
static const DWORD kTrackCheck = 0x4FBDE2;
static const BYTE  kTrackCheckBytes[] = { 0x83, 0x7C, 0x24, 0x20, 0x03, 0x74, 0x0C };

void InstallUnlocks() {
    if (!g_cfg.unlockQuickRace) { Logf("Quick Race: the game's own cars and tracks\n"); return; }
    if (!Matches(kCarCheck, kCarCheckBytes, sizeof kCarCheckBytes) ||
        !Matches(kTrackCheck, kTrackCheckBytes, sizeof kTrackCheckBytes)) {
        Logf("Quick Race: NOT unlocked (0x%06lX or 0x%06lX isn't as expected)\n",
             (unsigned long)kCarCheck, (unsigned long)kTrackCheck);
        return;
    }
    static const BYTE nops[2] = { 0x90, 0x90 };
    WriteMem(kCarCheck + 13, nops, 2);                        // jne 0x4F41B7 -> nothing
    static const BYTE notEvolution[3] = { 0x04, 0x75, 0x0C };  // cmp [esp+0x20], 4; jne
    WriteMem(kTrackCheck + 4, notEvolution, 3);
    Logf("Quick Race: every car and track (Evolution unchanged)\n");
}
