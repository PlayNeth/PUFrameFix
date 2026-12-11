#include "common.h"
#include "widescreen.h"
#include "config.h"
#include "log.h"
#include "helpers.h"
#include "renderer.h"

// ---------------------------------------------------------------------------
// Widescreen
// ---------------------------------------------------------------------------
// A race runs at the resolution picked in the options (WIDTH x HEIGHT,
// [0x657A48] x [0x657A4C], depth [0x657A50]; set through 0x467FC0 at 0x41562E
// and 0x4B6CB9), whose list (0x4BC710, from the renderer's modes through
// 0x44E780) has no shape test: any mode of at least 640x480 that fits in video
// memory. The menus set 640x480, 16 bit (0x467FC0 at 0x4D3440, 0x4DD61F and
// 0x4DD71F; the first is also the menus during a race, from 0x4155B4).
//
// wsMenus: the menus stay in the race's resolution, as in HSFrameFix. While
// the game sets its menu mode, the renderer is given the mode of the race's
// size instead (of the menus' depth where there is one; renderer.cpp), and
// the game, which reads the size from the mode it asked for (0x44EBF0), goes
// on drawing in 640x480. Every draw, clip rectangle and clear of the menus is
// then mapped to a 4:3 area in the middle of the screen (1) or to the whole
// screen (2), with the rest cleared black. Before the first race the
// resolution kept in the ini from last time is used (wsRaceWidth,
// wsRaceHeight and wsRaceDepth, written by the mod after each race's mode is
// set; it's also put back in the options, see RestoreRaceResolution), or the
// desktop's with wsMenuResolution=2.
//
// Where Hor+ is applied: at the view's own half angle (its +0x130, written by
// FovApply in fov.cpp, which is hooked whenever Hor+ is on), not only where
// it's handed to the projection. The game reads that angle for more than the
// projection: the sky (0x45AAF0) and more of the scenery (0x47F630) read it
// too. Widened only at the projection, those still got the 4:3 angle, and
// the view's edges showed wedges in the sky. A wider fovOffset, which goes
// through the same +0x130, never did. The projection then only gets its aspect changed
// (HorPlus), for the angles FovApply widened; any other angle (should some
// view's +0x130 be set elsewhere) is still widened there, as before.
//
// The race view: a view (0x466F30, and 0x467120 for the sky's passes) hands
// the projection (0x5391B0, thiscall: fov, aspect, near, far) its whole
// horizontal angle in degrees and an aspect made from its viewport as
// fractions of the screen, times 640 / 480. So the aspect is 4:3 for a full
// screen of any shape, and a wider screen stretches the 4:3 picture sideways.
// The projection scales x by cot(fov/2) and y by cot(fov/2) * aspect.
//
// wsFixFOV (Hor+): with R = the screen's shape / 4:3, the angle becomes
// 2 * atan(tan(fov/2) * R) and the aspect aspect * R. x is then scaled by
// cot(fov/2) / R (more is seen at the sides) and y as before (the height of
// the view stays as on a 4:3 screen). The frustum the projection makes for
// culling (+0xF8...) comes from the same two values, so it widens with the
// view. The rear-view mirror is a view too and gets the same. Both calls are
// hooked rather than the projection itself, because 0x539100 calls it again
// with the values it stored, which would then be widened twice.
static const DWORD kProjCalls[] = { 0x46700C, 0x467162 };
static const BYTE  kProjCallBytes[2][5] = { { 0xE8, 0x9F, 0x21, 0x0D, 0x00 }, { 0xE8, 0x49, 0x20, 0x0D, 0x00 } };
static const DWORD kScreenW = 0x619784, kScreenH = 0x619788, kModeNow = 0x619780;
static const DWORD kRaceW = 0x657A48, kRaceH = 0x657A4C, kRaceDepth = 0x657A50;
static const DWORD kFeModeCalls[] = { 0x4D3440, 0x4DD61F, 0x4DD71F };
static const BYTE  kFeModeBytes[3][5] = { { 0xE8, 0x7B, 0x4B, 0xF9, 0xFF }, { 0xE8, 0x9C, 0xA9, 0xF8, 0xFF },
                                          { 0xE8, 0x9C, 0xA8, 0xF8, 0xFF } };
