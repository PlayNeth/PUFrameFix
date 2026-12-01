// PUFrameFix.asi
// Portable install for Need for Speed: Porsche Unleashed (PC).
//
// Supported exe: the 3.50 patch's game, unprotected (PE timestamp 0x393C2E8F,
// image base 0x400000). Every patch site is byte-checked first; on any other
// exe the ASI does nothing.
//
// What this ASI does:
//  - portableInstall: the game reads install.txt (0x4B6FF0, called from
//    0x4A5496) from the folder it was started in, or from the CD. Each line is
//    a 3-character prefix and a folder: line 1 the language, line 2 "local",
//    then the folders the game's data lives in (".\gamedata\track\" and so
//    on), which every data load puts in front of its file name. With no file
//    the game dereferences a null pointer and crashes before its window. The
//    table it fills (60 line pointers at 0x65B2A0, the file's buffer at
//    [0x65B29C]) is filled by the mod instead: from install.txt in the game's
//    folder, or from the full install's own list when there's none. The
//    working folder is set to the game's folder at startup, since the paths
//    are relative to it.
//  - portableRegistry: the game keeps its settings under
//    HKLM\SOFTWARE\Electronic Arts\Need for Speed - Porsche (or "Porsche
//    Unleashed", "Porsche 2000"), opened with full access. Without the
//    installer's key, or on Windows without administrator rights, it gets no
//    settings at all. The registry calls for that key are answered from
//    PUFrameFix.ini's [Registry] section instead; a value that's missing
//    there is taken from the Windows registry once if it has it, otherwise
//    the game writes its default, which lands in the ini.
#include <windows.h>
#include <intrin.h>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include "src/fetxt.h"

// ---- config, log -----------------------------------------------------------
static char g_dir[MAX_PATH];      // the game's folder, with a closing backslash
static char g_iniPath[MAX_PATH];
static FILE* g_log = nullptr;

struct Config {
    int portableInstall = 1;
    int portableRegistry = 1;
    int logToFile = 1;
    int fixHardwareDetection = 1;
    int alternatePixelCenter = 1;
} g_cfg;

static void Logf(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fflush(g_log);
}

static int IniInt(const char* key, int def) {
    char buf[32];
    GetPrivateProfileStringA("PUFrameFix", key, "", buf, sizeof buf, g_iniPath);
    if (!buf[0]) {
        char v[16]; snprintf(v, sizeof v, "%d", def);
        WritePrivateProfileStringA("PUFrameFix", key, v, g_iniPath);
        return def;
    }
    return atoi(buf);
}

// ---- patching --------------------------------------------------------------
static bool Matches(DWORD addr, const BYTE* bytes, size_t n) {
    if (IsBadReadPtr((void*)addr, n)) return false;
    return memcmp((void*)addr, bytes, n) == 0;
}
static void WriteMem(DWORD addr, const void* data, size_t n) {
    DWORD old;
    VirtualProtect((void*)addr, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy((void*)addr, data, n);
    VirtualProtect((void*)addr, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)addr, n);
}
static void WriteJmp(DWORD at, void* to) {
    BYTE j[5] = { 0xE9 };
    *(DWORD*)(j + 1) = (DWORD)to - (at + 5);
    WriteMem(at, j, 5);
}

// ---- install.txt -----------------------------------------------------------
static const DWORD kInstallLoad = 0x4B6FF0;       // the game's install.txt reader
static const BYTE  kInstallLoadBytes[] = { 0x56, 0x57, 0x6A, 0x00, 0x68, 0x08, 0x6F, 0x5D, 0x00, 0xE8 };
static char** const g_installLines = (char**)0x65B2A0;   // 60 pointers
static void** const g_installBuf = (void**)0x65B29C;     // freed at shutdown (0x4B7070) when set
static const int kInstallLines = 60;

// The full install's own list (written by the installer for a full install).
static const char kDefaultInstall[] =
    "4nnenglish\r\n" "4nnlocal\r\n"
    "0nn.\\gamedata\\simulation\\ai\\\r\n" "0nn.\\gamedata\\simulation\\cardata\\\r\n"
    "0nn.\\gamedata\\simulation\\aicardata\\\r\n" "0nn.\\gamedata\\simulation\\aicardata\\work\\\r\n"
    "0nn.\\gamedata\\track\\\r\n" "0nn.\\gamedata\\tmptrk\\\r\n" "0nn.\\gamedata\\track\\data\\\r\n"
    "0nn.\\gamedata\\track\\tutor\\\r\n" "0nn.\\gamedata\\track\\curve\\\r\n" "0nn.\\gamedata\\track\\curve\\work\\\r\n"
    "0nn.\\gamedata\\track\\best\\\r\n" "0nn.\\gamedata\\track\\best\\work\\\r\n"
    "0nn.\\gamedata\\track\\aibest\\\r\n" "0nn.\\gamedata\\track\\aibest\\work\\\r\n"
    "0nn.\\gamedata\\track\\racer\\\r\n" "0nn.\\gamedata\\track\\racer\\work\\\r\n"
    "0nn.\\gamedata\\track\\traffic\\\r\n" "0nn.\\gamedata\\track\\traffic\\work\\\r\n"
    "0nn.\\gamedata\\track\\profile\\\r\n" "0nn.\\gamedata\\track\\profile\\work\\\r\n"
    "0nn.\\gamedata\\track\\cops\\\r\n" "0nn.\\gamedata\\track\\cops\\work\\\r\n"
    "0nn.\\gamedata\\carmodel\\\r\n" "0nn.\\drivers\\\r\n" "0nn.\\drivers\\\r\n"
    "0nn.\\gamedata\\render\\\r\n" "0nn.\\gamedata\\dashhud\\\r\n" "0nn.\\gamedata\\music\\\r\n"
    "0nn.\\gamedata\\sounds\\\r\n" "0nn.\\gamedata\\speech\\\r\n" "0nn.\\gamedata\\prefs\\\r\n"
    "0nn.\\gamedata\\force\\\r\n" "0nn.\\\r\n" "0nn.\\FeData\\movies\\\r\n"
    "0nn.\\FEData\\controls\\\r\n" "0nn.\\FEData\\art\\\r\n" "0nn.\\FEData\\showcase\\\r\n"
    "0nn.\\FEData\\chron\\\r\n" "0nn.\\FEData\\locale\\\r\n" "0nn.\\FEData\\layouts\\\r\n"
    "0nn.\\FEData\\data\\\r\n" "0nn.\\FEData\\models\\\r\n" "0nn.\\FEData\\trackart\\\r\n"
    "0nn.\\FEData\\factory\\\r\n" "0nn.\\gamedata\\oldtrack\\\r\n" "0nn.\\gamedata\\oldtrack\\data\\\r\n"
    "0nn.\\SaveData\\\r\n";

