#include "common.h"
#include "perf.h"
#include "config.h"
#include "log.h"
#include "helpers.h"
#include "timing.h"
#include <utility>

// ---------------------------------------------------------------------------
// Performance: the race's draw sync, dx7z.dll's batches and states, and the profile
// ---------------------------------------------------------------------------
// The renderer (the 3.50 dx7z.dll) gathers the game's triangles into one
// vertex array and one index array of its own and hands them to Direct3D in
// one DrawIndexedPrimitive (its flush, rva 0x6A50) when the primitive type
// changes, when the array is full, and before every render state or texture
// stage state it sets (its wrappers at rva 0x8090 and 0x8050, which flush
// whenever anything is pending, whatever the state's value).
//
// dx7zBigBatches: the array is full at 0x1FA0 / the vertex's size vertices
// (rva 0x6AB5; 0x1FA0 / 32 = 253), but it has room for 0x7E80 bytes (from
// 0x21D5C to the index array at 0x29BDC; the index array, as large, ends at
// 0x31A5C): 0x1FA0 is the room in DWORDs, divided by the size in bytes. So
// the full array is a quarter used, and a big model is drawn in four times
// as many calls as it needs. The room is now counted in bytes.
//
// dx7zSkipSameState: the states Direct3D was last given are kept (from the
// device's own SetRenderState and SetTextureStageState, whoever calls them),
// and the renderer's wrappers skip a state that's already set, so its batch
// goes on instead of being drawn there. The device's own calls skip one too.
// A state block being recorded, or applied, a new device, a new display mode
// and the renderer's restore all make the kept states unknown.
//
// noDrawSync: before drawing a race frame (0x4680D0, the first call of
// 0x4689C0) the game calls the renderer's THRASH_sync(0) when its DRAWSYNC
// setting ([0x657DA0], from the detail table at 0x4B13F6) is on. dx7z.dll's sync(0) locks the screen and
// unlocks it, which waits for the graphics card to finish everything it was
// given and, under a wrapper, copies the screen back from it: about half a
// frame's time on an integrated GPU, during which the game does nothing. The
// call is jumped over, so the card draws one frame while the game prepares
// the next.
static const DWORD kDrawSync = 0x4680D8;
static const BYTE  kDrawSyncBytes[] = {
    0xA1, 0xA0, 0x7D, 0x65, 0x00, 0x85, 0xC0, 0x74, 0x08, 0x6A, 0x00, 0xFF, 0x15, 0x78, 0xD9, 0x6B, 0x00, 0xC3 };

// profile: every logEverySeconds (5 if 0) the log gets where a frame's time
// went (the simulation's steps, the race's drawing, the renderer's calls, the
// Direct3D calls, the page flip), what the renderer did per frame (draws and
// their size, states and how many repeated one already set, textures, screen
// locks), and where the main thread was found by a sampling thread (about a
// thousand times a second): per module, and the exe's and dx7z.dll's busiest
// 256-byte blocks. The time is also split by the renderer's exports, by the
// states the game sets through it, and by the Direct3D device's methods.
bool g_prof = false;
bool g_profHook = false;
static bool g_skip = false;
static DWORD g_dxBase = 0;

struct Prof {
    unsigned long long sim, render, thr, thrIn, dev, devIn, flip, flipIn;   // (flipIn: the flips inside the race drawing)
    unsigned frames, steps, renders;
    unsigned draws, verts, full;
    unsigned rs, rsSame, rsSkip, tss, tssSame, tssSkip, tex, texSame;
    unsigned dxStates, dxSkip;
    unsigned setstate, setstateSame, settexture, locks, tupdates, tallocs;
};
static Prof P;
static bool g_inRender = false;
static int g_thrDepth = 0, g_devDepth = 0;
static unsigned long long g_thrT0 = 0, g_devT0 = 0;

// Per export of the renderer (its slot) and per method of the device (its
// vtable index): the time of the outermost call, and the calls.
static const int kThrSlots = 48;
static unsigned long long g_slotTicks[kThrSlots], g_devTicks[49];
static unsigned g_slotCalls[kThrSlots], g_devCalls[49];
static char g_slotName[kThrSlots][28];

static inline void ThrIn() { if (g_thrDepth++ == 0) g_thrT0 = Tsc(); }
static inline void ThrOut(int slot) {
    if (--g_thrDepth) return;
    unsigned long long d = Tsc() - g_thrT0;
    P.thr += d; if (g_inRender) P.thrIn += d;
    g_slotTicks[slot] += d; g_slotCalls[slot]++;
}
static inline void DevIn() { if (g_devDepth++ == 0) g_devT0 = Tsc(); }
static inline void DevOut(int m) {
    if (--g_devDepth) return;
    unsigned long long d = Tsc() - g_devT0;
    P.dev += d; if (g_inRender) P.devIn += d;
    g_devTicks[m] += d; g_devCalls[m]++;
}
void PerfDraw(unsigned long long t0, DWORD verts, int m) {
    unsigned long long d = Tsc() - t0;
    if (!g_devDepth) { P.dev += d; if (g_inRender) P.devIn += d; g_devTicks[m] += d; g_devCalls[m]++; }
    P.draws++; P.verts += verts;
    if (g_dxBase) {
        int cap = *(int*)(g_dxBase + 0x18110);
        if (cap > 8 && (int)verts >= cap - 4) P.full++;
    }
}

