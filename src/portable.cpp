#include "common.h"
#include "portable.h"
#include "config.h"
#include "log.h"
#include "helpers.h"
#include "fetxt.h"

// ---------------------------------------------------------------------------
// install.txt and fe.txt
// ---------------------------------------------------------------------------
// The game reads install.txt (0x4B6FF0, called from 0x4A5496) from the folder
// it was started in, or from the CD. Each line is a 3-character prefix and a
// folder: line 1 the language, line 2 "local", then the folders the game's data
// lives in (".\gamedata\track\" and so on), which every data load puts in
// front of its file name. With no file the game dereferences a null pointer and
// crashes before its window. The table it fills (60 line pointers at
// 0x65B2A0, the file's buffer at [0x65B29C]) is filled by the mod instead: from
// install.txt in the game's folder, or from the full install's own list when
// there's none. The working folder is set to the game's folder at startup,
// since the paths are relative to it.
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
    snprintf(path, sizeof path, "%sinstall.txt", g_gameDir);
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
        Logf("install: no install.txt in %s - the full install's list is used\n", g_gameDir);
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
    snprintf(path, sizeof path, "%sfe.txt", g_gameDir);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) { Logf("fe.txt: %s\n", path); return; }
    FILE* f = fopen(path, "wb");
    if (!f) { Logf("fe.txt: none in %s, and it couldn't be written\n", g_gameDir); return; }
    size_t n = fwrite(kDefaultFeTxt, 1, sizeof kDefaultFeTxt, f);
    fclose(f);
    Logf("fe.txt: none in %s - the full install's written (%u bytes)\n", g_gameDir, (unsigned)n);
}

// ---------------------------------------------------------------------------
// Registry
// ---------------------------------------------------------------------------
// The game keeps its settings under HKLM\SOFTWARE\Electronic Arts\Need for
// Speed - Porsche (or "Porsche Unleashed", "Porsche 2000"), opened with full
// access. Without the installer's key, or on Windows without administrator
// rights, it gets no settings at all. The registry calls for that key are
// answered from PUFrameFix.ini's [Registry] section instead; a value that's
// missing there is taken from the Windows registry once if it has it,
// otherwise the game writes its default, which lands in the ini.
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
    EnterCriticalSection(&g_iniLock);
    GetPrivateProfileStringA("Registry", name, kMissing, buf, cap, g_iniPath);
    LeaveCriticalSection(&g_iniLock);
    return strcmp(buf, kMissing) != 0;
}
static void IniStore(const char* name, DWORD type, const BYTE* data, DWORD size) {
    char v[300];
    if (type == REG_DWORD && size >= 4) snprintf(v, sizeof v, "dword:%lu", (unsigned long)*(const DWORD*)data);
    else {
        DWORD n = size < sizeof v - 1 ? size : (DWORD)sizeof v - 1;
        memcpy(v, data, n); v[n] = 0;
    }
    EnterCriticalSection(&g_iniLock);
    WritePrivateProfileStringA("Registry", name, v, g_iniPath);
    LeaveCriticalSection(&g_iniLock);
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
static IatHook g_regHooks[] = {
    { 0x5B2000, (void*)&HkRegCreateKeyA,    (void**)&o_RegCreateKeyA,    "RegCreateKeyA" },
    { 0x5B2004, (void*)&HkRegFlushKey,      (void**)&o_RegFlushKey,      "RegFlushKey" },
    { 0x5B2008, (void*)&HkRegOpenKeyExA,    (void**)&o_RegOpenKeyExA,    "RegOpenKeyExA" },
    { 0x5B200C, (void*)&HkRegCloseKey,      (void**)&o_RegCloseKey,      "RegCloseKey" },
    { 0x5B2010, (void*)&HkRegOpenKeyA,      (void**)&o_RegOpenKeyA,      "RegOpenKeyA" },
    { 0x5B2014, (void*)&HkRegQueryValueExA, (void**)&o_RegQueryValueExA, "RegQueryValueExA" },
    { 0x5B2018, (void*)&HkRegSetValueExA,   (void**)&o_RegSetValueExA,   "RegSetValueExA" },
};

// ---------------------------------------------------------------------------
// Renderer choice
// ---------------------------------------------------------------------------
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
asm(".text\n"
    ".globl _DriverStub\n"
    "_DriverStub:\n"
    "    pushal\n"
    "    call _DriverDefault\n"
    "    popal\n"
    "    mov $0x657A38, %edi\n"
    "    ret\n");

void InstallPortable() {
    if (g_cfg.portableInstall && !Matches(kInstallLoad, kInstallLoadBytes, sizeof kInstallLoadBytes))
        Logf("portableInstall: 0x%06lX isn't as expected - left to the game\n", (unsigned long)kInstallLoad);
    else if (g_cfg.portableInstall) {
        SetCurrentDirectoryA(g_gameDir);
        WriteJmp(kInstallLoad, (void*)&InstallLoad);
        EnsureFeTxt();
        Logf("portableInstall: working folder %s; install.txt read by the mod\n", g_gameDir);
    }
    if (g_cfg.portableRegistry) {
        if (!HookImports(g_regHooks, sizeof g_regHooks / sizeof g_regHooks[0], "registry")) return;
        Logf("portableRegistry: the game's settings key is PUFrameFix.ini [Registry]\n");
        if (Matches(kDriverCopy, kDriverCopyBytes, sizeof kDriverCopyBytes)) WriteCall(kDriverCopy, (void*)&DriverStub);
        else Logf("renderer: 0x%06lX isn't as expected - DRIVER left as it is\n", (unsigned long)kDriverCopy);
    }
}