static char* g_installText = nullptr;             // kept for the whole run

// Same table as the game's reader: each line's text after its first 3
// characters, the line ends cut off.
static void __cdecl InstallLoad() {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sinstall.txt", g_dir);
    size_t n = 0;
    if (FILE* f = fopen(path, "rb")) {
        fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz < 0x100000) {
            g_installText = (char*)calloc((size_t)sz + 1, 1);
            if (g_installText) n = fread(g_installText, 1, (size_t)sz, f);
        }
        fclose(f);
    }
    if (g_installText && n) Logf("install: %s (%u bytes)\n", path, (unsigned)n);
    else {
        free(g_installText);
        n = sizeof kDefaultInstall - 1;
        g_installText = (char*)malloc(n + 1);
        if (!g_installText) return;
        memcpy(g_installText, kDefaultInstall, n + 1);
        Logf("install: no install.txt in %s - the full install's list is used\n", g_dir);
    }
    g_installText[n] = 0;
    memset(g_installLines, 0, kInstallLines * sizeof(char*));
    *g_installBuf = nullptr;                      // ours: the game mustn't free it
    char* p = g_installText; char* end = g_installText + n;
    int count = 0;
    while (p < end && count < kInstallLines) {
        char* eol = p;
        while (eol < end && *eol != '\r' && *eol != '\n') eol++;
        char* next = eol;
        while (next < end && (*next == '\r' || *next == '\n')) next++;
        *eol = 0;
        g_installLines[count++] = (eol - p >= 3) ? p + 3 : eol;
        p = next;
    }
    Logf("install: %d lines\n", count);
}

// fe.txt: the game's startup settings (FE, the front end on; DRIVER, the
// renderer; GAMMACORRECTION, the controls...), read from the game's folder
// (0x4B6660 -> 0x4B5EE0) and written back as fe_out.txt. With none, every
// setting is 0 or empty: no menus (the game goes straight to a race on an
// unnamed track), no renderer, gamma 0. A missing one is written from the full
// install's, once, like the installer would.
static void EnsureFeTxt() {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%sfe.txt", g_dir);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) { Logf("fe.txt: %s\n", path); return; }
    FILE* f = fopen(path, "wb");
    if (!f) { Logf("fe.txt: none in %s, and it couldn't be written\n", g_dir); return; }
    size_t n = fwrite(kDefaultFeTxt, 1, sizeof kDefaultFeTxt, f);
    fclose(f);
    Logf("fe.txt: none in %s - the full install's written (%u bytes)\n", g_dir, (unsigned)n);
}

// ---- registry --------------------------------------------------------------
// The game's key, answered from the ini. HKEY values the game only passes back.
static const HKEY kFakeKey = (HKEY)(ULONG_PTR)0x7E550001;
static const char* const kGameKeys[] = {
    "SOFTWARE\\Electronic Arts\\Need for Speed - Porsche",   // also matches the two longer names
};
static char g_realKeyPath[MAX_PATH];             // the subkey the game asked for, for the one-time lookup