static const DWORD kRaceModeCalls[] = { 0x41562E, 0x4B6CB9 };
static const BYTE  kRaceModeBytes[2][5] = { { 0xE8, 0x8D, 0x29, 0x05, 0x00 }, { 0xE8, 0x02, 0x13, 0xFB, 0xFF } };

extern "C" { DWORD g_fnProjection = 0x5391B0; }

// The sky's horizon (SkyHorizon, drawn by 0x45A1A0) is a ring of 16
// segments, of which only those within 0.125 of a turn (45 degrees) either side
// of the camera's heading, one more each side, are drawn ("fsub/fadd
// [0x5B272C]" at 0x45A1E2 and 0x45A1FB): enough for a 4:3 view, while a
// wider one can reach past the drawn run at its edges. So that half-width is read
// from g_horizonHalf instead: the widest view's half angle in turns, plus a
// margin, never less than the game's 0.125 and never more than 0.4375 (the
// segments' arrays hold 32, and the drawn run starts at up to the 15th).
static const DWORD kHorizonHalfReads[2] = { 0x45A1E2, 0x45A1FB };
static const BYTE  kHorizonHalfBytes[2][6] = { { 0xD8, 0x25, 0x2C, 0x27, 0x5B, 0x00 }, { 0xD8, 0x05, 0x2C, 0x27, 0x5B, 0x00 } };
static float g_horizonHalf = 0.125f;
static void WidenHorizon(float fovDeg) {
    float half = fovDeg / 720.0f + 1.0f / 32.0f;              // (half the angle, in turns, and a margin)
    if (half > 0.4375f) half = 0.4375f;
    if (half > g_horizonHalf) g_horizonHalf = half;
}

static int g_loggedW = 0, g_loggedH = 0;
static bool g_horPlusOn = false;                              // the projection calls are hooked
static float g_widened[8];                                    // the last half angles WsWidenHalf gave
static unsigned g_widenedAt = 0;
static float ScreenShape() {                                  // the screen's shape over 4:3; 1 when unknown
    int w = *(int*)kScreenW, h = *(int*)kScreenH;
    return w > 0 && h > 0 ? (float)w * 3.0f / ((float)h * 4.0f) : 1.0f;
}
static float WidenDeg(float halfDeg, float r) {
    float wide = atanf(tanf(halfDeg * 0.0174532925f) * r) * 57.2957795f;
    return wide > 85.0f ? 85.0f : wide;
}
float WsWidenHalf(float halfDeg) {
    float r = ScreenShape();
    if (!g_horPlusOn || fabsf(r - 1.0f) < 0.01f) return halfDeg;
    float wide = WidenDeg(halfDeg, r);
    g_widened[g_widenedAt++ & 7] = wide;
    return wide;
}
// args[0] = the whole horizontal angle in degrees, args[1] = the aspect.
extern "C" void __cdecl HorPlus(float* args) {
    int w = *(int*)kScreenW, h = *(int*)kScreenH;
    if (w <= 0 || h <= 0) return;
    float r = ScreenShape();
    if (w != g_loggedW || h != g_loggedH) {
        g_loggedW = w; g_loggedH = h;
        LogfAsync("widescreen: %dx%d, Hor+ factor %.3f\n", w, h, r);
    }
    if (fabsf(r - 1.0f) < 0.01f) { WidenHorizon(args[0]); return; }
    // The game doubles the view's half angle exactly (fadd st, st), so an
    // angle FovApply already widened is found again here bit for bit.
    float half = args[0] * 0.5f;
    bool done = false;
    for (float v : g_widened) if (v == half) { done = true; break; }
    float wide = done ? args[0] : 2.0f * WidenDeg(half, r);
    args[0] = wide;
    args[1] *= r;
    WidenHorizon(wide);
}

extern "C" void ProjectionStub();
asm(".text\n"
    ".globl _ProjectionStub\n"
    "_ProjectionStub:\n"                          // ecx = the projection; args at [esp+4]
    "    push %ecx\n"
    "    lea 8(%esp), %eax\n"
    "    push %eax\n"
    "    call _HorPlus\n"
    "    add $4, %esp\n"
    "    pop %ecx\n"
    "    jmp *_g_fnProjection\n");

// ---- the menus ---------------------------------------------------------------
extern "C" { DWORD g_fnSetVideo = 0x467FC0, g_wsRet = 0; }
static bool g_feCall = false;
static int  g_wantW = 0, g_wantH = 0;           // the menus' size wanted for this mode change (0: the game's)
static int  g_dispW = 0, g_dispH = 0;           // the desktop at startup

