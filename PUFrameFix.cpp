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
//  - Camera FOV: offsets in degrees for the race cameras, and hotkeys to
//    change them in a race (see "camera FOV" below).
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cstdlib>
#include <cmath>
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
    int fovOffset = 0;            // degrees added to every race camera's field of view
    int fovOffsetInCar = 0;       // camera type 0
    int fovOffsetBumper = 0;      // type 1
    int fovOffsetChase = 0;       // types 2 to 4
    int fovOffsetHeli = 0;        // types 5 to 7
    int fovHotkeys = 1;
    int fovKeyUp = 0x77;          // F8
    int fovKeyDown = 0x76;        // F7
    int fovKeyReset = 0x75;       // F6
    int fovStep = 2;
    int interpolate = 1;          // frames at the display's rate, blended between the 64 steps a second
    int targetFPS = 0;            // frame limit in races (0 = none)
    float interpDelay = 1.0f;     // steps behind the newest one
    float maxStepDistance = 10.0f;
    float maxStepAngle = 90.0f;
} g_cfg;

static void Logf(const char* fmt, ...) {
    if (!g_log) return;
    va_list ap; va_start(ap, fmt); vfprintf(g_log, fmt, ap); va_end(ap);
    fflush(g_log);
}

// A missing key is written with its default. With hex set, the default is
// written as 0x.. and the value may be given either way.
static int IniInt(const char* key, int def, bool hex = false) {
    char buf[32];
    GetPrivateProfileStringA("PUFrameFix", key, "", buf, sizeof buf, g_iniPath);
    if (!buf[0]) {
        char v[16]; snprintf(v, sizeof v, hex ? "0x%02X" : "%d", def);
        WritePrivateProfileStringA("PUFrameFix", key, v, g_iniPath);
        return def;
    }
    return hex ? (int)strtol(buf, nullptr, 0) : atoi(buf);
}
static float IniFloat(const char* key, float def) {
    char buf[32];
    GetPrivateProfileStringA("PUFrameFix", key, "", buf, sizeof buf, g_iniPath);
    if (!buf[0]) {
        char v[16]; snprintf(v, sizeof v, "%g", def);
        WritePrivateProfileStringA("PUFrameFix", key, v, g_iniPath);
        return def;
    }
    return (float)atof(buf);
}
static void IniSet(const char* key, int value) {
    char v[16]; snprintf(v, sizeof v, "%d", value);
    WritePrivateProfileStringA("PUFrameFix", key, v, g_iniPath);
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
static double g_tscScale = 1.0;                  // reported / real clock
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
    if (hz > 0) g_tscScale = (double)reported / (double)hz;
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
// The game also times some animations with the TSC (0x438390, from 0x43E537:
// the driver's gear shift among them): it takes the TSC at the start, a
// duration of seconds * [0x5CE908] ticks, and compares the TSC against it.
// With the clock reported lower than it is, those would play faster by the
// same factor, so where it reads the TSC (six times, each "cmp [0x5DEB24], 0;
// je; rdtsc", 11 bytes) it gets the TSC scaled to the reported clock instead.
extern "C" DWORD __cdecl ScaledTsc() {
    if (g_tscScale == 1.0) MeasureCpu();         // (normally measured long before)
    return (DWORD)(unsigned long long)((double)__builtin_ia32_rdtsc() * g_tscScale);
}
extern "C" void ScaledTscStub();
asm(".globl _ScaledTscStub\n"
    "_ScaledTscStub:\n"
    "    pushl %ecx\n"
    "    pushl %edx\n"
    "    call _ScaledTsc\n"
    "    popl %edx\n"
    "    popl %ecx\n"
    "    ret\n");
static void ScaleAnimationTsc() {
    static const DWORD kSites[] = { 0x438B89, 0x438DBB, 0x438F0A, 0x438FA0, 0x439169, 0x4391BD };
    static const BYTE kBytes[] = { 0x83, 0x3D, 0x24, 0xEB, 0x5D, 0x00, 0x00, 0x74, 0x02, 0x0F, 0x31 };
    for (DWORD a : kSites) if (!Matches(a, kBytes, sizeof kBytes)) {
        Logf("hardware: 0x%06lX isn't as expected - animation timing left as it is\n", (unsigned long)a);
        return;
    }
    for (DWORD a : kSites) {
        WriteCall(a, (void*)&ScaledTscStub);
        static const BYTE nops[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
        WriteMem(a + 5, nops, sizeof nops);
    }
}
static void FixHardwareDetection() {
    ScaleAnimationTsc();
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

// ---- camera FOV ------------------------------------------------------------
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
// of player 1's camera during a race; the result is saved to the ini.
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
static volatile LONG g_fovSaveQueued = 0;

static DWORD WINAPI FovSaveThread(LPVOID) {
    Sleep(500);                                  // a burst of key presses is saved once
    InterlockedExchange(&g_fovSaveQueued, 0);
    IniSet("fovOffset", g_cfg.fovOffset);
    IniSet("fovOffsetInCar", g_cfg.fovOffsetInCar);
    IniSet("fovOffsetBumper", g_cfg.fovOffsetBumper);
    IniSet("fovOffsetChase", g_cfg.fovOffsetChase);
    IniSet("fovOffsetHeli", g_cfg.fovOffsetHeli);
    return 0;
}
static bool GameHasFocus() {
    HWND w = GetForegroundWindow(); DWORD pid = 0;
    if (w) GetWindowThreadProcessId(w, &pid);
    return pid == GetCurrentProcessId();
}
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
            Logf("FOV hotkey: %s offset now %+d\n", own ? FovName(g_fovType) : "global", *slot);
            if (InterlockedExchange(&g_fovSaveQueued, 1) == 0) {
                HANDLE t = CreateThread(nullptr, 0, FovSaveThread, nullptr, 0, nullptr);
                if (t) CloseHandle(t); else InterlockedExchange(&g_fovSaveQueued, 0);
            }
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
                Logf("camera type %d, %s: game FOV %.1f, offset %+d\n", type, FovName(type), half * 2, add);
            }
            if (add) {
                float full = half * 2 + add;
                if (full < 20) full = 20;
                if (full > 150) full = 150;
                half = full / 2;
            }
        }
    }
    *(float*)(view + 0x130) = half;
}