typedef LONG (WINAPI *TRegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LONG (WINAPI *TRegOpenKeyA)(HKEY, LPCSTR, PHKEY);
typedef LONG (WINAPI *TRegCreateKeyA)(HKEY, LPCSTR, PHKEY);
typedef LONG (WINAPI *TRegCloseKey)(HKEY);
typedef LONG (WINAPI *TRegFlushKey)(HKEY);
typedef LONG (WINAPI *TRegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG (WINAPI *TRegSetValueExA)(HKEY, LPCSTR, DWORD, DWORD, const BYTE*, DWORD);
static TRegOpenKeyExA    o_RegOpenKeyExA;
static TRegOpenKeyA      o_RegOpenKeyA;
static TRegCreateKeyA    o_RegCreateKeyA;
static TRegCloseKey      o_RegCloseKey;
static TRegFlushKey      o_RegFlushKey;
static TRegQueryValueExA o_RegQueryValueExA;
static TRegSetValueExA   o_RegSetValueExA;

static bool IsGameKey(HKEY root, LPCSTR sub) {
    if (root != HKEY_LOCAL_MACHINE || !sub) return false;
    for (const char* k : kGameKeys)
        if (!_strnicmp(sub, k, strlen(k))) return true;
    return false;
}
static LONG OpenGameKey(LPCSTR sub, PHKEY out) {
    if (!out) return ERROR_INVALID_PARAMETER;
    *out = kFakeKey;
    snprintf(g_realKeyPath, sizeof g_realKeyPath, "%s", sub);
    static int logged = 0;
    if (logged < 4) { logged++; Logf("registry: HKLM\\%s answered from the ini\n", sub); }
    return ERROR_SUCCESS;
}
static LONG WINAPI HkRegOpenKeyExA(HKEY k, LPCSTR sub, DWORD o, REGSAM sam, PHKEY out) {
    if (IsGameKey(k, sub)) return OpenGameKey(sub, out);
    return o_RegOpenKeyExA(k, sub, o, sam, out);
}
static LONG WINAPI HkRegOpenKeyA(HKEY k, LPCSTR sub, PHKEY out) {
    if (IsGameKey(k, sub)) return OpenGameKey(sub, out);
    return o_RegOpenKeyA(k, sub, out);
}
static LONG WINAPI HkRegCreateKeyA(HKEY k, LPCSTR sub, PHKEY out) {
    if (IsGameKey(k, sub)) return OpenGameKey(sub, out);
    return o_RegCreateKeyA(k, sub, out);
}
static LONG WINAPI HkRegCloseKey(HKEY k) {
    if (k == kFakeKey) return ERROR_SUCCESS;
    return o_RegCloseKey(k);
}
static LONG WINAPI HkRegFlushKey(HKEY k) {
    if (k == kFakeKey) return ERROR_SUCCESS;
    return o_RegFlushKey(k);
}

// In the ini a DWORD is written "dword:N"; anything else is a string.
static bool IniValue(const char* name, char* buf, DWORD cap) {
    const char* kMissing = "\x01";
    GetPrivateProfileStringA("Registry", name, kMissing, buf, cap, g_iniPath);
    return strcmp(buf, kMissing) != 0;
}
static void IniStore(const char* name, DWORD type, const BYTE* data, DWORD size) {
    char v[300];
    if (type == REG_DWORD && size >= 4) snprintf(v, sizeof v, "dword:%lu", (unsigned long)*(const DWORD*)data);
    else {
        DWORD n = size < sizeof v - 1 ? size : (DWORD)sizeof v - 1;
        memcpy(v, data, n); v[n] = 0;
    }
    WritePrivateProfileStringA("Registry", name, v, g_iniPath);
}
// A value the ini doesn't have yet, from the installer's key if there is one.
static bool FromWindowsRegistry(const char* name) {
    HKEY k;
    if (o_RegOpenKeyExA(HKEY_LOCAL_MACHINE, g_realKeyPath, 0, KEY_READ, &k) != ERROR_SUCCESS) return false;
    BYTE data[300]; DWORD type = 0, size = sizeof data - 1;
    LONG r = o_RegQueryValueExA(k, name, nullptr, &type, data, &size);
    o_RegCloseKey(k);
    if (r != ERROR_SUCCESS || (type != REG_SZ && type != REG_DWORD)) return false;
    IniStore(name, type, data, size);
    Logf("registry: %s taken from the Windows registry\n", name);
    return true;
}
static LONG WINAPI HkRegQueryValueExA(HKEY k, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size) {
    if (k != kFakeKey) return o_RegQueryValueExA(k, name, res, type, data, size);
    if (!name) return ERROR_FILE_NOT_FOUND;
    char v[300];
    if (!IniValue(name, v, sizeof v) && !(FromWindowsRegistry(name) && IniValue(name, v, sizeof v))) {
        Logf("registry: %s - not set yet\n", name);
        return ERROR_FILE_NOT_FOUND;
    }
    Logf("registry: %s = %s\n", name, v);
    DWORD t, n; BYTE out[300];
    if (!_strnicmp(v, "dword:", 6)) { t = REG_DWORD; *(DWORD*)out = strtoul(v + 6, nullptr, 0); n = 4; }
    else { t = REG_SZ; n = (DWORD)strlen(v) + 1; memcpy(out, v, n); }
    if (type) *type = t;
    if (!size) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    if (!data) { *size = n; return ERROR_SUCCESS; }
    if (*size < n) { *size = n; return ERROR_MORE_DATA; }
    memcpy(data, out, n); *size = n;
    return ERROR_SUCCESS;
}
static LONG WINAPI HkRegSetValueExA(HKEY k, LPCSTR name, DWORD res, DWORD type, const BYTE* data, DWORD size) {
    if (k != kFakeKey) return o_RegSetValueExA(k, name, res, type, data, size);
    if (!name || !data) return ERROR_INVALID_PARAMETER;
    if (type != REG_SZ && type != REG_DWORD) return ERROR_INVALID_PARAMETER;
    IniStore(name, type, data, size);
    if (type == REG_DWORD) Logf("registry: %s set to %lu\n", name, (unsigned long)*(const DWORD*)data);
    else Logf("registry: %s set to \"%.*s\"\n", name, (int)size, (const char*)data);
    return ERROR_SUCCESS;
}

// The exe's import slots for ADVAPI32 (0x5B2000...).
struct IatHook { DWORD slot; void* hook; void** orig; const char* name; };
static IatHook g_regHooks[] = {
    { 0x5B2000, (void*)&HkRegCreateKeyA,    (void**)&o_RegCreateKeyA,    "RegCreateKeyA" },
    { 0x5B2004, (void*)&HkRegFlushKey,      (void**)&o_RegFlushKey,      "RegFlushKey" },
    { 0x5B2008, (void*)&HkRegOpenKeyExA,    (void**)&o_RegOpenKeyExA,    "RegOpenKeyExA" },
    { 0x5B200C, (void*)&HkRegCloseKey,      (void**)&o_RegCloseKey,      "RegCloseKey" },
    { 0x5B2010, (void*)&HkRegOpenKeyA,      (void**)&o_RegOpenKeyA,      "RegOpenKeyA" },
    { 0x5B2014, (void*)&HkRegQueryValueExA, (void**)&o_RegQueryValueExA, "RegQueryValueExA" },
    { 0x5B2018, (void*)&HkRegSetValueExA,   (void**)&o_RegSetValueExA,   "RegSetValueExA" },
};
static bool HookRegistry() {
    // each slot must already hold a resolved function (the exe check has
    // already confirmed the import table's layout)
    for (auto& h : g_regHooks) {
        if (IsBadReadPtr((void*)h.slot, 4) || !*(void**)h.slot) {
            Logf("registry: import slot 0x%06lX (%s) isn't resolved - left alone\n", (unsigned long)h.slot, h.name);
            return false;
        }
    }
    for (auto& h : g_regHooks) {
        *h.orig = *(void**)h.slot;
        WriteMem(h.slot, &h.hook, 4);
    }
    return true;
}

// ---- renderer choice -----------------------------------------------------------
// The 3D setup (0x467460, set3d.c) takes the renderer from the DRIVER setting
// (0x657A38, from fe.txt): "registry" reads Thrash Driver and Thrash
// Resolution from the registry, anything else is the driver's file name
// itself. The file loaded is drivers\ + the name + "z" (.dll), with "7"
// before the "z" for "dx" (the game's default, so dx7z.dll: Direct3D 7).
// With no DRIVER line it's empty, and the game fails with "Could not load
// .\drivers\". An empty DRIVER is made "registry" (at 0x4674AB, where the
// setup copies it), so the renderer comes from the ini.
static const DWORD kDriverCopy = 0x4674AB;        // mov edi, 0x657A38
static const BYTE  kDriverCopyBytes[] = { 0xBF, 0x38, 0x7A, 0x65, 0x00 };
static char* const g_driverSetting = (char*)0x657A38;
extern "C" void __cdecl DriverDefault() {
    if (!g_driverSetting[0]) {
        strcpy(g_driverSetting, "registry");
        Logf("renderer: no DRIVER setting - taken from the registry settings\n");
    } else Logf("renderer: DRIVER is \"%s\"\n", g_driverSetting);
}
extern "C" void DriverStub();
asm(".globl _DriverStub\n"
    "_DriverStub:\n"
    "    pushal\n"
    "    call _DriverDefault\n"
    "    popal\n"
    "    mov $0x657A38, %edi\n"
    "    ret\n");
static void WriteCall(DWORD at, void* to) {
    BYTE c[5] = { 0xE8 };
    *(DWORD*)(c + 1) = (DWORD)to - (at + 5);
    WriteMem(at, c, 5);
}

// ---- hardware detection ---------------------------------------------------------
// The game picks its default settings from the CPU's speed and the memory
// size (audio quality at 0x44E580: high from 450 MHz and 64 MB; textures and
// detail from the same values), and both overflow on today's PCs:
//  - The speed (0x555BC0 -> 0x555FA0 with a performance counter) is the TSC
//    count over a fifth of a second times 5, in 32 bits, kept in hertz as a
//    signed int ([0x5CE908], via 0x555A10's rounding). Above 2.147 GHz it's
//    negative, so every "fast enough" check fails. 0x555FA0 is replaced by a
//    64-bit measurement, capped at 2 GHz (kept below what the rounding's
//    signed arithmetic can take).
//  - The memory sizes come from GlobalMemoryStatus (0x53C3B0...), read as
//    signed: each one is capped at 2 GB - 1.
// [0x5CE908] also converts TSC counts to time in one place (0x438DD9...), so
// with the cap those times are off by the real clock / 2 GHz there (they were
// meaningless before).
static const DWORD kCpuMeasure = 0x555FA0;
static const BYTE  kCpuMeasureBytes[] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x38, 0x53, 0x56 };
static const unsigned long long kCpuCap = 2000000000ULL;
// The game measures again every time it rechecks the hardware (several
// times a session), so the first result is kept.
static int __cdecl MeasureCpu() {
    static int cached = 0;
    if (cached) return cached;
    LARGE_INTEGER f, a, b;
    if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return cached = (int)kCpuCap;
    HANDLE th = GetCurrentThread();
    DWORD_PTR old = SetThreadAffinityMask(th, 1);   // one core's TSC
    QueryPerformanceCounter(&a);
    unsigned long long t0 = __builtin_ia32_rdtsc();
    Sleep(50);
    QueryPerformanceCounter(&b);
    unsigned long long t1 = __builtin_ia32_rdtsc();
    if (old) SetThreadAffinityMask(th, old);
    double secs = (double)(b.QuadPart - a.QuadPart) / (double)f.QuadPart;
    unsigned long long hz = secs > 0 ? (unsigned long long)((double)(t1 - t0) / secs) : kCpuCap;
    unsigned long long reported = hz > kCpuCap ? kCpuCap : hz;
    Logf("hardware: CPU %llu MHz, reported to the game as %llu MHz\n", hz / 1000000, reported / 1000000);
    cached = (int)reported;
    return cached;
}

typedef VOID (WINAPI *TGlobalMemoryStatus)(LPMEMORYSTATUS);
static TGlobalMemoryStatus o_GlobalMemoryStatus;
static VOID WINAPI HkGlobalMemoryStatus(LPMEMORYSTATUS ms) {
    o_GlobalMemoryStatus(ms);
    MEMORYSTATUSEX ex{}; ex.dwLength = sizeof ex;
    const SIZE_T cap = 0x7FFFFFFF;
    if (GlobalMemoryStatusEx(&ex)) {
        auto c = [&](DWORDLONG v) { return (SIZE_T)(v > cap ? cap : v); };
        ms->dwTotalPhys = c(ex.ullTotalPhys);         ms->dwAvailPhys = c(ex.ullAvailPhys);
        ms->dwTotalPageFile = c(ex.ullTotalPageFile); ms->dwAvailPageFile = c(ex.ullAvailPageFile);
        ms->dwTotalVirtual = c(ex.ullTotalVirtual);   ms->dwAvailVirtual = c(ex.ullAvailVirtual);
    } else {
        SIZE_T* f[] = { &ms->dwTotalPhys, &ms->dwAvailPhys, &ms->dwTotalPageFile, &ms->dwAvailPageFile, &ms->dwTotalVirtual, &ms->dwAvailVirtual };
        for (SIZE_T* p : f) if (*p > cap) *p = cap;
    }
    static bool logged = false;
    if (!logged) { logged = true; Logf("hardware: memory %lu MB as the game sees it\n", (unsigned long)(ms->dwTotalPhys >> 20)); }
}
static void FixHardwareDetection() {
    if (Matches(kCpuMeasure, kCpuMeasureBytes, sizeof kCpuMeasureBytes)) WriteJmp(kCpuMeasure, (void*)&MeasureCpu);
    else Logf("hardware: 0x%06lX isn't as expected - CPU speed left to the game\n", (unsigned long)kCpuMeasure);
    const DWORD slot = 0x5B2140;                   // the exe's GlobalMemoryStatus import
    if (!IsBadReadPtr((void*)slot, 4) && *(void**)slot) {
        o_GlobalMemoryStatus = *(TGlobalMemoryStatus*)slot;
        void* h = (void*)&HkGlobalMemoryStatus;
        WriteMem(slot, &h, 4);
    } else Logf("hardware: GlobalMemoryStatus import not found\n");
}

// ---- alternatePixelCenter --------------------------------------------------------
// Direct3D takes a pixel's centre to be at whole coordinates, where the game's
// 2D pictures are laid out for pixels that start there, so they come out
// blurred and a texel off. Every vertex on its way to the Direct3D driver
// (dx7z.dll, the 3.50 one: PE timestamp 951969132) is moved half a pixel up
// and left. The draw calls are wrapped when the game looks them up
// (GetProcAddress, from THRASH_opendll 0x575033). The driver's calls:
//  - drawpoint(v), drawline(a, b), drawtri(a, b, c), drawquad(a, b, c, d),
//    drawsprite(a, b): pointers to single vertices;
//  - the @12 strips and meshes (count, vertices, indices): 32-bit indices
//    into the vertex array, count+2 of them for a strip or fan, count+1 for a
//    line strip, 3/4/2/1 per triangle/quad/line/point, 2 per sprite.
// A vertex is [0x6001810C] bytes in the driver (32, or 40 with two texture
// coordinates; sprites always 32), x and y its first two floats. The game's
// own vertices are never changed: shifted copies are passed instead.
static const DWORD kDx7zTimestamp = 951969132;
static const DWORD kDx7zStrideRva = 0x1810C;
static volatile int* g_vtxStride = nullptr;       // the driver's current vertex size
static bool g_apc = false;
typedef void (WINAPI *TV1)(void*);
typedef void (WINAPI *TV2)(void*, void*);
typedef void (WINAPI *TV3)(void*, void*, void*);
typedef void (WINAPI *TV4)(void*, void*, void*, void*);
typedef void (WINAPI *TIdx)(int, void*, const DWORD*);
static TV1 o_Point; static TV2 o_Line, o_Sprite; static TV3 o_Tri; static TV4 o_Quad;
static TIdx o_Strip, o_Fan, o_TriM, o_QuadM, o_LStrip, o_LineM, o_PointM, o_SpriteM;

// Test builds: every call site that draws through the wrappers is counted,
// with one of its vertices, and listed in the log at exit (to tell the HUD's
// draws from the rest).
struct Site { DWORD ret, up[4]; const char* kind; unsigned n; DWORD first, last; float v[6]; };
static Site g_sites[512]; static int g_nSites = 0;
// The game's return addresses further up the stack (values in its code that
// follow a call instruction), to tell apart the callers of a shared helper.
static int StackCallers(const DWORD* sp, DWORD* out, int max) {
    int n = 0;
    const DWORD* top = (const DWORD*)__readfsdword(4);   // the thread's stack base
    for (int i = 0; i < 96 && n < max && sp + i < top; i++) {
        DWORD a = sp[i];
        if (a < 0x401006 || a >= 0x5B0000) continue;
        const BYTE* c = (const BYTE*)a;
        if (c[-5] == 0xE8 || (c[-6] == 0xFF && c[-5] == 0x15) || (c[-2] == 0xFF && (c[-1] & 0xF8) == 0xD0) ||
            (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10)) out[n++] = a;
    }
    return n;
}
static void Census(DWORD ret, const char* kind, const void* vtx, const DWORD* sp) {
    DWORD up[4] = {};
    StackCallers(sp, up, 4);
    for (int i = 0; i < g_nSites; i++) {
        Site& t = g_sites[i];
        if (t.ret == ret && t.kind == kind && !memcmp(t.up, up, sizeof up)) { t.n++; t.last = GetTickCount(); return; }
    }
    if (g_nSites >= 512) return;
    Site& t = g_sites[g_nSites++];
    t.ret = ret; t.kind = kind; t.n = 1; t.first = t.last = GetTickCount();
    memcpy(t.up, up, sizeof up);
    if (vtx && !IsBadReadPtr(vtx, 32)) {
        const float* f = (const float*)vtx;
        t.v[0] = f[0]; t.v[1] = f[1]; t.v[2] = f[2]; t.v[3] = f[3]; t.v[4] = f[6]; t.v[5] = f[7];
    }
}
static void DumpCensus() {
    if (!g_nSites) return;
    DWORD t0 = g_sites[0].first;
    Logf("draw call sites (caller, callers above it, call, count, first/last ms, one vertex x y z rhw u v):\n");
    for (int i = 0; i < g_nSites; i++) {
        const Site& t = g_sites[i];
        Logf("  0x%06lX [%06lX %06lX %06lX %06lX] %-10s %8u %7lu %7lu  %.2f %.2f %.4f %.4f  %.5f %.5f\n",
             (unsigned long)t.ret, (unsigned long)t.up[0], (unsigned long)t.up[1], (unsigned long)t.up[2], (unsigned long)t.up[3],
             t.kind, t.n, (unsigned long)(t.first - t0), (unsigned long)(t.last - t0),
             t.v[0], t.v[1], t.v[2], t.v[3], t.v[4], t.v[5]);
    }
}
#define CENSUS(kind, vtx) Census((DWORD)__builtin_return_address(0), kind, vtx, (const DWORD*)__builtin_frame_address(0) + 2)
static inline int Stride() {
    int s = g_vtxStride ? *g_vtxStride : 32;
    return s == 32 || s == 40 ? s : 32;
}
static inline void Shift(BYTE* v) { ((float*)v)[0] -= 0.5f; ((float*)v)[1] -= 0.5f; }
static BYTE* g_vb = nullptr; static size_t g_vbCap = 0;
static BYTE* VB(size_t n) {
    if (n > g_vbCap) { free(g_vb); g_vbCap = n + 0x10000; g_vb = (BYTE*)malloc(g_vbCap); if (!g_vb) g_vbCap = 0; }
    return g_vb;
}
// shifted copies of single vertices, one after another
struct Singles { BYTE b[4][40]; };
static void* One(Singles& s, int i, const void* v, int size) { memcpy(s.b[i], v, size); Shift(s.b[i]); return s.b[i]; }
static void WINAPI WPoint(void* a) { CENSUS("point", a); Singles s; int z = Stride(); o_Point(One(s, 0, a, z)); }
static void WINAPI WLine(void* a, void* b) { CENSUS("line", a); Singles s; int z = Stride(); o_Line(One(s, 0, a, z), One(s, 1, b, z)); }
static void WINAPI WTri(void* a, void* b, void* c) { CENSUS("tri", a); Singles s; int z = Stride(); o_Tri(One(s, 0, a, z), One(s, 1, b, z), One(s, 2, c, z)); }
static void WINAPI WQuad(void* a, void* b, void* c, void* d) {
    CENSUS("quad", a);
    Singles s; int z = Stride(); o_Quad(One(s, 0, a, z), One(s, 1, b, z), One(s, 2, c, z), One(s, 3, d, z));
}
static void WINAPI WSprite(void* a, void* b) { CENSUS("sprite", a); Singles s; o_Sprite(One(s, 0, a, 32), One(s, 1, b, 32)); }
// The vertices an indexed call uses (up to the highest index) are copied
// shifted; the indices are passed as they are.
static void IdxCall(TIdx f, int n, void* v, const DWORD* idx, int nIdx, int stride) {
    if (n <= 0 || !v || !idx || nIdx <= 0) return f(n, v, idx);
    DWORD hi = 0;
    for (int i = 0; i < nIdx; i++) if (idx[i] > hi) hi = idx[i];
    if (hi > 0x100000) return f(n, v, idx);       // not a plausible vertex count
    size_t bytes = (size_t)(hi + 1) * stride;
    BYTE* b = VB(bytes);
    if (!b) return f(n, v, idx);
    memcpy(b, v, bytes);
    for (DWORD i = 0; i <= hi; i++) Shift(b + (size_t)i * stride);
    f(n, b, idx);
}
static void WINAPI WStrip(int n, void* v, const DWORD* i)  { CENSUS("tristrip", v); IdxCall(o_Strip, n, v, i, n + 2, Stride()); }
static void WINAPI WFan(int n, void* v, const DWORD* i)    { CENSUS("trifan", v); IdxCall(o_Fan, n, v, i, n + 2, Stride()); }
static void WINAPI WTriM(int n, void* v, const DWORD* i)   { CENSUS("trimesh", v); IdxCall(o_TriM, n, v, i, n * 3, Stride()); }
static void WINAPI WQuadM(int n, void* v, const DWORD* i)  { CENSUS("quadmesh", v); IdxCall(o_QuadM, n, v, i, n * 4, Stride()); }
static void WINAPI WLStrip(int n, void* v, const DWORD* i) { CENSUS("linestrip", v); IdxCall(o_LStrip, n, v, i, n + 1, Stride()); }
static void WINAPI WLineM(int n, void* v, const DWORD* i)  { CENSUS("linemesh", v); IdxCall(o_LineM, n, v, i, n * 2, Stride()); }
static void WINAPI WPointM(int n, void* v, const DWORD* i) { CENSUS("pointmesh", v); IdxCall(o_PointM, n, v, i, n, Stride()); }
static void WINAPI WSpriteM(int n, void* v, const DWORD* i){ CENSUS("spritemesh", v); IdxCall(o_SpriteM, n, v, i, n * 2, 32); }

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
        g_vtxStride = g_apc ? (volatile int*)((BYTE*)m + kDx7zStrideRva) : nullptr;
        Logf("renderer driver: %s\n", fn);
        if (g_cfg.alternatePixelCenter)
            Logf("pixel centre: %s\n", g_apc ? "every vertex moved by (-0.5, -0.5)"
                                              : "left as it is (the 3.50 dx7z.dll only)");
    }
    if (!g_apc) return p;
    struct W { const char* n; void** real; void* wr; };
    static const W kW[] = {
        { "_THRASH_drawpoint@4", (void**)&o_Point, (void*)&WPoint },
        { "_THRASH_drawline@8", (void**)&o_Line, (void*)&WLine },
        { "_THRASH_drawtri@12", (void**)&o_Tri, (void*)&WTri },
        { "_THRASH_drawquad@16", (void**)&o_Quad, (void*)&WQuad },
        { "_THRASH_drawsprite@8", (void**)&o_Sprite, (void*)&WSprite },
        { "_THRASH_drawtristrip@12", (void**)&o_Strip, (void*)&WStrip },
        { "_THRASH_drawtrifan@12", (void**)&o_Fan, (void*)&WFan },
        { "_THRASH_drawtrimesh@12", (void**)&o_TriM, (void*)&WTriM },
        { "_THRASH_drawquadmesh@12", (void**)&o_QuadM, (void*)&WQuadM },
        { "_THRASH_drawlinestrip@12", (void**)&o_LStrip, (void*)&WLStrip },
        { "_THRASH_drawlinemesh@12", (void**)&o_LineM, (void*)&WLineM },
        { "_THRASH_drawpointmesh@12", (void**)&o_PointM, (void*)&WPointM },
        { "_THRASH_drawspritemesh@12", (void**)&o_SpriteM, (void*)&WSpriteM },
    };
    for (const W& w : kW) if (!strcmp(name, w.n)) { *w.real = (void*)p; return (FARPROC)w.wr; }
    return p;
}
static void HookGetProcAddress() {
    const DWORD slot = 0x5B205C;                   // the exe's GetProcAddress import
    if (IsBadReadPtr((void*)slot, 4) || !*(void**)slot) { Logf("pixel centre: GetProcAddress import not found\n"); return; }
    o_GetProcAddress = *(TGetProcAddress*)slot;
    void* h = (void*)&HkGetProcAddress;
    WriteMem(slot, &h, 4);
}

