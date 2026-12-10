#include "common.h"
#include "renderer.h"
#include "compat.h"
#include "gimme.h"
#include "widescreen.h"
#include "config.h"
#include "log.h"
#include "helpers.h"

// ---------------------------------------------------------------------------
// The renderer: alternatePixelCenter, and the menus' mapping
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
//
// The menus' mapping (widescreen.cpp decides when): the menus draw in 640x480
// while the display is in another mode. The same copies are first moved to
// the menus' place on the screen (g_map), and the driver's clip rectangle
// (THRASH_clip, which its clears and its viewport follow) with them. Before
// each page flip the parts of the screen outside that place are cleared.
// THRASH_setvideomode is wrapped so the mode set can be another one than the
// game asked for (g_pickMode); the game goes on reading the size of the one it
// asked for from the mode table, so it keeps drawing in 640x480.
static const DWORD kDx7zTimestamp = 951969132;
static BYTE* g_dx7zBase = nullptr;
static bool g_apc = false;
bool g_dx7z = false;
volatile bool g_mapOn = false;
MenuMap g_map;
int g_realW = 0, g_realH = 0, g_realBpp = 16;
int (*g_pickMode)(int asked) = nullptr;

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
// A copy of the vertices, mapped to the menus' place and moved by half a pixel
// as the settings say. nullptr: draw the game's own (nothing to change, or no memory).
static BYTE* ShiftedCopy(const void* v, DWORD n, int stride) {
    bool map = g_mapOn;
    if (!map && !g_apc) return nullptr;
    size_t bytes = (size_t)n * stride;
    if (bytes > g_vbCap) { free(g_vb); g_vbCap = bytes + 0x10000; g_vb = (BYTE*)malloc(g_vbCap); if (!g_vb) { g_vbCap = 0; return nullptr; } }
    memcpy(g_vb, v, bytes);
    float sx = g_map.sx, sy = g_map.sy, ox = g_map.ox, oy = g_map.oy;
    if (!map) { sx = sy = 1; ox = oy = 0; }
    if (g_apc) { ox -= 0.5f; oy -= 0.5f; }
    for (DWORD i = 0; i < n; i++) {
        float* f = (float*)(g_vb + (size_t)i * stride);
        f[0] = f[0] * sx + ox; f[1] = f[1] * sy + oy;
    }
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
    if (!g_dx7zBase) return;
    void* dev = *(void**)(g_dx7zBase + 0x31F90);
    if (!dev) dev = *(void**)(g_dx7zBase + 0x21B8C);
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
    Logf("renderer: Direct3D device 0x%08lX hooked%s\n", (unsigned long)dev,
         g_apc ? " - every pre-transformed vertex moved by (-0.5, -0.5)" : "");
}

// ---- the driver's calls ------------------------------------------------------
typedef void (WINAPI *TVoid)();
typedef int (WINAPI *TSetState)(int, int);
typedef BYTE* (WINAPI *TAbout)();
typedef int (WINAPI *TSetMode)(int, int, int);
typedef void (WINAPI *TClip)(int, int, int, int);
static TVoid o_Flip, o_Clear; static TSetState o_SetState; static TAbout o_About;
static TSetMode o_SetMode; static TClip o_Clip;
typedef void* (WINAPI *TLock)();
typedef void (WINAPI *TUnlock)(int);
static TLock o_Lock; static TUnlock o_Unlock;
static int g_clip[4] = { 0, 0, 640, 480 };       // as the game set it

// The renderer's mode table (THRASH_about: count +0x3C, rows +0x40, 40 bytes
// each, rows 1..count).
const int* ModeRow(int idx) {
    BYTE* a = o_About ? o_About() : nullptr;
    if (!a || idx < 1 || IsBadReadPtr(a, 0x44)) return nullptr;
    const BYTE* e = *(BYTE* const*)(a + 0x40);
    if (idx > *(const int*)(a + 0x3C) || !e || IsBadReadPtr(e + idx * 40, 40)) return nullptr;
    return (const int*)(e + idx * 40);
}
int ModeCount() {
    BYTE* a = o_About ? o_About() : nullptr;
    return a && !IsBadReadPtr(a, 0x44) ? *(int*)(a + 0x3C) : 0;
}