// The mode of that size, of the same depth as the one asked for if there is one.
static int FindMode(int w, int h, int bpp) {
    int n = ModeCount(), first = 0;
    for (int i = 1; i <= n; i++) {
        const int* m = ModeRow(i);
        if (!m || m[0] != w || m[1] != h) continue;
        if ((m[2] > 16) == (bpp > 16)) return i;
        if (!first) first = i;
    }
    return first;
}
static int PickMode(int asked) {
    if (!g_feCall || g_wantW <= 0) return 0;
    const int* a = ModeRow(asked);
    int t = FindMode(g_wantW, g_wantH, a ? a[2] : 16);
    static int lastLogged = -1;
    if (t != lastLogged) { lastLogged = t; Logf("widescreen: menus at %dx%d: mode %d\n", g_wantW, g_wantH, t); }
    return t;
}
// The game doesn't keep the race resolution: WIDTH, HEIGHT and DEPTH come from
// fe.txt (640x480, 16 bit) at each start, and the registry's "Thrash
// Resolution" is only read. So at the first menus the one kept in the ini is
// put back, if the renderer has that mode.
static void RestoreRaceResolution() {
    int w = g_cfg.wsRaceWidth, h = g_cfg.wsRaceHeight, d = g_cfg.wsRaceDepth > 16 ? 32 : 16;
    if (w <= 0 || h <= 0 || (*(int*)kRaceW == w && *(int*)kRaceH == h && *(int*)kRaceDepth == d)) return;
    int m = FindMode(w, h, d);
    const int* row = m > 0 ? ModeRow(m) : nullptr;
    if (!row) { Logf("widescreen: the race resolution kept (%dx%d) isn't one of the renderer's modes\n", w, h); return; }
    *(int*)kRaceW = w; *(int*)kRaceH = h; *(int*)kRaceDepth = row[2] > 16 ? 32 : 16;
    Logf("widescreen: race resolution put back to %dx%d, %d bit\n", w, h, *(int*)kRaceDepth);
}
extern "C" void __cdecl WsBeforeFe() {
    g_feCall = true; g_wantW = g_wantH = 0;
    static bool first = true;
    if (first) { first = false; if (g_dx7z) RestoreRaceResolution(); }
    if (!g_cfg.wsMenus || !g_dx7z) return;
    int w = 0, h = 0;
    if (g_cfg.wsMenuResolution == 2) { w = g_dispW; h = g_dispH; }
    else {
        w = *(int*)kRaceW; h = *(int*)kRaceH;
        if (w <= 640 && h <= 480) { w = g_cfg.wsRaceWidth; h = g_cfg.wsRaceHeight; }   // no race yet
    }
    if (w > 640 || h > 480) { g_wantW = w; g_wantH = h; }
    // At startup the display is already in 640x480 (the registry's "Thrash
    // Resolution"), so the game sees nothing to change (0x467FC0 compares with
    // the size it has, 0x468030 with the mode's number) and the menus would
    // stay there. Forgetting both makes it set the mode.
    if (g_wantW > 0 && (g_realW != g_wantW || g_realH != g_wantH)) {
        *(int*)kScreenW = 0;
        *(int*)kModeNow = 0;
    }
}
extern "C" void __cdecl WsAfterFe() {
    g_feCall = false;
    int W = g_realW, H = g_realH;
    bool on = g_cfg.wsMenus && g_dx7z && W > 0 && H > 0 && (W != 640 || H != 480) &&
              *(int*)kScreenW == 640 && *(int*)kScreenH == 480;
    if (on) {
        if (g_cfg.wsMenus == 2) { g_map.sx = W / 640.0f; g_map.sy = H / 480.0f; g_map.ox = g_map.oy = 0; }
        else {
            float k = W / 640.0f < H / 480.0f ? W / 640.0f : H / 480.0f;
            g_map.sx = g_map.sy = k; g_map.ox = (W - 640.0f * k) * 0.5f; g_map.oy = (H - 480.0f * k) * 0.5f;
        }
    }
    if (on != g_mapOn) Logf("widescreen: menus %s (640x480 -> %dx%d, scale %.3f x %.3f, offset %.0f,%.0f)\n",
                            on ? "mapped" : "as the game has them", W, H, g_map.sx, g_map.sy, g_map.ox, g_map.oy);
    g_mapOn = on;
}
extern "C" void __cdecl WsBeforeRace() { g_feCall = false; g_mapOn = false; }
extern "C" void __cdecl WsAfterRace() {
    int W = *(int*)kScreenW, H = *(int*)kScreenH, D = *(int*)kRaceDepth > 16 ? 32 : 16;
    if (W > 0 && H > 0 && (W != g_cfg.wsRaceWidth || H != g_cfg.wsRaceHeight || D != g_cfg.wsRaceDepth)) {
        g_cfg.wsRaceWidth = W; g_cfg.wsRaceHeight = H; g_cfg.wsRaceDepth = D;
        InterlockedExchange(&g_iniDirty, 1);      // saved by the writer thread
    }
}
// The intro movies (0x4DC850) are drawn one of two ways, set up in 0x568F30:
// through the screen's lock (the software drawing above, already mapped), or,
// when the driver offers it, as a YUY2 overlay that the card scales on its own.
// The overlay's place on the screen (0x569110) is worked out for 640x480; at
// the call that comes right after it (0x557460, the game's window, before
// ClientToScreen) the rectangle is moved to the menus' place.
static const DWORD kOverlayCall = 0x569317;
static const BYTE  kOverlayCallBytes[5] = { 0xE8, 0x44, 0xE1, 0xFE, 0xFF };
extern "C" { void* g_fnGameWindow = (void*)0x557460; }
extern "C" void __cdecl WsOverlayRect(RECT* r) {
    if (!g_mapOn) return;
    r->left   = (LONG)lrintf(r->left   * g_map.sx + g_map.ox);
    r->right  = (LONG)lrintf(r->right  * g_map.sx + g_map.ox);
    r->top    = (LONG)lrintf(r->top    * g_map.sy + g_map.oy);
    r->bottom = (LONG)lrintf(r->bottom * g_map.sy + g_map.oy);
    static bool logged = false;
    if (!logged) { logged = true; Logf("widescreen: intro movie overlay moved to %ld,%ld - %ld,%ld\n", r->left, r->top, r->right, r->bottom); }
}
extern "C" void OverlayStub();
// The rectangle is at the caller's [esp+0x18]: here, past the return address
// and the saved eax, ecx and edx, at [esp+0x28]. eax (the window) goes back.
asm(".text\n"
    ".globl _OverlayStub\n"
    "_OverlayStub:\n"
    "    call *_g_fnGameWindow\n"
    "    pushl %eax\n"
    "    pushl %ecx\n"
    "    pushl %edx\n"
    "    leal 0x28(%esp), %eax\n"
    "    pushl %eax\n"
    "    call _WsOverlayRect\n"
    "    addl $4, %esp\n"
    "    popl %edx\n"
    "    popl %ecx\n"
    "    popl %eax\n"
    "    ret\n");