// ---- diagnostics -------------------------------------------------------------
// Test builds: the first exceptions the game raises are logged with where they
// happened (first chance, so ones the game handles itself show up too).
static LONG CALLBACK LogException(EXCEPTION_POINTERS* ep) {
    static volatile LONG count = 0;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == 0x406D1388 || code == DBG_PRINTEXCEPTION_C) return EXCEPTION_CONTINUE_SEARCH;   // thread names, debug output
    if (InterlockedIncrement(&count) > 8) return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT* c = ep->ContextRecord;
    Logf("exception %08lX at 0x%08lX", (unsigned long)code, (unsigned long)c->Eip);
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        Logf(" (%s 0x%08lX)", ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
             (unsigned long)ep->ExceptionRecord->ExceptionInformation[1]);
    Logf("\n  eax %08lX ebx %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX\n",
         c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    if (!IsBadReadPtr((void*)c->Esp, 64)) {
        const DWORD* st = (const DWORD*)c->Esp;
        Logf("  stack:");
        for (int i = 0; i < 16; i++) Logf(" %08lX", (unsigned long)st[i]);
        Logf("\n");
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// The game's fatal-error handler ([0x5DEBF0], set to 0x59FBC0 at 0x4A5424;
// [0x5DEB74]/[0x5DEB78] hold the source file and line), its debug output,
// message boxes and exits are logged too.
typedef void (__cdecl *TFatal)(const char*, ...);
static const TFatal o_Fatal = (TFatal)0x59FBC0;
static void __cdecl HkFatal(const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt ? fmt : "", ap); va_end(ap);
    const char* file = *(const char**)0x5DEB74;
    Logf("FATAL ERROR: %s [%s, line %d]\n", buf, file && !IsBadStringPtrA(file, 260) ? file : "?", *(int*)0x5DEB78);
    o_Fatal("%s", buf);
}
typedef VOID (WINAPI *TExitProcess)(UINT);
typedef BOOL (WINAPI *TTerminateProcess)(HANDLE, UINT);
typedef VOID (WINAPI *TOutputDebugStringA)(LPCSTR);
typedef int  (WINAPI *TMessageBoxA)(HWND, LPCSTR, LPCSTR, UINT);
static TExitProcess o_ExitProcess; static TTerminateProcess o_TerminateProcess;
static TOutputDebugStringA o_OutputDebugStringA; static TMessageBoxA o_MessageBoxA;
static VOID WINAPI HkExitProcess(UINT code) {
    DumpCensus();
    Logf("ExitProcess(%u) called from 0x%08lX\n", code, (unsigned long)__builtin_return_address(0));
    o_ExitProcess(code);
}
static BOOL WINAPI HkTerminateProcess(HANDLE h, UINT code) {
    Logf("TerminateProcess(%u) called from 0x%08lX\n", code, (unsigned long)__builtin_return_address(0));
    return o_TerminateProcess(h, code);
}
static VOID WINAPI HkOutputDebugStringA(LPCSTR s) {
    static volatile LONG n = 0;
    if (s && InterlockedIncrement(&n) <= 500) Logf("debug: %s%s", s, s[0] && s[strlen(s) - 1] == '\n' ? "" : "\n");
    o_OutputDebugStringA(s);
}
static int WINAPI HkMessageBoxA(HWND w, LPCSTR text, LPCSTR cap, UINT type) {
    Logf("message box from 0x%08lX: [%s] %s\n", (unsigned long)__builtin_return_address(0), cap ? cap : "", text ? text : "");
    return o_MessageBoxA(w, text, cap, type);
}
static IatHook g_diagHooks[] = {
    { 0x5B21A8, (void*)&HkExitProcess,        (void**)&o_ExitProcess,        "ExitProcess" },
    { 0x5B216C, (void*)&HkTerminateProcess,   (void**)&o_TerminateProcess,   "TerminateProcess" },
    { 0x5B2208, (void*)&HkOutputDebugStringA, (void**)&o_OutputDebugStringA, "OutputDebugStringA" },
    { 0x5B2270, (void*)&HkMessageBoxA,        (void**)&o_MessageBoxA,        "MessageBoxA" },
};
static void HookDiagnostics() {
    for (auto& h : g_diagHooks) {
        if (IsBadReadPtr((void*)h.slot, 4) || !*(void**)h.slot) { Logf("diagnostics: %s not hooked\n", h.name); continue; }
        *h.orig = *(void**)h.slot;
        WriteMem(h.slot, &h.hook, 4);
    }
    static const BYTE kSetFatal[] = { 0xC7, 0x05, 0xF0, 0xEB, 0x5D, 0x00, 0xC0, 0xFB, 0x59, 0x00 };
    if (Matches(0x4A5424, kSetFatal, sizeof kSetFatal)) {
        DWORD f = (DWORD)&HkFatal;
        WriteMem(0x4A5424 + 6, &f, 4);
    }
}

// ---- startup ---------------------------------------------------------------
static bool IsSupportedExe() {
    BYTE* base = (BYTE*)GetModuleHandleA(nullptr);
    if ((DWORD)base != 0x400000) return false;
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    return nt->FileHeader.TimeDateStamp == 0x393C2E8F && Matches(kInstallLoad, kInstallLoadBytes, sizeof kInstallLoadBytes);
}

static void Init() {
    GetModuleFileNameA(nullptr, g_dir, MAX_PATH);
    if (char* s = strrchr(g_dir, '\\')) s[1] = 0;
    snprintf(g_iniPath, sizeof g_iniPath, "%sPUFrameFix.ini", g_dir);
    g_cfg.logToFile = IniInt("logToFile", 1);
    if (g_cfg.logToFile) {
        char lp[MAX_PATH]; snprintf(lp, sizeof lp, "%sPUFrameFix.log", g_dir);
        g_log = fopen(lp, "w");
    }
    Logf("PUFrameFix 0.1.0\n");
    if (g_log) AddVectoredExceptionHandler(1, LogException);
    if (!IsSupportedExe()) { Logf("not the supported exe (3.50, timestamp 0x393C2E8F): nothing done\n"); return; }
    if (g_log) HookDiagnostics();
    g_cfg.portableInstall = IniInt("portableInstall", 1);
    g_cfg.fixHardwareDetection = IniInt("fixHardwareDetection", 1);
    if (g_cfg.fixHardwareDetection) FixHardwareDetection();
    g_cfg.alternatePixelCenter = IniInt("alternatePixelCenter", 1);
    if (g_cfg.alternatePixelCenter) HookGetProcAddress();
    g_cfg.portableRegistry = IniInt("portableRegistry", 1);
    if (g_cfg.portableInstall) {
        SetCurrentDirectoryA(g_dir);
        WriteJmp(kInstallLoad, (void*)&InstallLoad);
        EnsureFeTxt();
        Logf("portableInstall: working folder %s; install.txt read by the mod\n", g_dir);
    }
    if (g_cfg.portableRegistry) {
        if (HookRegistry()) {
            Logf("portableRegistry: the game's settings key is PUFrameFix.ini [Registry]\n");
            if (Matches(kDriverCopy, kDriverCopyBytes, sizeof kDriverCopyBytes)) WriteCall(kDriverCopy, (void*)&DriverStub);
            else Logf("renderer: 0x%06lX isn't as expected - DRIVER left as it is\n", (unsigned long)kDriverCopy);
        }
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        Init();
    }
    return TRUE;
}
