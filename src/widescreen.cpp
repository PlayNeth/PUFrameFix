#include "common.h"
#include "widescreen.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// Widescreen
// ---------------------------------------------------------------------------
// The menus always run at 640x480 and are left as they are (4:3). A race runs
// at the resolution picked in the options (WIDTH x HEIGHT, set at 0x41562E),
// whose list (0x4BC710, from the renderer's modes through 0x44E780) has no
// shape test: any mode of at least 640x480 that fits in video memory.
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
static const DWORD kScreenW = 0x619784, kScreenH = 0x619788;

extern "C" { DWORD g_fnProjection = 0x5391B0; }

static int g_loggedW = 0, g_loggedH = 0;
// args[0] = the whole horizontal angle in degrees, args[1] = the aspect.
extern "C" void __cdecl HorPlus(float* args) {
    int w = *(int*)kScreenW, h = *(int*)kScreenH;
    if (w <= 0 || h <= 0) return;
    float r = (float)w * 3.0f / ((float)h * 4.0f);
    if (w != g_loggedW || h != g_loggedH) {
        g_loggedW = w; g_loggedH = h;
        LogfAsync("widescreen: %dx%d, Hor+ factor %.3f\n", w, h, r);
    }
    if (fabsf(r - 1.0f) < 0.01f) return;
    float half = args[0] * 0.00872664626f;                    // degrees / 2 -> radians
    float wide = 2.0f * atanf(tanf(half) * r) * 57.2957795f;
    if (wide > 170.0f) wide = 170.0f;
    args[0] = wide;
    args[1] *= r;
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

void InstallWidescreen() {
    if (!g_cfg.widescreen) { Logf("widescreen: off\n"); return; }
    if (g_cfg.wsFixFOV) {
        bool ok = true;
        for (int i = 0; i < 2; i++) ok = ok && Matches(kProjCalls[i], kProjCallBytes[i], 5);
        if (!ok) Logf("widescreen: the view's projection calls aren't as expected - FOV left to the game\n");
        else {
            for (DWORD a : kProjCalls) WriteCall(a, (void*)&ProjectionStub);
            Logf("widescreen: Hor+ in races\n");
        }
    }
}