// Where the intro movies go (0x4DC850) is worked out from the screen's size
// ([0x5DEAC8], [0x5DEACC]: the real one, 854x480 say), but while the menus are
// mapped they're drawn in 640x480 and moved from there, so the movie ended up
// off to the right and cut at the 4:3 area's edge. While mapped, those three
// reads give 640 and 480 instead. The flags are kept: the first read sits
// between a compare and its jump.
static const DWORD kMovieReads[] = { 0x4DC974, 0x4DC992, 0x4DC9B2 };
static const BYTE  kMovieReadBytes[3][5] = { { 0xA1, 0xC8, 0xEA, 0x5D, 0x00 }, { 0xA1, 0xCC, 0xEA, 0x5D, 0x00 },
                                             { 0xA1, 0xCC, 0xEA, 0x5D, 0x00 } };
extern "C" void MovieWStub();
extern "C" void MovieHStub();
asm(".text\n"
    ".globl _MovieWStub\n"
    "_MovieWStub:\n"
    "    pushfl\n"
    "    movl 0x5DEAC8, %eax\n"
    "    cmpb $0, _g_mapOn\n"
    "    je 1f\n"
    "    movl $640, %eax\n"
    "1:  popfl\n"
    "    ret\n"
    ".globl _MovieHStub\n"
    "_MovieHStub:\n"
    "    pushfl\n"
    "    movl 0x5DEACC, %eax\n"
    "    cmpb $0, _g_mapOn\n"
    "    je 1f\n"
    "    movl $480, %eax\n"
    "1:  popfl\n"
    "    ret\n");