static inline int MapX(int x) { return (int)lrintf(x * g_map.sx + g_map.ox); }
static inline int MapY(int y) { return (int)lrintf(y * g_map.sy + g_map.oy); }
static void SetClip(int x0, int y0, int x1, int y1) {
    if (g_mapOn) o_Clip(MapX(x0), MapY(y0), MapX(x1), MapY(y1));
    else o_Clip(x0, y0, x1, y1);
}
static void WINAPI WClip(int x0, int y0, int x1, int y1) {
    g_clip[0] = x0; g_clip[1] = y0; g_clip[2] = x1; g_clip[3] = y1;
    SetClip(x0, y0, x1, y1);
}
// The clear only covers the clip rectangle, so each bar is cleared on its own.
static void ClearBars() {
    if (!o_Clip || !o_Clear || g_realW <= 0) return;
    int x0 = MapX(0), y0 = MapY(0), x1 = MapX(640), y1 = MapY(480);
    int r[4][4], n = 0;
    if (x0 > 0)       { int t[4] = { 0, 0, x0, g_realH };  memcpy(r[n++], t, sizeof t); }
    if (x1 < g_realW) { int t[4] = { x1, 0, g_realW, g_realH }; memcpy(r[n++], t, sizeof t); }
    if (y0 > 0)       { int t[4] = { x0, 0, x1, y0 };       memcpy(r[n++], t, sizeof t); }
    if (y1 < g_realH) { int t[4] = { x0, y1, x1, g_realH }; memcpy(r[n++], t, sizeof t); }
    if (!n) return;
    for (int i = 0; i < n; i++) { o_Clip(r[i][0], r[i][1], r[i][2], r[i][3]); o_Clear(); }
    SetClip(g_clip[0], g_clip[1], g_clip[2], g_clip[3]);
}
static void WINAPI WFlip() {
    HookDevice();
    if (g_mapOn) ClearBars();
    o_Flip();
}
static int WINAPI WSetState(int st, int v) { if (!g_hookedVtbl) HookDevice(); return o_SetState(st, v); }
// THRASH_setvideomode(mode, pages, ?)
static int WINAPI WSetMode(int idx, int pages, int x) {
    int use = g_pickMode ? g_pickMode(idx) : 0;
    if (use <= 0 || !ModeRow(use)) use = idx;
    int r = o_SetMode(use, pages, x);
    if (const int* m = ModeRow(use)) { g_realW = m[0]; g_realH = m[1]; g_realBpp = m[2]; }
    if (use != idx) Logf("renderer: display mode %d (%dx%d, %d bit) instead of %d\n", use, g_realW, g_realH, g_realBpp, idx);
    return r;
}
// The game's software drawing (its 2D library, 0x534360: the windows at
// 0x5DE620...) locks the screen (THRASH_lockwindow: { bits, pitch, format,
// width, height, ... }) and writes pixels into it at the window's own
// coordinates: the loading screen when coming back to the menus (loadscrn.fsh
// tiles, 0x4DD700), for one. While the menus are mapped it's given a 640x480
// picture of its own instead, made from the menus' place on the screen, and
// at the unlock the pixels it changed are put back there, scaled.
static void* g_lockReal = nullptr;               // the renderer's lock while ours is out
static BYTE  g_lockCopy[0x40];                   // ours
static BYTE* g_swBuf = nullptr;                  // the 640x480 picture handed out
static BYTE* g_swSnap = nullptr;                 // as it was handed out
static int   g_swBp = 2;
static int   g_spanX[641], g_spanY[481];         // where each column / row of it starts on the screen
static void Spans(int w, int h) {
    for (int x = 0; x <= 640; x++) { int v = MapX(x); g_spanX[x] = v < 0 ? 0 : v > w ? w : v; }
    for (int y = 0; y <= 480; y++) { int v = MapY(y); g_spanY[y] = v < 0 ? 0 : v > h ? h : v; }
}
static void* WINAPI WLock() {
    void* r = o_Lock();
    g_lockReal = nullptr;
    if (!g_mapOn || !r || IsBadReadPtr(r, sizeof g_lockCopy)) return r;
    BYTE* bits = *(BYTE**)r; int pitch = *(int*)((BYTE*)r + 4);
    int w = *(int*)((BYTE*)r + 0xC), h = *(int*)((BYTE*)r + 0x10);
    int bp = g_realBpp > 16 ? 4 : 2;
    if (!bits || w < 640 || h < 480 || pitch < w * bp) return r;
    if (!g_swBuf || g_swBp != bp) {
        free(g_swBuf); free(g_swSnap);
        g_swBuf = (BYTE*)malloc((size_t)640 * 480 * bp); g_swSnap = (BYTE*)malloc((size_t)640 * 480 * bp);
        g_swBp = bp;
        if (!g_swBuf || !g_swSnap) { free(g_swBuf); free(g_swSnap); g_swBuf = g_swSnap = nullptr; return r; }
    }
    Spans(w, h);
    for (int y = 0; y < 480; y++) {                  // the menus' place, one screen pixel for each of ours
        int sy = g_spanY[y] < h ? g_spanY[y] : h - 1;
        const BYTE* src = bits + (size_t)sy * pitch;
        BYTE* dst = g_swBuf + (size_t)y * 640 * bp;
        for (int x = 0; x < 640; x++) {
            int sx = g_spanX[x] < w ? g_spanX[x] : w - 1;
            if (bp == 4) ((DWORD*)dst)[x] = ((const DWORD*)src)[sx]; else ((WORD*)dst)[x] = ((const WORD*)src)[sx];
        }
    }
    memcpy(g_swSnap, g_swBuf, (size_t)640 * 480 * bp);
    memcpy(g_lockCopy, r, sizeof g_lockCopy);
    *(BYTE**)g_lockCopy = g_swBuf; *(int*)(g_lockCopy + 4) = 640 * bp;
    *(int*)(g_lockCopy + 0xC) = 640; *(int*)(g_lockCopy + 0x10) = 480;
    g_lockReal = r;
    static bool logged = false;
    if (!logged) { logged = true; Logf("renderer: the game's software drawing in the menus goes through a 640x480 picture\n"); }
    return g_lockCopy;
}
static void WINAPI WUnlock(int a) {
    if (a == (int)g_lockCopy && g_lockReal) {
        BYTE* bits = *(BYTE**)g_lockReal; int pitch = *(int*)((BYTE*)g_lockReal + 4), bp = g_swBp;
        for (int y = 0; y < 480; y++) {
            const BYTE* row = g_swBuf + (size_t)y * 640 * bp; const BYTE* old = g_swSnap + (size_t)y * 640 * bp;
            if (!memcmp(row, old, (size_t)640 * bp)) continue;
            for (int x = 0; x < 640; x++) {
                DWORD c; bool changed;
                if (bp == 4) { c = ((const DWORD*)row)[x]; changed = c != ((const DWORD*)old)[x]; }
                else         { c = ((const WORD*)row)[x];  changed = c != ((const WORD*)old)[x]; }
                if (!changed) continue;
                for (int Y = g_spanY[y]; Y < g_spanY[y + 1]; Y++) {
                    BYTE* d = bits + (size_t)Y * pitch;
                    for (int X = g_spanX[x]; X < g_spanX[x + 1]; X++)
                        if (bp == 4) ((DWORD*)d)[X] = c; else ((WORD*)d)[X] = (WORD)c;
                }
            }
        }
        a = (int)g_lockReal;
    }
    g_lockReal = nullptr;
    o_Unlock(a);
}

