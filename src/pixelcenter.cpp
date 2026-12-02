#include "common.h"
#include "pixelcenter.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// alternatePixelCenter
// ---------------------------------------------------------------------------
// Direct3D takes a pixel's centre to be at whole coordinates, where the game's
// pictures are laid out for pixels that start there, so they come out blurred
// and a texel off. As with DDrawCompat's AlternatePixelCenter, every
// pre-transformed vertex (D3DFVF_XYZRHW) the Direct3D driver (dx7z.dll, the
// 3.50 one: PE timestamp 951969132) draws is moved half a pixel up and left,
// at the Direct3D device itself: the driver's own draw calls, and the ones it
// makes for the game through THRASH_setstate (where the race's 3D scene and
// the HUD's gauges are drawn), all end in the device's DrawPrimitive (vtable
// +0x64) and DrawIndexedPrimitive (+0x68). The game's vertices are never
// changed: shifted copies are drawn instead. The device is the driver's
// [dx7z + 0x31F90] and [dx7z + 0x21B8C]; its vtable is hooked once it exists
// (checked at the driver's setstate and pageflip, which the game looks up with
// GetProcAddress from THRASH_opendll, 0x575033). Draws from vertex buffers
// (+0x7C, +0x80) can't be copied like that; they're counted in the log.
static const DWORD kDx7zTimestamp = 951969132;
static BYTE* g_dx7z = nullptr;
static bool g_apc = false;

static int FvfStride(DWORD fvf) {
    int s = 0;
    switch (fvf & 0x00E) { case 0x002: s = 12; break; case 0x004: s = 16; break;
                           case 0x006: s = 16; break; case 0x008: s = 20; break; case 0x00A: s = 24; break;
                           case 0x00C: s = 28; break; case 0x00E: s = 32; break; }
    if (fvf & 0x010) s += 12;                      // normal
    if (fvf & 0x020) s += 4;                       // point size
    if (fvf & 0x040) s += 4;                       // diffuse
    if (fvf & 0x080) s += 4;                       // specular
    int tex = (fvf >> 8) & 0xF;
    for (int i = 0; i < tex; i++) {
        static const int kSize[4] = { 8, 12, 16, 4 };
        s += kSize[(fvf >> (16 + i * 2)) & 3];
    }
    return s;
}
static BYTE* g_vb = nullptr; static size_t g_vbCap = 0;
static BYTE* ShiftedCopy(const void* v, DWORD n, int stride) {
    size_t bytes = (size_t)n * stride;
    if (bytes > g_vbCap) { free(g_vb); g_vbCap = bytes + 0x10000; g_vb = (BYTE*)malloc(g_vbCap); if (!g_vb) { g_vbCap = 0; return nullptr; } }
    memcpy(g_vb, v, bytes);
    for (DWORD i = 0; i < n; i++) { float* f = (float*)(g_vb + (size_t)i * stride); f[0] -= 0.5f; f[1] -= 0.5f; }
    return g_vb;
}
typedef HRESULT (WINAPI *TDrawPrim)(void*, DWORD, DWORD, void*, DWORD, DWORD);
typedef HRESULT (WINAPI *TDrawIdx)(void*, DWORD, DWORD, void*, DWORD, WORD*, DWORD, DWORD);
typedef HRESULT (WINAPI *TDrawPrimVB)(void*, DWORD, void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *TDrawIdxVB)(void*, DWORD, void*, DWORD, DWORD, WORD*, DWORD, DWORD);
static TDrawPrim o_DrawPrim; static TDrawIdx o_DrawIdx; static TDrawPrimVB o_DrawPrimVB; static TDrawIdxVB o_DrawIdxVB;
static HRESULT WINAPI HkDrawPrim(void* dev, DWORD type, DWORD fvf, void* v, DWORD n, DWORD flags) {
    if ((fvf & 0x00E) == 0x004 && v && n && n < 0x100000)
        if (BYTE* c = ShiftedCopy(v, n, FvfStride(fvf))) return o_DrawPrim(dev, type, fvf, c, n, flags);
    return o_DrawPrim(dev, type, fvf, v, n, flags);
}
static HRESULT WINAPI HkDrawIdx(void* dev, DWORD type, DWORD fvf, void* v, DWORD n, WORD* idx, DWORD ni, DWORD flags) {
    if ((fvf & 0x00E) == 0x004 && v && n && n < 0x100000)
        if (BYTE* c = ShiftedCopy(v, n, FvfStride(fvf))) return o_DrawIdx(dev, type, fvf, c, n, idx, ni, flags);
    return o_DrawIdx(dev, type, fvf, v, n, idx, ni, flags);
}
static volatile LONG g_vbDraws = 0;
static void NoteVB(void* vb) {
    if (InterlockedIncrement(&g_vbDraws) != 1 || !vb) return;
    struct { DWORD size, caps, fvf, n; } desc = { 16, 0, 0, 0 };
    typedef HRESULT (WINAPI *TDesc)(void*, void*);
    ((TDesc)(*(void***)vb)[6])(vb, &desc);
    Logf("pixel centre: the game draws from vertex buffers too (FVF 0x%lX%s) - those aren't moved\n",
         (unsigned long)desc.fvf, (desc.fvf & 0x00E) == 0x004 ? ", pre-transformed" : "");
}
static HRESULT WINAPI HkDrawPrimVB(void* dev, DWORD type, void* vb, DWORD start, DWORD n, DWORD flags) {
    NoteVB(vb); return o_DrawPrimVB(dev, type, vb, start, n, flags);
}
static HRESULT WINAPI HkDrawIdxVB(void* dev, DWORD type, void* vb, DWORD start, DWORD n, WORD* idx, DWORD ni, DWORD flags) {
    NoteVB(vb); return o_DrawIdxVB(dev, type, vb, start, n, idx, ni, flags);
}
static void** g_hookedVtbl = nullptr;
static void HookDevice() {
    if (!g_apc || !g_dx7z) return;
    void* dev = *(void**)(g_dx7z + 0x31F90);
    if (!dev) dev = *(void**)(g_dx7z + 0x21B8C);
    if (!dev || IsBadReadPtr(dev, 4)) return;
    void** vt = *(void***)dev;
    if (vt == g_hookedVtbl || IsBadReadPtr(vt, 0x84)) return;
    if (vt[25] == (void*)&HkDrawPrim) { g_hookedVtbl = vt; return; }
    o_DrawPrim = (TDrawPrim)vt[25]; o_DrawIdx = (TDrawIdx)vt[26];
    o_DrawPrimVB = (TDrawPrimVB)vt[31]; o_DrawIdxVB = (TDrawIdxVB)vt[32];
    void* h[4] = { (void*)&HkDrawPrim, (void*)&HkDrawIdx, (void*)&HkDrawPrimVB, (void*)&HkDrawIdxVB };
    WriteMem((DWORD)&vt[25], &h[0], 8);
    WriteMem((DWORD)&vt[31], &h[2], 8);
    g_hookedVtbl = vt;
    Logf("pixel centre: Direct3D device 0x%08lX hooked - every pre-transformed vertex moved by (-0.5, -0.5)\n", (unsigned long)dev);
}
typedef void (WINAPI *TFlip)();
typedef int (WINAPI *TSetState)(int, int);
static TFlip o_Flip; static TSetState o_SetState;
static void WINAPI WFlip() { HookDevice(); o_Flip(); }
static int WINAPI WSetState(int st, int v) { if (!g_hookedVtbl) HookDevice(); return o_SetState(st, v); }