extern "C" void FeModeStub();
extern "C" void RaceModeStub();
// At the call sites of 0x467FC0 (thiscall: ecx, 4 arguments, ret 0x10): the
// stub takes its own return address off, so the call finds its arguments.
asm(".text\n"
    ".globl _FeModeStub\n"
    "_FeModeStub:\n"
    "    pushal\n"
    "    call _WsBeforeFe\n"
    "    popal\n"
    "    popl _g_wsRet\n"
    "    call *_g_fnSetVideo\n"
    "    pushal\n"
    "    call _WsAfterFe\n"
    "    popal\n"
    "    pushl _g_wsRet\n"
    "    ret\n"
    ".globl _RaceModeStub\n"
    "_RaceModeStub:\n"
    "    pushal\n"
    "    call _WsBeforeRace\n"
    "    popal\n"
    "    popl _g_wsRet\n"
    "    call *_g_fnSetVideo\n"
    "    pushal\n"
    "    call _WsAfterRace\n"
    "    popal\n"
    "    pushl _g_wsRet\n"
    "    ret\n");

void InstallWidescreen() {
    if (!g_cfg.widescreen) { Logf("widescreen: off\n"); return; }
    if (g_cfg.wsFixFOV) {
        bool ok = true;
        for (int i = 0; i < 2; i++) ok = ok && Matches(kProjCalls[i], kProjCallBytes[i], 5);
        if (!ok) Logf("widescreen: the view's projection calls aren't as expected - FOV left to the game\n");
        else {
            for (DWORD a : kProjCalls) WriteCall(a, (void*)&ProjectionStub);
            g_horPlusOn = true;
            bool hz = Matches(kHorizonHalfReads[0], kHorizonHalfBytes[0], 6) && Matches(kHorizonHalfReads[1], kHorizonHalfBytes[1], 6);
            if (hz) { float* to = &g_horizonHalf; for (DWORD a : kHorizonHalfReads) WriteMem(a + 2, &to, 4); }
            Logf("widescreen: Hor+ in races%s\n", hz ? "" : " (the sky's horizon isn't as expected - left at 4:3 width)");
        }
    }
    if (g_cfg.wsMenus) {
        bool ok = true;
        for (int i = 0; i < 3; i++) ok = ok && Matches(kFeModeCalls[i], kFeModeBytes[i], 5);
        for (int i = 0; i < 2; i++) ok = ok && Matches(kRaceModeCalls[i], kRaceModeBytes[i], 5);
        if (!ok) { Logf("widescreen: the mode changes aren't as expected - menus left at 640x480\n"); return; }
        g_dispW = GetSystemMetrics(SM_CXSCREEN); g_dispH = GetSystemMetrics(SM_CYSCREEN);
        for (DWORD a : kFeModeCalls) WriteCall(a, (void*)&FeModeStub);
        for (DWORD a : kRaceModeCalls) WriteCall(a, (void*)&RaceModeStub);
        g_pickMode = PickMode;
        bool movies = Matches(kOverlayCall, kOverlayCallBytes, 5);
        for (int i = 0; i < 3; i++) movies = movies && Matches(kMovieReads[i], kMovieReadBytes[i], 5);
        if (movies) {
            WriteCall(kOverlayCall, (void*)&OverlayStub);
            WriteCall(kMovieReads[0], (void*)&MovieWStub);
            WriteCall(kMovieReads[1], (void*)&MovieHStub);
            WriteCall(kMovieReads[2], (void*)&MovieHStub);
        } else Logf("widescreen: the intro movies aren't as expected - left to the game\n");
        Logf("widescreen: menus at the race's resolution (%s; last race %dx%d)\n",
             g_cfg.wsMenus == 2 ? "stretched" : "4:3 in the middle", g_cfg.wsRaceWidth, g_cfg.wsRaceHeight);
    }
}