static unsigned long long g_simT0 = 0, g_renderT0 = 0;
extern "C" void __cdecl ProfSimBegin() { if (g_prof) g_simT0 = Tsc(); }
extern "C" void __cdecl ProfSimEnd() { if (g_prof && g_simT0) { P.sim += Tsc() - g_simT0; P.steps++; g_simT0 = 0; } }
extern "C" void __cdecl ProfRenderBegin() { if (g_prof) { g_renderT0 = Tsc(); g_inRender = true; } }
extern "C" void __cdecl ProfRenderEnd() {
    if (g_prof && g_inRender) { P.render += Tsc() - g_renderT0; P.renders++; }
    g_inRender = false;
}

// ---- the state cache -----------------------------------------------------------
static void* g_cDev = nullptr;
static bool g_recording = false;
static DWORD g_rs[256]; static bool g_rsOk[256];
static DWORD g_tss[8][32]; static bool g_tssOk[8][32];
static void* g_tex[8]; static bool g_texOk[8];
void PerfForgetStates() {
    memset(g_rsOk, 0, sizeof g_rsOk); memset(g_tssOk, 0, sizeof g_tssOk); memset(g_texOk, 0, sizeof g_texOk);
}
static inline void CacheDev(void* dev) { if (dev != g_cDev) { PerfForgetStates(); g_cDev = dev; g_recording = false; } }

typedef HRESULT (WINAPI *TSetRS)(void*, DWORD, DWORD);
typedef HRESULT (WINAPI *TSetTex)(void*, DWORD, void*);
typedef HRESULT (WINAPI *TSetTss)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *TBeginSB)(void*);
typedef HRESULT (WINAPI *TEndSB)(void*, DWORD*);
typedef HRESULT (WINAPI *TApplySB)(void*, DWORD);
static TSetRS o_SetRS; static TSetTex o_SetTex; static TSetTss o_SetTss;
static TBeginSB o_BeginSB; static TEndSB o_EndSB; static TApplySB o_ApplySB;

static HRESULT WINAPI HkSetRS(void* dev, DWORD s, DWORD v) {
    CacheDev(dev);
    bool same = s < 256 && !g_recording && g_rsOk[s] && g_rs[s] == v;
    if (g_prof) { P.rs++; if (same) P.rsSame++; }
    if (same && g_skip) { if (g_prof) P.rsSkip++; return S_OK; }
    if (g_prof) DevIn();
    HRESULT r = o_SetRS(dev, s, v);
    if (g_prof) DevOut(20);
    if (s < 256) { g_rsOk[s] = r == 0 && !g_recording; g_rs[s] = v; }
    return r;
}
static HRESULT WINAPI HkSetTss(void* dev, DWORD st, DWORD t, DWORD v) {
    CacheDev(dev);
    bool in = st < 8 && t < 32;
    bool same = in && !g_recording && g_tssOk[st][t] && g_tss[st][t] == v;
    if (g_prof) { P.tss++; if (same) P.tssSame++; }
    if (same && g_skip) { if (g_prof) P.tssSkip++; return S_OK; }
    if (g_prof) DevIn();
    HRESULT r = o_SetTss(dev, st, t, v);
    if (g_prof) DevOut(37);
    if (in) { g_tssOk[st][t] = r == 0 && !g_recording; g_tss[st][t] = v; }
    return r;
}
static HRESULT WINAPI HkSetTex(void* dev, DWORD st, void* tex) {
    CacheDev(dev);
    if (g_prof) { P.tex++; if (st < 8 && g_texOk[st] && g_tex[st] == tex) P.texSame++; }
    if (g_prof) DevIn();
    HRESULT r = o_SetTex(dev, st, tex);
    if (g_prof) DevOut(35);
    if (st < 8) { g_texOk[st] = r == 0 && !g_recording; g_tex[st] = tex; }
    return r;
}
static HRESULT WINAPI HkBeginSB(void* dev) { CacheDev(dev); g_recording = true; return o_BeginSB(dev); }
static HRESULT WINAPI HkEndSB(void* dev, DWORD* h) { CacheDev(dev); g_recording = false; return o_EndSB(dev, h); }
static HRESULT WINAPI HkApplySB(void* dev, DWORD h) { CacheDev(dev); PerfForgetStates(); return o_ApplySB(dev, h); }

// profile: the device's other methods the renderer uses, timed.
struct DevM { int slot, args; const char* name; };
static const DevM kDevTimed[] = {
    { 5, 1, "BeginScene" }, { 6, 1, "EndScene" }, { 10, 7, "Clear" }, { 11, 3, "SetTransform" },
    { 13, 2, "SetViewport" }, { 21, 3, "GetRenderState" }, { 24, 2, "PreLoad" }, { 27, 2, "SetClipStatus" },
    { 34, 3, "GetTexture" }, { 36, 4, "GetTextureStageState" }, { 43, 6, "Load" } };