static void PutRel(BYTE* p, DWORD at, BYTE op, DWORD to) {
    p[0] = op;
    *(DWORD*)(p + 1) = to - (at + 5);
}
static void InstallFov() {
    g_cfg.fovOffset = IniInt("fovOffset", 0);
    g_cfg.fovOffsetInCar = IniInt("fovOffsetInCar", 0);
    g_cfg.fovOffsetBumper = IniInt("fovOffsetBumper", 0);
    g_cfg.fovOffsetChase = IniInt("fovOffsetChase", 0);
    g_cfg.fovOffsetHeli = IniInt("fovOffsetHeli", 0);
    g_cfg.fovHotkeys = IniInt("fovHotkeys", 1);
    g_cfg.fovKeyUp = IniInt("fovKeyUp", 0x77, true);
    g_cfg.fovKeyDown = IniInt("fovKeyDown", 0x76, true);
    g_cfg.fovKeyReset = IniInt("fovKeyReset", 0x75, true);
    g_cfg.fovStep = IniInt("fovStep", 2);
    if (g_cfg.fovStep <= 0) g_cfg.fovStep = 2;
    if (!g_cfg.fovHotkeys && !g_cfg.fovOffset && !g_cfg.fovOffsetInCar && !g_cfg.fovOffsetBumper &&
        !g_cfg.fovOffsetChase && !g_cfg.fovOffsetHeli) {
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

// ---- interpolation -----------------------------------------------------------
// The race loop (0x4152E0) runs the simulation in steps (0x414FF0, called at
// 0x415C43 and 0x415C48) of 1/64 s: the timer thread's 128 Hz callback
// (0x4A45D0) counts [0x6559EC] up at 64 Hz and the loop catches up with it.
// [0x606AC4] counts the steps. Each step runs the task lists, the cameras
// (0x463C30) included. Then the frame is drawn (0x4689C0 at 0x415C7A), unless
// no step was due and the 64 Hz count hasn't moved ([0x606AAC] set to 1 at
// 0x415BB0), so frames are at most 64 a second.
//
// Drawing reads the car's place and orientation (car +0x330, a 3x3 matrix at
// +0x364; 0x4432B0) and the camera's ([0x627E68 + 0x10C * player] +0x3C and
// +0x94; 0x464F80), so those are what's blended, the same way as HSFrameFix:
//  - after each step the cars and the cameras are copied into a ring;
//  - the frame's time on a smoothed copy of the steps' timeline, interpDelay
//    steps behind, picks the two steps around it, and the cars and the
//    cameras are set between them for that frame only;
//  - a camera cut (other camera type or car, or a jump past maxStepDistance /
//    maxStepAngle) draws the frame at the newest step.
// 0x415BB0 is skipped, so a frame is drawn on every pass of the loop, paced
// by the display (or targetFPS).
//
// Differences from HS:
//  - The step period is measured from the steps' arrival times: the timer
//    asks for 128 Hz but runs on whole milliseconds.
//  - The in-car camera turns its own matrix while it's drawn (0x465030, and
//    0x464BF0 with flag 8), so the cameras are always put back after a frame,
//    blended or not, else a second frame without a step would turn it again.
//  - The camera-only updates (0x463C30 at 0x41582B, 0x415C37 for slow replays
//    and 0x415C69 while paused) clear the ring: there's no step to blend from.
// Cars come from the game's lists (0x40F160 puts each car in them).
static const DWORD kCallStep1 = 0x415C43, kCallStep2 = 0x415C48;
static const DWORD kCallRender = 0x415C7A;
static const DWORD kCamOnly[] = { 0x41582B, 0x415C37, 0x415C69 };
static const DWORD kNoNewFrame = 0x415BB0;
static const BYTE kCallStep1Bytes[] = { 0xE8, 0xA8, 0xF3, 0xFF, 0xFF };
static const BYTE kCallStep2Bytes[] = { 0xE8, 0xA3, 0xF3, 0xFF, 0xFF };
static const BYTE kCallRenderBytes[] = { 0xE8, 0x41, 0x2D, 0x05, 0x00 };
static const BYTE kCamOnlyBytes[3][5] = {
    { 0xE8, 0x00, 0xE4, 0x04, 0x00 }, { 0xE8, 0xF4, 0xDF, 0x04, 0x00 }, { 0xE8, 0xC2, 0xDF, 0x04, 0x00 } };
static const BYTE kNoNewFrameBytes[] = { 0x89, 0x3D, 0xAC, 0x6A, 0x60, 0x00 };   // mov [0x606AAC], edi
static const DWORD kStepCount = 0x606AC4;
static const DWORD kCamState = 0x627E68, kCamStride = 0x10C;
static const struct { DWORD list, count; } kCarLists[] = {
    { 0x5E8B34, 0x5E8B58 }, { 0x5E8C00, 0x5E8BFC }, { 0x5E8C24, 0x5E8B5C }, { 0x5E8E2C, 0x5E8AE8 },
    { 0x5E8B10, 0x5E8AB8 }, { 0x5E8AEC, 0x5E8E28 }, { 0x5E8BD4, 0x5E8BF8 }, { 0x5E8B60, 0x5E8E24 } };
static const int kListMax = 9;                  // each list's room before the next variable

extern "C" { DWORD g_fnSimStep = 0x414FF0, g_fnRender = 0x4689C0, g_fnCamUpdate = 0x463C30; }

static LARGE_INTEGER g_qpf;
static inline LONGLONG Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

struct Xform { float p[3]; float m[9]; };
struct Entry { DWORD obj; int kind; Xform x; };   // kind: 0 car, 1 camera
static const int kMaxEntries = 64;
struct Snapshot {
    int n = 0; long step = 0;
    DWORD camCar[2] = {}; short camType[2] = {};
    Entry e[kMaxEntries];
};
static const int kRing = 4;
static Snapshot g_ring[kRing];                  // g_ring[g_head] is the newest
static int g_head = 0, g_ringN = 0;
static long g_lastStep = 0;
static LONGLONG g_clockT0 = 0;                  // step s is shown at g_clockT0 + s * g_stepQpc
static double g_stepQpc = 0;
static bool g_clockValid = false;
static LONGLONG g_rateT = 0; static long g_rateStep = 0;   // where the period's measurement started

static inline DWORD PosOff(int kind) { return kind ? 0x3C : 0x330; }
static inline DWORD MatOff(int kind) { return kind ? 0x94 : 0x364; }
static inline void ReadXform(DWORD obj, int kind, Xform* x) {
    memcpy(x->p, (void*)(obj + PosOff(kind)), 12);
    memcpy(x->m, (void*)(obj + MatOff(kind)), 36);
}
static inline void WriteXform(DWORD obj, int kind, const Xform& x) {
    memcpy((void*)(obj + PosOff(kind)), x.p, 12);
    memcpy((void*)(obj + MatOff(kind)), x.m, 36);
}

static void Collect(Snapshot& s) {
    s.n = 0;
    DWORD seen[sizeof kCarLists / sizeof kCarLists[0] * kListMax]; int ns = 0;
    for (const auto& l : kCarLists) {
        long n = *(long*)l.count;
        if (n < 0) n = 0;
        if (n > kListMax) n = kListMax;
        for (long i = 0; i < n && s.n < kMaxEntries - 2; i++) {
            DWORD car = ((DWORD*)l.list)[i];
            if (!car) continue;
            bool dup = false;
            for (int k = 0; k < ns; k++) if (seen[k] == car) { dup = true; break; }
            if (dup) continue;
            seen[ns++] = car;
            if (IsBadReadPtr((void*)(car + 0x330), 0x58)) continue;
            Entry& e = s.e[s.n++]; e.obj = car; e.kind = 0;
            ReadXform(car, 0, &e.x);
        }
    }
    for (int v = 0; v < 2; v++) {
        DWORD cam = kCamState + v * kCamStride;
        s.camCar[v] = *(DWORD*)(cam + 0x18);
        s.camType[v] = *(short*)(cam + 0xD4);
        Entry& e = s.e[s.n++]; e.obj = cam; e.kind = 1;
        ReadXform(cam, 1, &e.x);
    }
}

static unsigned long g_steps = 0, g_resets = 0, g_renders = 0, g_blended = 0, g_cuts = 0, g_clamped = 0;

extern "C" void __cdecl OnSimStep() {
    LONGLONG now = Qpc();
    long idx = *(long*)kStepCount;
    if (g_ringN && (idx <= g_lastStep || idx - g_lastStep > 16)) {
        g_ringN = 0; g_clockValid = false; g_resets++;          // a restart or a jump: no blending across it
    }
    g_lastStep = idx;
    g_head = (g_head + 1) % kRing;
    Collect(g_ring[g_head]);
    g_ring[g_head].step = idx;
    if (g_ringN < kRing) g_ringN++;
    g_steps++;

    // The period: measured over at least 128 steps, then followed.
    if (!g_rateT || idx < g_rateStep) { g_rateT = now; g_rateStep = idx; }
    else if (idx - g_rateStep >= 128) {
        double p = (double)(now - g_rateT) / (double)(idx - g_rateStep);
        double nominal = (double)g_qpf.QuadPart / 64.0;
        if (p > nominal * 0.8 && p < nominal * 1.25) g_stepQpc += (p - g_stepQpc) / 2;
        g_rateT = now; g_rateStep = idx;
    }
    LONGLONG t0 = now - (LONGLONG)((double)idx * g_stepQpc);
    if (!g_clockValid) { g_clockT0 = t0; g_clockValid = true; }
    else {
        LONGLONG d = t0 - g_clockT0, lim = (LONGLONG)(4 * g_stepQpc);
        if (d > lim || d < -lim) g_clockT0 = t0;                  // lost: start over from here
        else g_clockT0 += d / 32;                                 // slow follow
    }
}
extern "C" void __cdecl OnCamOnly() { g_ringN = 0; g_clockValid = false; }

// Interpolation math, from HSFrameFix.
struct Quat { float w, x, y, z; };
static Quat MatToQuat(const float* m) {
    Quat q; float tr = m[0] + m[4] + m[8];
    if (tr > 0) { float s = sqrtf(tr + 1.0f) * 2; q.w = 0.25f * s; q.x = (m[7] - m[5]) / s;
                  q.y = (m[2] - m[6]) / s; q.z = (m[3] - m[1]) / s; }
    else if (m[0] > m[4] && m[0] > m[8]) { float s = sqrtf(1.0f + m[0] - m[4] - m[8]) * 2;
                  q.w = (m[7] - m[5]) / s; q.x = 0.25f * s; q.y = (m[1] + m[3]) / s; q.z = (m[2] + m[6]) / s; }
    else if (m[4] > m[8]) { float s = sqrtf(1.0f + m[4] - m[0] - m[8]) * 2;
                  q.w = (m[2] - m[6]) / s; q.x = (m[1] + m[3]) / s; q.y = 0.25f * s; q.z = (m[5] + m[7]) / s; }
    else { float s = sqrtf(1.0f + m[8] - m[0] - m[4]) * 2;
                  q.w = (m[3] - m[1]) / s; q.x = (m[2] + m[6]) / s; q.y = (m[5] + m[7]) / s; q.z = 0.25f * s; }
    return q;
}
static void QuatToMat(const Quat& q, float* m) {
    float xx = q.x*q.x, yy = q.y*q.y, zz = q.z*q.z, xy = q.x*q.y, xz = q.x*q.z, yz = q.y*q.z,
          wx = q.w*q.x, wy = q.w*q.y, wz = q.w*q.z;
    m[0] = 1 - 2*(yy+zz); m[1] = 2*(xy-wz);     m[2] = 2*(xz+wy);
    m[3] = 2*(xy+wz);     m[4] = 1 - 2*(xx+zz); m[5] = 2*(yz-wx);
    m[6] = 2*(xz-wy);     m[7] = 2*(yz+wx);     m[8] = 1 - 2*(xx+yy);
}
static bool IsRotation(const float* m) {
    for (int r = 0; r < 3; r++) {
        float l = m[r*3]*m[r*3] + m[r*3+1]*m[r*3+1] + m[r*3+2]*m[r*3+2];
        if (fabsf(l - 1.0f) > 0.02f) return false;
    }
    float det = m[0]*(m[4]*m[8]-m[5]*m[7]) - m[1]*(m[3]*m[8]-m[5]*m[6]) + m[2]*(m[3]*m[7]-m[4]*m[6]);
    return fabsf(det - 1.0f) < 0.05f;
}
// False when the pair shouldn't be blended (a jump).
static bool Blend(const Xform& a, const Xform& b, float t, Xform* out) {
    float dx = b.p[0]-a.p[0], dy = b.p[1]-a.p[1], dz = b.p[2]-a.p[2];
    if (dx*dx + dy*dy + dz*dz > g_cfg.maxStepDistance * g_cfg.maxStepDistance) return false;
    for (int i = 0; i < 3; i++) out->p[i] = a.p[i] + (b.p[i] - a.p[i]) * t;
    if (!memcmp(a.m, b.m, 36)) { memcpy(out->m, b.m, 36); return true; }
    if (!IsRotation(a.m) || !IsRotation(b.m)) {               // not a pure rotation: a plain lerp
        for (int i = 0; i < 9; i++) out->m[i] = a.m[i] + (b.m[i] - a.m[i]) * t;
        return true;
    }
    Quat qa = MatToQuat(a.m), qb = MatToQuat(b.m);
    float d = qa.w*qb.w + qa.x*qb.x + qa.y*qb.y + qa.z*qb.z;
    if (d < 0) { qb.w = -qb.w; qb.x = -qb.x; qb.y = -qb.y; qb.z = -qb.z; d = -d; }
    if (d > 1) d = 1;
    if (2.0f * acosf(d) * 57.29578f > g_cfg.maxStepAngle) return false;
    Quat q;
    if (d > 0.9995f) {
        q.w = qa.w + (qb.w-qa.w)*t; q.x = qa.x + (qb.x-qa.x)*t;
        q.y = qa.y + (qb.y-qa.y)*t; q.z = qa.z + (qb.z-qa.z)*t;
    } else {
        float th = acosf(d), s = sinf(th), wa = sinf((1-t)*th)/s, wb = sinf(t*th)/s;
        q.w = qa.w*wa + qb.w*wb; q.x = qa.x*wa + qb.x*wb; q.y = qa.y*wa + qb.y*wb; q.z = qa.z*wa + qb.z*wb;
    }
    float l = sqrtf(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    if (l < 1e-6f) return false;
    q.w /= l; q.x /= l; q.y /= l; q.z /= l;
    QuatToMat(q, out->m);
    return true;
}

// The frame's time follows a smoothed frame clock: frames reach the screen
// on the display's schedule, not when the CPU happens to start them.
static LONGLONG g_ftLast = 0, g_ftInterval = 0;
static LONGLONG FrameTime() {
    LONGLONG now = Qpc();
    if (!g_ftLast) { g_ftLast = now; return now; }
    LONGLONG d = now - g_ftLast;
    if (!g_ftInterval) g_ftInterval = d;
    LONGLONG err = now - (g_ftLast + g_ftInterval), ft;
    if (g_ftInterval > 0 && err < g_ftInterval / 2 && err > -g_ftInterval / 2) {
        ft = g_ftLast + g_ftInterval + err / 8;                    // on schedule: follow gently
        g_ftInterval += (d - g_ftInterval) / 16;
    } else {
        ft = now;                                                  // a hitch or a rate change: resync
        if (d > 0 && d < g_qpf.QuadPart / 10) g_ftInterval = d;
    }
    g_ftLast = ft;
    return ft;
}

static HANDLE g_limTimer = nullptr;
static LONGLONG g_limNext = 0;
static void WaitUntil(LONGLONG deadline) {
    for (;;) {
        LONGLONG rem = deadline - Qpc();
        if (rem <= 0) return;
        double ms = (double)rem * 1000.0 / (double)g_qpf.QuadPart;
        if (ms > 2.0 && g_limTimer) {
            LARGE_INTEGER due; due.QuadPart = -(LONGLONG)((ms - 1.5) * 10000.0);
            if (SetWaitableTimer(g_limTimer, &due, 0, nullptr, nullptr, FALSE)) {
                WaitForSingleObject(g_limTimer, INFINITE); continue;
            }
        }
        if (ms > 1.0) Sleep(0); else YieldProcessor();
    }
}
static void Limiter() {
    if (g_cfg.targetFPS <= 0) return;
    LONGLONG period = g_qpf.QuadPart / g_cfg.targetFPS, now = Qpc();
    if (g_limNext && now < g_limNext) { WaitUntil(g_limNext); now = Qpc(); }
    if (!g_limNext || now - g_limNext > period) g_limNext = now + period; else g_limNext += period;
}

static const Entry* FindEntry(const Snapshot& s, DWORD obj, int kind) {
    for (int j = 0; j < s.n; j++) if (s.e[j].obj == obj && s.e[j].kind == kind) return &s.e[j];
    return nullptr;
}
static Snapshot g_live;                         // the simulation's values while a frame is drawn
static bool g_wrote[kMaxEntries];
static Xform g_camLive[2];

static void StatsLog() {
    static LONGLONG last = 0;
    static unsigned long lr = 0, ls = 0;
    LONGLONG now = Qpc();
    if (!last) { last = now; lr = g_renders; ls = g_steps; return; }
    if (now - last < 10 * g_qpf.QuadPart) return;
    double sec = (double)(now - last) / (double)g_qpf.QuadPart;
    Logf("interp: %.1f fps, %.2f steps/s (period %.3f ms), blended %lu, cuts %lu, held %lu, resets %lu\n",
         (g_renders - lr) / sec, (g_steps - ls) / sec, g_stepQpc * 1000.0 / (double)g_qpf.QuadPart,
         g_blended, g_cuts, g_clamped, g_resets);
    last = now; lr = g_renders; ls = g_steps;
    g_blended = g_cuts = g_clamped = 0;
}

static bool g_applied = false;
extern "C" void __cdecl PreRender() {
    Limiter();
    g_renders++;
    if (g_log) StatsLog();
    g_applied = false;
    for (int v = 0; v < 2; v++) ReadXform(kCamState + v * kCamStride, 1, &g_camLive[v]);
    // The newest copy must be of the step the game is at (not of a race left earlier).
    if (g_ringN < 2 || !g_clockValid || g_ring[g_head].step != *(long*)kStepCount) return;

    // The frame's place on the steps' timeline, interpDelay steps behind.
    double r = (double)(FrameTime() - g_clockT0) / g_stepQpc - g_cfg.interpDelay;
    const Snapshot* A = nullptr; const Snapshot* B = nullptr;
    for (int k = 0; k + 1 < g_ringN; k++) {
        const Snapshot& nb = g_ring[(g_head - k + kRing) % kRing];
        const Snapshot& na = g_ring[(g_head - k - 1 + kRing) % kRing];
        if (k == 0 && r >= (double)nb.step) { g_clamped++; return; }   // past the newest: as it is
        if (r >= (double)na.step) { A = &na; B = &nb; break; }
    }
    if (!A) {                                    // older than the ring: its oldest pair
        int k = g_ringN - 2;
        B = &g_ring[(g_head - k + kRing) % kRing];
        A = &g_ring[(g_head - k - 1 + kRing) % kRing];
        g_clamped++;
        r = (double)A->step;
    }
    long span = B->step - A->step;
    if (span <= 0 || span > 8) return;
    float t = (float)((r - (double)A->step) / (double)span);
    if (t < 0) t = 0;
    if (t > 1) t = 1;

    // A camera cut between the two steps, or since the newest: the frame is
    // drawn at the newest step, cars and camera alike.
    Collect(g_live);
    for (int v = 0; v < 2; v++) {
        if (A->camType[v] != B->camType[v] || A->camCar[v] != B->camCar[v] ||
            g_live.camType[v] != B->camType[v] || g_live.camCar[v] != B->camCar[v]) { g_cuts++; return; }
        DWORD cam = kCamState + v * kCamStride;
        const Entry* ca = FindEntry(*A, cam, 1);
        const Entry* cb = FindEntry(*B, cam, 1);
        Xform tmp;
        if (ca && cb && !Blend(ca->x, cb->x, 0.5f, &tmp)) { g_cuts++; return; }
    }
    for (int i = 0; i < g_live.n; i++) {
        g_wrote[i] = false;
        const Entry& cur = g_live.e[i];
        const Entry* pa = FindEntry(*A, cur.obj, cur.kind);
        const Entry* pb = FindEntry(*B, cur.obj, cur.kind);
        if (!pa || !pb) continue;
        Xform x;
        if (Blend(pa->x, pb->x, t, &x)) { WriteXform(cur.obj, cur.kind, x); g_wrote[i] = true; }
    }
    g_blended++;
    g_applied = true;
}
extern "C" void __cdecl PostRender() {
    if (g_applied)
        for (int i = 0; i < g_live.n; i++)
            if (g_wrote[i] && g_live.e[i].kind == 0) WriteXform(g_live.e[i].obj, 0, g_live.e[i].x);
    for (int v = 0; v < 2; v++) WriteXform(kCamState + v * kCamStride, 1, g_camLive[v]);
    g_applied = false;
}

extern "C" void StepStub();
extern "C" void RenderStub();
extern "C" void CamOnlyStub();
asm(".globl _StepStub\n"
    "_StepStub:\n"
    "    call *_g_fnSimStep\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _OnSimStep\n"
    "    popal\n"
    "    popfl\n"
    "    ret\n"
    ".globl _RenderStub\n"
    "_RenderStub:\n"                             // ecx = the race's frame object, kept for 0x4689C0
    "    pushfl\n"
    "    pushal\n"
    "    call _PreRender\n"
    "    popal\n"
    "    popfl\n"
    "    call *_g_fnRender\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _PostRender\n"
    "    popal\n"
    "    popfl\n"
    "    ret\n"
    ".globl _CamOnlyStub\n"
    "_CamOnlyStub:\n"
    "    call *_g_fnCamUpdate\n"
    "    pushfl\n"
    "    pushal\n"
    "    call _OnCamOnly\n"
    "    popal\n"
    "    popfl\n"
    "    ret\n");

static void InstallInterpolation() {
    g_cfg.interpolate = IniInt("interpolate", 1);
    g_cfg.targetFPS = IniInt("targetFPS", 0);
    g_cfg.interpDelay = IniFloat("interpDelay", 1.0f);
    g_cfg.maxStepDistance = IniFloat("maxStepDistance", 10.0f);
    g_cfg.maxStepAngle = IniFloat("maxStepAngle", 90.0f);
    if (g_cfg.interpDelay < 0) g_cfg.interpDelay = 0;
    if (g_cfg.interpDelay > 3) g_cfg.interpDelay = 3;
    if (!g_cfg.interpolate) { Logf("interpolation: off (the game's 64 fps)\n"); return; }
    bool ok = Matches(kCallStep1, kCallStep1Bytes, 5) && Matches(kCallStep2, kCallStep2Bytes, 5) &&
              Matches(kCallRender, kCallRenderBytes, 5) && Matches(kNoNewFrame, kNoNewFrameBytes, 6);
    for (int i = 0; i < 3; i++) ok = ok && Matches(kCamOnly[i], kCamOnlyBytes[i], 5);
    if (!ok) { Logf("interpolation: NOT installed (the race loop isn't as expected)\n"); return; }
    QueryPerformanceFrequency(&g_qpf);
    g_stepQpc = (double)g_qpf.QuadPart / 64.0;
    typedef HANDLE (WINAPI* CreateTimerEx_t)(LPSECURITY_ATTRIBUTES, LPCSTR, DWORD, DWORD);
    auto createEx = (CreateTimerEx_t)(void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateWaitableTimerExA");
    if (createEx) g_limTimer = createEx(nullptr, nullptr, 0x2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!g_limTimer) g_limTimer = CreateWaitableTimerA(nullptr, FALSE, nullptr);
    WriteCall(kCallStep1, (void*)&StepStub);
    WriteCall(kCallStep2, (void*)&StepStub);
    WriteCall(kCallRender, (void*)&RenderStub);
    for (DWORD a : kCamOnly) WriteCall(a, (void*)&CamOnlyStub);
    static const BYTE nops[6] = { 0x90, 0x90, 0x90, 0x90, 0x90, 0x90 };
    WriteMem(kNoNewFrame, nops, sizeof nops);
    Logf("interpolation: on (delay %.2f steps, frame limit %d)\n", g_cfg.interpDelay, g_cfg.targetFPS);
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
    InstallFov();
    InstallInterpolation();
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