// ---------------------------------------------------------------------------
// Every resolution in the options (wsUnlockResolutions, from HPFrameFix).
// dx7z.dll's mode table holds 30 entries. THRASH_selectdisplay fills it with
// the modes DirectDraw lists (its EnumDisplayModes callback, rva 0x2740,
// pushed at rva 0x2667 and 0x2D09; the count, its context, is rva 0x555DC):
// 640x480x16 and 800x600x16 go to fixed entries 1 and 2, and every other mode
// that it can use, 8 and 24-bit ones aside, takes the next entry until the
// 30th, when it stops the enumeration ("cmp ecx,0x1E" at rva 0x280D). Windows
// lists the modes by depth, 16-bit first, from 320x200 up, so on a display
// with many sizes the table fills with 16-bit modes and the larger 32-bit ones
// never get in.
// So the callback is wrapped: every mode of at least 640x480 is kept, and the
// table is built anew from them each time:
//  - every size in its best depth (32-bit first; one that dx7z.dll turns down
//    makes way for the next), the largest 27 sizes if there are more;
//  - with what room is left, the largest sizes in 16-bit too: the menus ask for
//    a 16-bit mode (the intro movies draw only in 16-bit) and are shown at the
//    race's size;
// smallest first, as before.
// ---------------------------------------------------------------------------
namespace {
typedef HRESULT (WINAPI *EnumModes_t)(void*, void*);
EnumModes_t g_oEnumModes = nullptr;
struct DdMode { BYTE desc[0x80]; int w, h, bpp; };
DdMode g_dd[128];
int  g_ddN = 0;
LONG* g_ddCount = nullptr;                       // dx7z.dll's count of entries (the enumeration's context)
LONG g_ddStart = 3, g_ddLast = -1;
int DdPref(int bpp) {                            // higher = preferred; 0 = not offered to dx7z.dll
    return bpp == 32 ? 3 : bpp == 16 ? 2 : bpp == 15 ? 1 : 0;
}
// Feeds one size's modes to dx7z.dll's callback, best first, until one takes
// (depth > 0: only that depth, 15 and 16 counting as one). Whether one took.
bool DdFeed(int w, int h, int depth, void* ctx) {
    bool tried[128] = {};
    for (;;) {
        int best = -1;
        for (int i = 0; i < g_ddN; i++) {
            const DdMode& m = g_dd[i];
            if (tried[i] || m.w != w || m.h != h || !DdPref(m.bpp)) continue;
            if (depth > 0 && !(m.bpp == depth || ((m.bpp == 15 || m.bpp == 16) && (depth == 15 || depth == 16)))) continue;
            if (best < 0 || DdPref(m.bpp) > DdPref(g_dd[best].bpp)) best = i;
        }
        if (best < 0) return false;
        tried[best] = true;
        LONG before = *g_ddCount;
        g_oEnumModes(g_dd[best].desc, ctx);
        bool fixed = g_dd[best].bpp == 16 && ((w == 640 && h == 480) || (w == 800 && h == 600));
        if (*g_ddCount != before || fixed) return true;
    }
}
// The best depth this size has (as DdFeed would try first).
int DdBest(int w, int h) {
    int best = 0;
    for (int i = 0; i < g_ddN; i++)
        if (g_dd[i].w == w && g_dd[i].h == h && DdPref(g_dd[i].bpp) > DdPref(best)) best = g_dd[i].bpp;
    return best;
}
bool DdHas16(int w, int h) {
    for (int i = 0; i < g_ddN; i++)
        if (g_dd[i].w == w && g_dd[i].h == h && (g_dd[i].bpp == 15 || g_dd[i].bpp == 16)) return true;
    return false;
}
HRESULT WINAPI DdEnumMode(void* desc, void* ctx) {
    LONG* cnt = (LONG*)ctx;
    if (!desc || !cnt) return 1;
    if (cnt != g_ddCount || *cnt != g_ddLast) { g_ddN = 0; g_ddCount = cnt; g_ddStart = *cnt; }   // a new enumeration
    const BYTE* d = (const BYTE*)desc;
    DWORD size = *(const DWORD*)d;
    int h = *(const int*)(d + 0x08), w = *(const int*)(d + 0x0C), bpp = *(const int*)(d + 0x54);
    if (w < 640 || h < 480 || size < 0x58 || !DdPref(bpp)) return 1;          // (left out, as if never offered)
    for (int i = 0; i < g_ddN; i++) if (g_dd[i].w == w && g_dd[i].h == h && g_dd[i].bpp == bpp) return 1;
    if (g_ddN >= 128) return 1;
    DdMode& m = g_dd[g_ddN++];
    memset(m.desc, 0, sizeof(m.desc));
    memcpy(m.desc, d, size < sizeof(m.desc) ? size : sizeof(m.desc));
    m.w = w; m.h = h; m.bpp = bpp;
    // The sizes, the largest that fit (640x480 always), fed smallest first.
    struct S { int w, h; } sz[128]; int ns = 0;
    for (int i = 0; i < g_ddN; i++) {
        int k = 0; while (k < ns && !(sz[k].w == g_dd[i].w && sz[k].h == g_dd[i].h)) k++;
        if (k == ns) sz[ns++] = { g_dd[i].w, g_dd[i].h };
    }
    const int room = 30 - g_ddStart;
    while (ns > room && ns > 0) {
        int s = -1;
        for (int k = 0; k < ns; k++) {
            if (sz[k].w == 640 && sz[k].h == 480) continue;
            if (s < 0 || sz[k].w * sz[k].h < sz[s].w * sz[s].h) s = k;
        }
        if (s < 0) break;
        sz[s] = sz[--ns];
    }
    for (int a = 1; a < ns; a++)                  // (smallest first)
        for (int b = a; b > 0 && (sz[b].w * sz[b].h < sz[b - 1].w * sz[b - 1].h ||
                                  (sz[b].w * sz[b].h == sz[b - 1].w * sz[b - 1].h && sz[b].w < sz[b - 1].w)); b--) {
            S t = sz[b]; sz[b] = sz[b - 1]; sz[b - 1] = t;
        }
    // Room left for 16-bit companions, largest sizes first (640x480 and 800x600
    // in 16-bit go to entries of their own and take no room).
    bool also16[128] = {};
    auto fixed16 = [](int w, int h) { return (w == 640 && h == 480) || (w == 800 && h == 600); };
    int left = room;
    for (int k = 0; k < ns; k++) {
        int b = DdBest(sz[k].w, sz[k].h);
        if (!((b == 15 || b == 16) && fixed16(sz[k].w, sz[k].h))) left--;
    }
    for (int k = ns - 1; k >= 0 && left > 0; k--) {          // (sz is smallest first)
        int b = DdBest(sz[k].w, sz[k].h);
        if (b == 15 || b == 16 || !DdHas16(sz[k].w, sz[k].h)) continue;
        also16[k] = true;
        if (!fixed16(sz[k].w, sz[k].h)) left--;
    }
    *cnt = g_ddStart;
    for (int k = 0; k < ns; k++) {
        if (also16[k]) DdFeed(sz[k].w, sz[k].h, 16, ctx);
        DdFeed(sz[k].w, sz[k].h, 0, ctx);
    }
    g_ddLast = *cnt;
    return 1;
}
}  // namespace