static const char* DevName(int m) {
    switch (m) {
        case 20: return "SetRenderState"; case 25: return "DrawPrimitive"; case 26: return "DrawIndexedPrimitive";
        case 31: return "DrawPrimitiveVB"; case 32: return "DrawIndexedPrimitiveVB"; case 35: return "SetTexture";
        case 37: return "SetTextureStageState";
    }
    for (const DevM& d : kDevTimed) if (d.slot == m) return d.name;
    return "?";
}
static void* g_devOrig[49];
typedef HRESULT (WINAPI *D1)(void*); typedef HRESULT (WINAPI *D2)(void*, DWORD);
typedef HRESULT (WINAPI *D3)(void*, DWORD, DWORD); typedef HRESULT (WINAPI *D4)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *D6)(void*, DWORD, DWORD, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *D7)(void*, DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
template<int S> static HRESULT WINAPI M1(void* d) { DevIn(); HRESULT r = ((D1)g_devOrig[S])(d); DevOut(S); return r; }
template<int S> static HRESULT WINAPI M2(void* d, DWORD a) { DevIn(); HRESULT r = ((D2)g_devOrig[S])(d, a); DevOut(S); return r; }
template<int S> static HRESULT WINAPI M3(void* d, DWORD a, DWORD b) { DevIn(); HRESULT r = ((D3)g_devOrig[S])(d, a, b); DevOut(S); return r; }
template<int S> static HRESULT WINAPI M4(void* d, DWORD a, DWORD b, DWORD c) { DevIn(); HRESULT r = ((D4)g_devOrig[S])(d, a, b, c); DevOut(S); return r; }
template<int S> static HRESULT WINAPI M6(void* d, DWORD a, DWORD b, DWORD c, DWORD e, DWORD f) { DevIn(); HRESULT r = ((D6)g_devOrig[S])(d, a, b, c, e, f); DevOut(S); return r; }
template<int S> static HRESULT WINAPI M7(void* d, DWORD a, DWORD b, DWORD c, DWORD e, DWORD f, DWORD g) { DevIn(); HRESULT r = ((D7)g_devOrig[S])(d, a, b, c, e, f, g); DevOut(S); return r; }
static void* DevTimer(int slot) {
    switch (slot) {
        case 5: return (void*)&M1<5>;   case 6: return (void*)&M1<6>;   case 10: return (void*)&M7<10>;
        case 11: return (void*)&M3<11>; case 13: return (void*)&M2<13>; case 21: return (void*)&M3<21>;
        case 24: return (void*)&M2<24>; case 27: return (void*)&M2<27>; case 34: return (void*)&M3<34>;
        case 36: return (void*)&M4<36>; case 43: return (void*)&M6<43>;
    }
    return nullptr;
}

void PerfHookDevice(void** vt) {
    if (!g_profHook || IsBadReadPtr(vt, 49 * 4)) return;
    if (vt[20] == (void*)&HkSetRS) return;
    if (g_prof)
        for (const DevM& d : kDevTimed) {
            void* h = DevTimer(d.slot);
            if (!h || vt[d.slot] == h) continue;
            g_devOrig[d.slot] = vt[d.slot];
            WriteMem((DWORD)&vt[d.slot], &h, 4);
        }
    o_SetRS = (TSetRS)vt[20]; o_BeginSB = (TBeginSB)vt[22]; o_EndSB = (TEndSB)vt[23];
    o_SetTex = (TSetTex)vt[35]; o_SetTss = (TSetTss)vt[37]; o_ApplySB = (TApplySB)vt[39];
    void* h20 = (void*)&HkSetRS; void* h22[2] = { (void*)&HkBeginSB, (void*)&HkEndSB };
    void* h35 = (void*)&HkSetTex; void* h37 = (void*)&HkSetTss; void* h39 = (void*)&HkApplySB;
    WriteMem((DWORD)&vt[20], &h20, 4);
    WriteMem((DWORD)&vt[22], h22, 8);
    WriteMem((DWORD)&vt[35], &h35, 4);
    WriteMem((DWORD)&vt[37], &h37, 4);
    WriteMem((DWORD)&vt[39], &h39, 4);
    g_cDev = nullptr;
    PerfForgetStates();
}

// ---- dx7z.dll ------------------------------------------------------------------
typedef int (__cdecl *TDxTss)(DWORD, DWORD, DWORD);
typedef int (__cdecl *TDxRs)(DWORD, DWORD);
static TDxTss g_trTss; static TDxRs g_trRs;
static inline void* DxDevice() { return *(void**)(g_dxBase + 0x31F90); }
extern "C" int __cdecl DxSetTss(DWORD st, DWORD t, DWORD v) {
    if (g_prof) P.dxStates++;
    void* dev = DxDevice();
    if (dev && dev == g_cDev && !g_recording && st < 8 && t < 32 && g_tssOk[st][t] && g_tss[st][t] == v) {
        if (g_prof) P.dxSkip++;
        return 1;
    }
    return g_trTss(st, t, v);
}
extern "C" int __cdecl DxSetRs(DWORD s, DWORD v) {
    if (g_prof) P.dxStates++;
    void* dev = DxDevice();
    if (dev && dev == g_cDev && !g_recording && s < 256 && g_rsOk[s] && g_rs[s] == v) {
        if (g_prof) P.dxSkip++;
        return 1;
    }
    return g_trRs(s, v);
}

// The two wrappers as the 3.50 dx7z.dll has them (at its preferred base,
// 0x60000000); the DWORDs at kWrapReloc are addresses, moved with the module.
static const BYTE kWrapTss[] = {
    0xA1, 0xEC, 0x16, 0x02, 0x60, 0x85, 0xC0, 0x75, 0x05, 0xE8, 0x12, 0xFE, 0xFF, 0xFF, 0xA1, 0x64,
    0x1A, 0x03, 0x60, 0x85, 0xC0, 0x7E, 0x05, 0xE8, 0xE4, 0xE9, 0xFF, 0xFF, 0x8B, 0x54, 0x24, 0x0C,
    0xA1, 0x90, 0x1F, 0x03, 0x60, 0x52, 0x8B, 0x54, 0x24, 0x0C, 0x8B, 0x08, 0x52, 0x8B, 0x54, 0x24,
    0x0C, 0x52, 0x50, 0xFF, 0x91, 0x94, 0x00, 0x00, 0x00, 0xF7, 0xD8, 0x1B, 0xC0, 0x40, 0xC3 };
static const BYTE kWrapRs[] = {
    0xA1, 0xEC, 0x16, 0x02, 0x60, 0x85, 0xC0, 0x75, 0x05, 0xE8, 0xD2, 0xFD, 0xFF, 0xFF, 0xA1, 0x64,
    0x1A, 0x03, 0x60, 0x85, 0xC0, 0x7E, 0x05, 0xE8, 0xA4, 0xE9, 0xFF, 0xFF, 0x8B, 0x54, 0x24, 0x08,
    0xA1, 0x90, 0x1F, 0x03, 0x60, 0x52, 0x8B, 0x54, 0x24, 0x08, 0x8B, 0x08, 0x52, 0x50, 0xFF, 0x51,
    0x50, 0xF7, 0xD8, 0x1B, 0xC0, 0x40, 0xC3 };
static const int kWrapReloc[] = { 1, 0x0F, 0x21 };
static bool WrapMatches(DWORD at, const BYTE* is, size_t n, DWORD delta) {
    if (IsBadReadPtr((void*)at, n)) return false;
    BYTE want[0x40];
    memcpy(want, is, n);
    for (int o : kWrapReloc) *(DWORD*)(want + o) += delta;
    return !memcmp((void*)at, want, n);
}
static void* MakeTrampoline(DWORD from) {           // the wrapper's first instruction, then the rest of it
    BYTE* t = (BYTE*)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return nullptr;
    memcpy(t, (void*)from, 5);                       // mov eax, [in a scene] (5 bytes, no relative operand)
    PutRel(t + 5, (DWORD)(t + 5), 0xE9, from + 5);
    FlushInstructionCache(GetCurrentProcess(), t, 16);
    return t;
}

void PatchDx7zPerf(HMODULE h) {
    g_dxBase = 0;
    if (!h) return;
    DWORD b = (DWORD)h, delta = b - 0x60000000;
    g_dxBase = b;
    if (g_cfg.dx7zBigBatches) {
        static const BYTE capIs[] = { 0xB8, 0xA0, 0x1F, 0x00, 0x00 };   // mov eax, 0x1FA0
        static const BYTE capTo[] = { 0xB8, 0x80, 0x7E, 0x00, 0x00 };   // mov eax, 0x7E80
        DWORD at = b + 0x6AB5;
        bool arrays = *(DWORD*)(b + 0x1811C) == b + 0x21D5C && *(DWORD*)(b + 0x18124) == b + 0x29BDC;
        if (!memcmp((void*)at, capTo, 5)) Logf("dx7zBigBatches: on already\n");
        else if (!arrays || memcmp((void*)at, capIs, 5)) Logf("dx7zBigBatches: dx7z.dll isn't as expected - left alone\n");
        else {
            WriteMem(at, capTo, 5);
            int stride = *(int*)(b + 0x1810C);
            if (stride >= 0x20 && stride <= 0x28) *(int*)(b + 0x18110) = 0x7E80 / stride;
            Logf("dx7zBigBatches: the renderer's batches now hold %d vertices instead of %d\n",
                 stride > 0 ? 0x7E80 / stride : 0, stride > 0 ? 0x1FA0 / stride : 0);
        }
    }
    if (g_cfg.dx7zSkipSameState) {
        DWORD wt = b + 0x8050, wr = b + 0x8090;
        if (*(BYTE*)wt == 0xE9 && *(DWORD*)(wt + 1) == (DWORD)&DxSetTss - (wt + 5)) Logf("dx7zSkipSameState: on already\n");
        else if (!WrapMatches(wt, kWrapTss, sizeof kWrapTss, delta) || !WrapMatches(wr, kWrapRs, sizeof kWrapRs, delta))
            Logf("dx7zSkipSameState: dx7z.dll isn't as expected - left alone\n");
        else {
            void* tt = MakeTrampoline(wt); void* tr = MakeTrampoline(wr);
            if (!tt || !tr) Logf("dx7zSkipSameState: no memory - left alone\n");
            else {
                g_trTss = (TDxTss)tt; g_trRs = (TDxRs)tr;
                WriteJmp(wt, (void*)&DxSetTss);
                WriteJmp(wr, (void*)&DxSetRs);
                Logf("dx7zSkipSameState: on\n");
            }
        }
    }
}

// ---- the renderer's exports, timed -----------------------------------------------
static void* g_thr[kThrSlots];
static int g_thrN = 0;
typedef DWORD (WINAPI *F0)(); typedef DWORD (WINAPI *F1)(DWORD); typedef DWORD (WINAPI *F2)(DWORD, DWORD);
typedef DWORD (WINAPI *F3)(DWORD, DWORD, DWORD); typedef DWORD (WINAPI *F4)(DWORD, DWORD, DWORD, DWORD);
typedef DWORD (WINAPI *F5)(DWORD, DWORD, DWORD, DWORD, DWORD);
template<int I> static DWORD WINAPI G0() { ThrIn(); DWORD r = ((F0)g_thr[I])(); ThrOut(I); return r; }
template<int I> static DWORD WINAPI G1(DWORD a) { ThrIn(); DWORD r = ((F1)g_thr[I])(a); ThrOut(I); return r; }
template<int I> static DWORD WINAPI G2(DWORD a, DWORD b) { ThrIn(); DWORD r = ((F2)g_thr[I])(a, b); ThrOut(I); return r; }
template<int I> static DWORD WINAPI G3(DWORD a, DWORD b, DWORD c) { ThrIn(); DWORD r = ((F3)g_thr[I])(a, b, c); ThrOut(I); return r; }
template<int I> static DWORD WINAPI G4(DWORD a, DWORD b, DWORD c, DWORD d) { ThrIn(); DWORD r = ((F4)g_thr[I])(a, b, c, d); ThrOut(I); return r; }
template<int I> static DWORD WINAPI G5(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e) { ThrIn(); DWORD r = ((F5)g_thr[I])(a, b, c, d, e); ThrOut(I); return r; }
static void* g_thrWrap[6][kThrSlots];
template<size_t... I> static void FillWraps(std::index_sequence<I...>) {
    ((g_thrWrap[0][I] = (void*)&G0<I>, g_thrWrap[1][I] = (void*)&G1<I>, g_thrWrap[2][I] = (void*)&G2<I>,
      g_thrWrap[3][I] = (void*)&G3<I>, g_thrWrap[4][I] = (void*)&G4<I>, g_thrWrap[5][I] = (void*)&G5<I>), ...);
}

// A slot for an export: its original and its name (the same original keeps its slot).
static int SlotFor(const char* name, FARPROC p) {
    for (int i = 0; i < g_thrN; i++) if (g_thr[i] == (void*)p) return i;
    if (g_thrN >= kThrSlots) return -1;
    g_thr[g_thrN] = (void*)p;
    const char* n = name + 8;                          // past "_THRASH_"
    size_t l = strcspn(n, "@"); if (l > sizeof g_slotName[0] - 1) l = sizeof g_slotName[0] - 1;
    memcpy(g_slotName[g_thrN], n, l); g_slotName[g_thrN][l] = 0;
    return g_thrN++;
}

// THRASH_setstate(state, value): counted, with the ones that repeat the
// value the game gave that state last, and timed per state.
static int g_sSetState, g_sSetTexture, g_sLock, g_sUnlock, g_sTUpdate, g_sTAlloc;
static DWORD g_ssVal[8 * 512]; static bool g_ssOk[8 * 512];
static unsigned long long g_ssTicks[8 * 512]; static unsigned g_ssCalls[8 * 512];
static DWORD WINAPI PSetState(DWORD st, DWORD v) {
    P.setstate++;
    DWORD hi = st >> 16, lo = st & 0xFFFF, k = hi < 8 && lo < 512 ? hi * 512 + lo : 0xFFFFFFFF;
    if (k != 0xFFFFFFFF) {
        if (g_ssOk[k] && g_ssVal[k] == v) P.setstateSame++;
        g_ssOk[k] = true; g_ssVal[k] = v;
    }
    unsigned long long t = Tsc();
    ThrIn(); DWORD r = ((F2)g_thr[g_sSetState])(st, v); ThrOut(g_sSetState);
    if (k != 0xFFFFFFFF) { g_ssTicks[k] += Tsc() - t; g_ssCalls[k]++; }
    return r;
}
static DWORD WINAPI PSetTexture(DWORD t) { P.settexture++; ThrIn(); DWORD r = ((F1)g_thr[g_sSetTexture])(t); ThrOut(g_sSetTexture); return r; }
static DWORD WINAPI PLock() { P.locks++; ThrIn(); DWORD r = ((F0)g_thr[g_sLock])(); ThrOut(g_sLock); return r; }
static DWORD WINAPI PUnlock(DWORD a) { ThrIn(); DWORD r = ((F1)g_thr[g_sUnlock])(a); ThrOut(g_sUnlock); return r; }
static DWORD WINAPI PTUpdate(DWORD a, DWORD b, DWORD c) { P.tupdates++; ThrIn(); DWORD r = ((F3)g_thr[g_sTUpdate])(a, b, c); ThrOut(g_sTUpdate); return r; }
static DWORD WINAPI PTAlloc(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e) { P.tallocs++; ThrIn(); DWORD r = ((F5)g_thr[g_sTAlloc])(a, b, c, d, e); ThrOut(g_sTAlloc); return r; }

FARPROC PerfWrapThrash(const char* name, FARPROC p) {
    if (!g_prof || !p) return p;
    if (strncmp(name, "_THRASH_", 8) || !strcmp(name, "_THRASH_pageflip@0") || !strcmp(name, "_THRASH_setvideomode@12")) return p;
    struct S { const char* n; int* slot; void* wr; };
    static const S kSpecial[] = {
        { "_THRASH_setstate@8",     &g_sSetState,   (void*)&PSetState },
        { "_THRASH_settexture@4",   &g_sSetTexture, (void*)&PSetTexture },
        { "_THRASH_lockwindow@0",   &g_sLock,       (void*)&PLock },
        { "_THRASH_unlockwindow@4", &g_sUnlock,     (void*)&PUnlock },
        { "_THRASH_tupdate@12",     &g_sTUpdate,    (void*)&PTUpdate },
        { "_THRASH_talloc@20",      &g_sTAlloc,     (void*)&PTAlloc },
    };
    const char* at = strrchr(name, '@');
    int args = at ? atoi(at + 1) / 4 : -1;
    if (args < 0 || args > 5) return p;
    int i = SlotFor(name, p);
    if (i < 0) return p;
    for (const S& s : kSpecial) if (!strcmp(name, s.n)) { *s.slot = i; return (FARPROC)s.wr; }
    return (FARPROC)g_thrWrap[args][i];
}

// ---- the sampling thread ---------------------------------------------------------
static HANDLE g_mainThread = nullptr;
static DWORD g_exeEnd = 0;
static const int kBlocks = 0x4000;                   // 256-byte blocks: 4 MB
static volatile LONG g_exeHits[kBlocks], g_dxHits[0x800];
static LONG g_exePrev[kBlocks], g_dxPrev[0x800];
struct Mod { DWORD base; volatile LONG hits; LONG prev; };
static Mod g_mods[32]; static volatile LONG g_modN = 0;
static volatile LONG g_otherHits = 0, g_samples = 0; static LONG g_otherPrev = 0, g_samplesPrev = 0;

static void Sample(DWORD eip) {
    InterlockedIncrement(&g_samples);
    if (eip >= 0x400000 && eip < g_exeEnd) {
        DWORD k = (eip - 0x400000) >> 8;
        if (k < (DWORD)kBlocks) g_exeHits[k]++;
        return;
    }
    if (g_dxBase && eip >= g_dxBase && eip < g_dxBase + 0x80000) g_dxHits[(eip - g_dxBase) >> 8]++;
    MEMORY_BASIC_INFORMATION mi;
    DWORD base = VirtualQuery((void*)eip, &mi, sizeof mi) && mi.Type == MEM_IMAGE ? (DWORD)mi.AllocationBase : 0;
    if (!base) { g_otherHits++; return; }
    LONG n = g_modN;
    for (LONG i = 0; i < n; i++) if (g_mods[i].base == base) { g_mods[i].hits++; return; }
    if (n < 32) { g_mods[n].base = base; g_mods[n].hits = 1; g_modN = n + 1; }
    else g_otherHits++;
}
static DWORD WINAPI SamplerThread(void*) {
    // Above the game's threads, so that on one core it still wakes while the
    // main thread is busy, not only when it waits.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    timeBeginPeriod(1);
    CONTEXT c;
    for (;;) {
        Sleep(1);
        HANDLE t = g_mainThread;
        if (!t) continue;
        if (SuspendThread(t) == (DWORD)-1) continue;
        c.ContextFlags = CONTEXT_CONTROL;
        bool ok = GetThreadContext(t, &c);
        ResumeThread(t);
        if (ok) Sample(c.Eip);
    }
    return 0;
}

static void SampleReport() {
    LONG total = g_samples - g_samplesPrev; g_samplesPrev += total;
    if (total <= 0) return;
    char line[1024]; int n = 0;
    LONG exe = 0, dx = 0;
    for (int i = 0; i < kBlocks; i++) exe += g_exeHits[i] - g_exePrev[i];
    n += snprintf(line + n, sizeof line - n, "profile: main thread, %ld samples: exe %.1f%%", (long)total, 100.0 * exe / total);
    LONG mods = g_modN;
    for (LONG i = 0; i < mods; i++) {
        LONG d = g_mods[i].hits - g_mods[i].prev; g_mods[i].prev += d;
        if (d * 200 < total) continue;                     // under 0.5%
        char fn[MAX_PATH] = "?"; GetModuleFileNameA((HMODULE)g_mods[i].base, fn, MAX_PATH);
        const char* s = strrchr(fn, '\\'); s = s ? s + 1 : fn;
        if (g_mods[i].base == g_dxBase) dx = d;
        if (n < (int)sizeof line - 64) n += snprintf(line + n, sizeof line - n, ", %s %.1f%%", s, 100.0 * d / total);
    }
    LONG other = g_otherHits - g_otherPrev; g_otherPrev += other;
    if (other) n += snprintf(line + n, sizeof line - n, ", other %.1f%%", 100.0 * other / total);
    LogfAsync("%s\n", line);
    // The busiest blocks of the exe and of dx7z.dll.
    struct Top { DWORD a; LONG h; } top[16] = {};
    auto Add = [&](DWORD a, LONG h) {
        if (h <= top[15].h) return;
        int k = 15; while (k > 0 && top[k - 1].h < h) { top[k] = top[k - 1]; k--; }
        top[k] = { a, h };
    };
    for (int i = 0; i < kBlocks; i++) { LONG d = g_exeHits[i] - g_exePrev[i]; g_exePrev[i] += d; if (d) Add(0x400000 + (i << 8), d); }
    for (int i = 0; i < 0x800; i++) { LONG d = g_dxHits[i] - g_dxPrev[i]; g_dxPrev[i] += d; if (d && dx) Add(0x80000000u | (i << 8), d); }
    n = snprintf(line, sizeof line, "profile: busiest 256-byte blocks:");
    for (int k = 0; k < 16 && top[k].h; k++) {
        if (n >= (int)sizeof line - 48) break;
        if (top[k].a & 0x80000000u) n += snprintf(line + n, sizeof line - n, " dx7z+0x%lX %.1f%%,", (unsigned long)(top[k].a & 0x7FFFFFFF), 100.0 * top[k].h / total);
        else n += snprintf(line + n, sizeof line - n, " 0x%lX %.1f%%,", (unsigned long)top[k].a, 100.0 * top[k].h / total);
    }
    if (n > 0 && line[n - 1] == ',') line[n - 1] = 0;
    LogfAsync("%s\n", line);
}

// ---- the report, once a frame at the page flip -------------------------------------
static LONGLONG g_winQ = 0; static unsigned long long g_winT = 0, g_flipT0 = 0;
void PerfFlipBegin() {
    if (!g_prof) return;
    if (!g_mainThread)
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_mainThread,
                        THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    P.frames++;
    LONGLONG q = Qpc(); unsigned long long t = Tsc();
    if (!g_winQ) { g_winQ = q; g_winT = t; memset(&P, 0, sizeof P); }
    int every = g_cfg.logEverySeconds > 0 ? g_cfg.logEverySeconds : 5;
    if (q - g_winQ >= (LONGLONG)every * g_qpf.QuadPart && P.frames > 1) {
        double sec = (double)(q - g_winQ) / (double)g_qpf.QuadPart;
        double tpms = (double)(t - g_winT) / (sec * 1000.0);          // TSC ticks per ms
        double f = P.frames;
        auto ms = [&](unsigned long long v) { return (double)v / tpms / f; };
        double frame = sec * 1000.0 / f;
        double rest = frame - ms(P.sim) - ms(P.render) - ms(P.flip - P.flipIn);
        LogfAsync("profile (%s): %.1f fps, a frame %.2f ms: simulation %.2f ms (%.2f steps), race drawing %.2f ms "
                  "(the game's own %.2f, the renderer %.2f, of which Direct3D %.2f), page flip %.2f ms (with vsync's wait), the rest %.2f ms\n",
                  P.renders ? "race" : "menus", f / sec, frame, ms(P.sim), P.steps / f, ms(P.render),
                  ms(P.render) - ms(P.thrIn) - ms(P.flipIn), ms(P.thrIn), ms(P.devIn), ms(P.flip), rest);
        LogfAsync("profile: outside the race drawing: renderer %.2f ms, Direct3D %.2f ms\n",
                  ms(P.thr - P.thrIn), ms(P.dev - P.devIn));
        LogfAsync("profile: per frame %.0f draws (%.0f vertices each, %.0f full batches), render states %.0f "
                  "(%.0f already set, %.0f skipped), stage states %.0f (%.0f already set, %.0f skipped), textures %.0f "
                  "(%.0f already set)\n",
                  P.draws / f, P.draws ? (double)P.verts / P.draws : 0.0, P.full / f, P.rs / f, P.rsSame / f, P.rsSkip / f,
                  P.tss / f, P.tssSame / f, P.tssSkip / f, P.tex / f, P.texSame / f);
        LogfAsync("profile: per frame in the renderer: setstate %.0f (%.0f repeated), settexture %.0f, its own state "
                  "calls %.0f (%.0f skipped), screen locks %.1f, texture updates %.1f, new textures %.1f\n",
                  P.setstate / f, P.setstateSame / f, P.settexture / f, P.dxStates / f, P.dxSkip / f,
                  P.locks / f, P.tupdates / f, P.tallocs / f);
        // The busiest exports, states and device methods: ms and calls per frame.
        struct Top { int i; unsigned long long t; };
        auto Pick = [](const unsigned long long* tk, int n, Top* top, int k) {
            for (int j = 0; j < k; j++) top[j] = { -1, 0 };
            for (int i = 0; i < n; i++) {
                if (tk[i] <= top[k - 1].t) continue;
                int j = k - 1; while (j > 0 && top[j - 1].t < tk[i]) { top[j] = top[j - 1]; j--; }
                top[j] = { i, tk[i] };
            }
        };
        char line[480]; int n; Top top[10];
        Pick(g_slotTicks, kThrSlots, top, 10);
        n = snprintf(line, sizeof line, "profile: renderer exports (ms, calls per frame):");
        for (int j = 0; j < 10 && top[j].i >= 0 && n < (int)sizeof line - 48; j++)
            n += snprintf(line + n, sizeof line - n, " %s %.2f (%.0f),", g_slotName[top[j].i], ms(top[j].t), g_slotCalls[top[j].i] / f);
        LogfAsync("%s\n", line);
        Pick(g_ssTicks, 8 * 512, top, 10);
        n = snprintf(line, sizeof line, "profile: setstate by state (ms, calls per frame):");
        for (int j = 0; j < 10 && top[j].i >= 0 && n < (int)sizeof line - 48; j++)
            n += snprintf(line + n, sizeof line - n, " 0x%X %.2f (%.0f),", (top[j].i / 512) << 16 | (top[j].i % 512),
                          ms(top[j].t), g_ssCalls[top[j].i] / f);
        LogfAsync("%s\n", line);
        Pick(g_devTicks, 49, top, 10);
        n = snprintf(line, sizeof line, "profile: Direct3D methods (ms, calls per frame):");
        for (int j = 0; j < 10 && top[j].i >= 0 && n < (int)sizeof line - 48; j++)
            n += snprintf(line + n, sizeof line - n, " %s %.2f (%.0f),", DevName(top[j].i), ms(top[j].t), g_devCalls[top[j].i] / f);
        LogfAsync("%s\n", line);
        SampleReport();
        memset(&P, 0, sizeof P);
        memset(g_slotTicks, 0, sizeof g_slotTicks); memset(g_slotCalls, 0, sizeof g_slotCalls);
        memset(g_ssTicks, 0, sizeof g_ssTicks); memset(g_ssCalls, 0, sizeof g_ssCalls);
        memset(g_devTicks, 0, sizeof g_devTicks); memset(g_devCalls, 0, sizeof g_devCalls);
        g_winQ = q; g_winT = t;
    }
    g_flipT0 = Tsc();
}
void PerfFlipEnd() {
    if (!g_prof || !g_flipT0) return;
    unsigned long long d = Tsc() - g_flipT0;
    P.flip += d; if (g_inRender) P.flipIn += d;
}

void InstallPerf() {
    if (!g_cfg.noDrawSync) Logf("noDrawSync: off (races wait for each frame when the game's DRAWSYNC is on)\n");
    else if (!Matches(kDrawSync, kDrawSyncBytes, sizeof kDrawSyncBytes))
        Logf("noDrawSync: 0x%06lX isn't as expected - left alone\n", (unsigned long)kDrawSync);
    else {
        static const BYTE skip[2] = { 0xEB, 0x0F };       // jmp 0x4680E9 (the ret)
        WriteMem(kDrawSync, skip, sizeof skip);
        Logf("noDrawSync: races don't wait for each frame to be finished\n");
    }
    g_skip = g_cfg.dx7zSkipSameState != 0;
    g_prof = g_cfg.profile != 0;
    g_profHook = g_prof || g_skip;
    FillWraps(std::make_index_sequence<kThrSlots>());
    if (!g_prof) return;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(0x400000 + ((IMAGE_DOS_HEADER*)0x400000)->e_lfanew);
    g_exeEnd = 0x400000 + nt->OptionalHeader.SizeOfImage;
    StartModThread(SamplerThread);
    Logf("profile: on (every %d s)%s\n", g_cfg.logEverySeconds > 0 ? g_cfg.logEverySeconds : 5,
         g_cfg.interpolate ? "" : " - with interpolate=0 the simulation and the race drawing aren't timed");
}