typedef FARPROC (WINAPI *TGetProcAddress)(HMODULE, LPCSTR);
static TGetProcAddress o_GetProcAddress;
static HMODULE g_thrashMod = nullptr;
static FARPROC WINAPI HkGetProcAddress(HMODULE m, LPCSTR name) {
    FARPROC p = o_GetProcAddress(m, name);
    if (!p || !name || !HIWORD((DWORD)name) || strncmp(name, "_THRASH_", 8)) return p;
    if (m != g_thrashMod) {
        g_thrashMod = m;
        char fn[MAX_PATH] = {}; GetModuleFileNameA(m, fn, MAX_PATH);
        IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((BYTE*)m + ((IMAGE_DOS_HEADER*)m)->e_lfanew);
        g_apc = g_cfg.alternatePixelCenter && nt->FileHeader.TimeDateStamp == kDx7zTimestamp;
        g_dx7z = g_apc ? (BYTE*)m : nullptr;
        g_hookedVtbl = nullptr;
        Logf("renderer driver: %s\n", fn);
        if (g_cfg.alternatePixelCenter && !g_apc) Logf("pixel centre: left as it is (the 3.50 dx7z.dll only)\n");
    }
    if (!g_apc) return p;
    if (!strcmp(name, "_THRASH_pageflip@0")) { o_Flip = (TFlip)(void*)p; return (FARPROC)(void*)&WFlip; }
    if (!strcmp(name, "_THRASH_setstate@8")) { o_SetState = (TSetState)(void*)p; return (FARPROC)(void*)&WSetState; }
    return p;
}
void InstallPixelCenter() {
    if (!g_cfg.alternatePixelCenter) { Logf("pixel centre: as the renderer has it\n"); return; }
    IatHook gpa[] = { { 0x5B205C, (void*)&HkGetProcAddress, (void**)&o_GetProcAddress, "GetProcAddress" } };
    HookImports(gpa, 1, "pixel centre");
}