void PatchDx7zModes(HMODULE h) {
    if (!h || !g_cfg.widescreen || !g_cfg.wsUnlockResolutions) return;
    DWORD b = (DWORD)h, cb = b + 0x2740, to = (DWORD)&DdEnumMode;
    static const BYTE cbIs[] = { 0x83, 0xEC, 0x28, 0x53, 0x55, 0x56 };       // sub esp,0x28 / push ebx / push ebp / push esi
    static const BYTE capIs[] = { 0x83, 0xF9, 0x1E };                         // rva 0x280D: cmp ecx,0x1E
    static const DWORD kPush[2] = { 0x2667, 0x2D09 };                         // push <callback>
    bool known = !IsBadReadPtr((void*)cb, 0x100) && !memcmp((void*)cb, cbIs, sizeof(cbIs)) &&
                 !memcmp((void*)(b + 0x280D), capIs, sizeof(capIs));
    if (known && *(DWORD*)(b + kPush[0] + 1) == to) return;     // (this copy is done already)
    for (DWORD at : kPush) known = known && *(BYTE*)(b + at) == 0x68 && *(DWORD*)(b + at + 1) == cb;
    if (!known) { Logf("widescreen: this dx7z.dll isn't the known build - its mode table left as it is\n"); return; }
    g_oEnumModes = (EnumModes_t)cb;
    bool ok = true;
    for (DWORD at : kPush) { WriteMem(b + at + 1, &to, 4); ok = ok && *(DWORD*)(b + at + 1) == to; }
    Logf("widescreen: dx7z.dll's mode table %s\n",
         ok ? "keeps sizes from 640x480 up, 32-bit first, the largest in 16-bit too for the menus" : "patch FAILED");
}
