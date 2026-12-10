#include "common.h"
#include "gimme.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// The driver picture converter (fixDriverPicture). For the player profile the
// game loads gimme.dll, EA's picture converter, and has it take a driver's
// picture out of AllDrivr.fsh (or the player's own .bmp/.jpg/.pcx/.tga/.tif)
// into pic16.fsh (0x4DBBA0: LoadLibrary, ConvertFile, FreeLibrary).
// gimme.dll's picture struct is 0x2AA4 bytes (its tag and size are checked:
// "cmp [ecx+4],0x2AA4"), but 75 places in it still allocate copies of it with
// the older size, 0x2890 (push 0x2890 / call its allocator, rva 0x1023), and
// copy 0x2890 bytes into them. What's past that, the hotspot count (+0x2898)
// and the hotspots, is read from whatever lies after the copy in memory. When
// the count read is large, the hotspot copy (rva 0x1054A0) runs off the end of
// the heap and the game crashes in the player profile; how often depends on
// what's in memory there, so it seemed random.
// Each copy is now allocated at the struct's real size, and gimme's allocator
// clears what it hands out instead of filling it with 0x66 (rva 0x3227: push
// 0x66 before its memset), so the part a copy doesn't get reads as "no
// hotspots", as it was meant to. gimme.dll is unloaded after each picture, so
// it's patched every time it's loaded.
// ---------------------------------------------------------------------------
static const DWORD kGimmeTimestamp = 0x38965054;
static const DWORD kAllocator = 0x1023;           // its malloc (rva)
static const DWORD kFillPush = 0x3227;            // push 0x66
static const DWORD kOldSizeAllocs[] = {
    0x01AF1, 0x01CE5, 0x01D78, 0x01EC6, 0x01F8C, 0x02253, 0x0237B, 0x023FF,
    0x09094, 0x0E1CD, 0x10574, 0x11C2D, 0x12B57, 0x137BF, 0x1593D, 0x17617,
    0x189F8, 0x19042, 0x1CC61, 0x20B50, 0x21F6F, 0x22F09, 0x25001, 0x2CFE6,
    0x2F2D7, 0x30E8A, 0x31777, 0x56627, 0x693CF, 0x6B415, 0x6C5E4, 0x6F361,
    0x6FA13, 0x700D1, 0x710F7, 0x76227, 0x78086, 0x7856D, 0x7B5DC, 0x7BAC3,
    0x90976, 0x90E5D, 0xA1EF6, 0xA7335, 0xAA379, 0xAA780, 0xB1BDF, 0xB413B,
    0xC7E0C, 0xC82F3, 0xCCE8B, 0xCD06B, 0xCD239, 0xD00EB, 0xD0E83, 0xD3C0D,
    0xD4CFB, 0xD59C0, 0xD633E, 0xD75C7, 0xDB46C, 0xDBFDA, 0xDE41E, 0xDF04D,
    0xDF833, 0xE127D, 0xE3EF5, 0xE55FB, 0xE6129, 0xE6FEC, 0xEAB0C, 0xF4A52,
    0xF639B, 0xF88E5, 0x110336,
};

void FixGimme(HMODULE m) {
    if (!g_cfg.fixDriverPicture || !m) return;
    BYTE* b = (BYTE*)m;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(b + ((IMAGE_DOS_HEADER*)b)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != kGimmeTimestamp || nt->OptionalHeader.SizeOfImage < 0x5FA000) {
        static bool told = false;
        if (!told) { told = true; LogfAsync("driver picture: this gimme.dll isn't the known one - left as it is\n"); }
        return;
    }
    if (b[kFillPush] != 0x6A) return;
    if (b[kFillPush + 1] == 0x00) return;                    // (this copy is done already)
    if (b[kFillPush + 1] != 0x66) { LogfAsync("driver picture: gimme.dll isn't as expected - left as it is\n"); return; }
    for (DWORD at : kOldSizeAllocs) {                        // push 0x2890 / call <allocator>
        const BYTE* p = b + at;
        if (p[0] != 0x68 || *(const DWORD*)(p + 1) != 0x2890 || p[5] != 0xE8 ||
            at + 10 + *(const DWORD*)(p + 6) != kAllocator) {
            LogfAsync("driver picture: gimme.dll isn't as expected at rva %lX - left as it is\n", (unsigned long)at);
            return;
        }
    }
    const DWORD size = 0x2AA4;
    for (DWORD at : kOldSizeAllocs) WriteMem((DWORD)(b + at + 1), &size, 4);
    const BYTE zero = 0;
    WriteMem((DWORD)(b + kFillPush + 1), &zero, 1);
    static bool logged = false;
    if (!logged) { logged = true; LogfAsync("driver picture: gimme.dll's picture copies at their full size, cleared\n"); }
}