typedef FARPROC (WINAPI *TGetProcAddress)(HMODULE, LPCSTR);
static TGetProcAddress o_GetProcAddress;
static HMODULE g_thrashMod = nullptr;
static FARPROC WINAPI HkGetProcAddress(HMODULE m, LPCSTR name) {
    FARPROC p = o_GetProcAddress(m, name);
    if (p && name && HIWORD((DWORD)name) && !strcmp(name, "ConvertFile")) FixGimme(m);
    if (!p || !name || !HIWORD((DWORD)name) || strncmp(name, "_THRASH_", 8)) return p;
    if (m != g_thrashMod) {
        g_thrashMod = m;
        char fn[MAX_PATH] = {}; GetModuleFileNameA(m, fn, MAX_PATH);
        IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((BYTE*)m + ((IMAGE_DOS_HEADER*)m)->e_lfanew);
        g_dx7z = nt->FileHeader.TimeDateStamp == kDx7zTimestamp;
        g_apc = g_cfg.alternatePixelCenter && g_dx7z;
        g_dx7zBase = g_dx7z ? (BYTE*)m : nullptr;
        g_hookedVtbl = nullptr;
        Logf("renderer driver: %s%s\n", fn, g_dx7z ? "" : " (not the 3.50 dx7z.dll: pixel centre and menu mapping off)");
        HeapZeroModule(m);
        if (g_dx7z) PatchDx7zModes(m);
    }
    if (!g_dx7z) return p;
    struct W { const char* n; void** real; void* wr; };
    static const W kW[] = {
        { "_THRASH_pageflip@0",      (void**)&o_Flip,     (void*)&WFlip },
        { "_THRASH_setstate@8",      (void**)&o_SetState, (void*)&WSetState },
        { "_THRASH_setvideomode@12", (void**)&o_SetMode,  (void*)&WSetMode },
        { "_THRASH_clip@16",         (void**)&o_Clip,     (void*)&WClip },
        { "_THRASH_lockwindow@0",    (void**)&o_Lock,     (void*)&WLock },
        { "_THRASH_unlockwindow@4",  (void**)&o_Unlock,   (void*)&WUnlock },
    };
    for (const W& w : kW) if (!strcmp(name, w.n)) { *w.real = (void*)p; return (FARPROC)w.wr; }
    if (!strcmp(name, "_THRASH_clearwindow@0")) o_Clear = (TVoid)(void*)p;
    if (!strcmp(name, "_THRASH_about@0"))       o_About = (TAbout)(void*)p;
    return p;
}
void InstallRenderer() {
    IatHook gpa[] = { { 0x5B205C, (void*)&HkGetProcAddress, (void**)&o_GetProcAddress, "GetProcAddress" } };
    if (!HookImports(gpa, 1, "renderer")) return;
    if (!g_cfg.alternatePixelCenter) Logf("pixel centre: as the renderer has it\n");
}
