#include "common.h"
#include "config.h"
#include "log.h"

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------
Config g_cfg;
char g_gameDir[MAX_PATH] = {};
char g_iniPath[MAX_PATH] = {};
CRITICAL_SECTION g_iniLock;
volatile LONG g_iniDirty = 0;

// The whole file, as a new one is written. It is also where the notes come from
// when a setting is missing from an existing file (AppendMissingKeys).
static const char kIniText[] =
    "; PUFrameFix.ini (v" PUFF_VERSION ")\n"
    ";\n"
    "; Lines starting with ; are notes. For on/off settings 1 = on, 0 = off.\n"
    "; Delete this file to get a fresh one with the defaults.\n"
    "\n"
    "\n"
    "[Frame rate]\n"
    "\n"
    "; Draw frames at the display's refresh rate, blending car and camera motion between\n"
    "; the game's fixed 64 steps a second. 0 = the game's 64 fps cap\n"
    "interpolate=1\n"
    "\n"
    "; Run the game's 128 Hz timer from a precise clock. Needed for smooth blending\n"
    "preciseTicks=1\n"
    "\n"
    "; Frame limiter for races. 0 = off (use vsync). Without vsync, set it to your\n"
    "; display's refresh rate\n"
    "targetFPS=0\n"
    "\n"
    "; How many 1/64 s steps behind the newest step frames are drawn. 1.0 is smooth with\n"
    "; the least delay; try 1.5 if you still see hitches\n"
    "interpDelay=1.0\n"
    "\n"
    "; Movement bigger than this in one step isn't blended (resets, camera cuts):\n"
    "; a distance in metres, and an angle in degrees\n"
    "maxStepDistance=10\n"
    "maxStepAngle=90\n"
    "\n"
    "\n"
    "[Camera]\n"
    "\n"
    "; Degrees added to the game's field of view (negative = narrower). fovOffset applies\n"
    "; to every race camera, the others to one camera each (chase: the three TailCams,\n"
    "; heli: the three HeliCams). Replays and the rear-view mirror keep the game's own\n"
    "fovOffset=0\n"
    "fovOffsetInCar=0\n"
    "fovOffsetBumper=0\n"
    "fovOffsetChase=0\n"
    "fovOffsetHeli=0\n"
    "\n"
    "; In a race: F8 = wider, F7 = narrower, F6 = reset, for the camera you're in. The\n"
    "; result is saved in the lines above\n"
    "fovHotkeys=1\n"
    "\n"
    "; The keys, as Windows virtual-key codes (F1..F12 = 0x70..0x7B; avoid F10), and how\n"
    "; many degrees one press changes\n"
    "fovKeyUp=0x77\n"
    "fovKeyDown=0x76\n"
    "fovKeyReset=0x75\n"
    "fovStep=1\n"
    "\n"
    "\n"
    "[Graphics]\n"
    "\n"
    "; Direct3D: every 2D vertex is moved half a pixel up and left, so 2D pictures (HUD,\n"
    "; gauges, menus, text) land exactly on the pixels and come out sharp. 0 = as the\n"
    "; renderer has it\n"
    "alternatePixelCenter=1\n"
    "\n"
    "; The renderer (dx7z.dll) gathers triangles and hands them to Direct3D in batches, but\n"
    "; it fills only a quarter of the room it has for them, so a big model takes four times\n"
    "; as many draw calls. 1 = the whole room. 0 = as the renderer has it\n"
    "dx7zBigBatches=1\n"
    "\n"
    "; The renderer sets every state the game asks for, even one Direct3D already has, and\n"
    "; draws what it has gathered first each time. 1 = a state that's already set is\n"
    "; skipped, and the batch goes on. 0 = as the renderer has it\n"
    "dx7zSkipSameState=1\n"
    "\n"
    "; Before drawing each race frame the game waits until the graphics card has finished\n"
    "; the one before (its DRAWSYNC setting), so the two take turns. 1 = no wait: the game\n"
    "; prepares the next frame while the card draws this one. 0 = the game's own\n"
    "noDrawSync=1\n"
    "\n"
    "\n"
    "[Widescreen]\n"
    "\n"
    "; Master switch for the widescreen features (the ws... settings). A race runs at the\n"
    "; resolution picked in the game's options, which lists every resolution the renderer\n"
    "; offers (see wsUnlockResolutions)\n"
    "widescreen=1\n"
    "\n"
    "; Race view: keep the 4:3 view's height and show more at the sides. 0 = the game\n"
    "; stretches the 4:3 picture to the screen's width\n"
    "wsFixFOV=1\n"
    "\n"
    "; Every resolution from 640x480 up in the game's options. The renderer keeps the first\n"
    "; 30 modes the display lists, small and 16-bit ones included, so on a display with\n"
    "; many modes the larger 32-bit ones were missing. 1 = each size once, 32-bit first,\n"
    "; the largest sizes in 16-bit too (for the menus and the intro movies). 0 = the\n"
    "; renderer's own list\n"
    "wsUnlockResolutions=1\n"
    "\n"
    "; Menus (they are 640x480 pictures):\n"
    ";   1 = in 4:3 proportions in the middle of the screen\n"
    ";   2 = stretched to the screen\n"
    ";   0 = the game's own: the display switches to 640x480 for the menus\n"
    "wsMenus=1\n"
    "\n"
    "; Which resolution the menus use with wsMenus on: 1 = the one chosen in the game's\n"
    "; options (at startup, the one used last time), 2 = the desktop's\n"
    "wsMenuResolution=1\n"
    "\n"
    "; Menus enlarged by wsMenus (at a resolution taller than 480): 1 = smoothed\n"
    "; (bilinear), the loading screen too. 0 = the game's own (uneven pixels)\n"
    "wsMenuFilter=1\n"
    "\n"
    "; The race resolution last used (and its colour depth), kept here by PUFrameFix: the\n"
    "; game itself starts at 640x480 each time. 0 = none yet\n"
    "wsRaceWidth=0\n"
    "wsRaceHeight=0\n"
    "wsRaceDepth=0\n"
    "\n"
    "\n"
    "[Gameplay]\n"
    "\n"
    "; Every car and track can be picked in Quick Race (and the other races outside\n"
    "; Evolution), without unlocking them in Evolution first. Evolution and the save are\n"
    "; left as they are. 0 = the game's own\n"
    "unlockQuickRace=1\n"
    "\n"
    "\n"
    "[Sound]\n"
    "\n"
    "; The game's own threads (main, sound, streaming) all run on one CPU core; its code\n"
    "; was written for one CPU and can trip over itself when they run side by side. The\n"
    "; system's threads keep the other cores. 0 = leave them alone\n"
    "gameThreadsOneCore=1\n"
    "\n"
    "; If the whole game was started on one core (taskset, a launcher's single-core\n"
    "; option), the system's sound threads share that core and the sound pops whenever the\n"
    "; game is busy. 1 = the game gets all cores back and only its own threads stay on one.\n"
    "; The same is done if something pins the game later, such as a DirectDraw\n"
    "; wrapper's single-core option. Needs gameThreadsOneCore=1\n"
    "widenAffinity=1\n"
    "\n"
    "\n"
    "[Fixes]\n"
    "\n"
    "; The game reads today's CPU speeds and memory sizes wrong and picks its lowest\n"
    "; defaults (low audio quality, low textures), and the driver's gear-shift animation\n"
    "; plays too fast. 0 = the game's own detection\n"
    "fixHardwareDetection=1\n"
    "\n"
    "; The player profile could crash the game at random: the picture converter it uses\n"
    "; (gimme.dll) made its copies of a picture smaller than the picture's data, and read\n"
    "; past their end. 0 = as it is\n"
    "fixDriverPicture=1\n"
    "\n"
    "; Memory the game takes from the heap comes zeroed, as fresh memory often was on\n"
    "; Windows 9x. Since NT it can hold what other code left there, and the game reads\n"
    "; some of it before writing it. 0 = as Windows gives it\n"
    "heapZero=1\n"
    "\n"
    "; When the game ends one of its threads, the thread first gets a moment to end by\n"
    "; itself and is never killed while it holds the lock every thread needs to start or\n"
    "; end; on more than one core that could freeze the game. 0 = as Windows does it\n"
    "safeTerminate=1\n"
    "\n"
    "; The game's sound timer gets back the CPU registers it should have kept, as Windows\n"
    "; up to XP gave them back; Windows 10 and 11 crash after a timer that doesn't keep\n"
    "; them. 0 = as Windows does it\n"
    "safeTimers=1\n"
    "\n"
    "\n"
    "[Portable]\n"
    "\n"
    "; The game runs from its own folder: install.txt is read from it (the full install's\n"
    "; list is used when there's none), and a missing fe.txt is written. 0 = the game's own\n"
    "portableInstall=1\n"
    "\n"
    "; The game's settings (renderer, resolution, language...) are kept in the [Registry]\n"
    "; section below instead of the Windows registry, which needs the installer and\n"
    "; administrator rights. 0 = the Windows registry\n"
    "portableRegistry=1\n"
    "\n"
    "\n"
    "[Advanced]\n"
    "\n"
    "; 1 = if the game's exe isn't the one this mod was made for (3.50, unprotected), the\n"
    "; mod turns itself off. 0 = patch anyway (only for a modified exe you know is the same\n"
    "; version): each patch site is still checked, and one that differs is left alone and\n"
    "; written to the log\n"
    "exeCheck=1\n"
    "\n"
    "; Write PUFrameFix.log next to this file (what was patched, and frame statistics\n"
    "; every logEverySeconds seconds). Turn it on when reporting a problem\n"
    "logToFile=0\n"
    "logEverySeconds=10\n"
    "\n"
    "; Write to the log where each frame's time goes (the game, the renderer, Direct3D,\n"
    "; the page flip), what the renderer does per frame, and where the game's main thread\n"
    "; spends its time, every logEverySeconds seconds. Writes the log even with logToFile=0\n"
    "profile=0\n"
    "\n"
    "\n"
    "[Registry]\n"
    "\n"
    "; Written by the game itself (portableRegistry=1). A DWORD is \"dword:N\"\n";

// The settings an existing file has (LoadConfig), and the ones it lacks: a file
// from an older version keeps its layout, and each setting it doesn't have yet
// is added at its end with the notes that stand above it in kIniText.
static char g_iniSeen[96][32]; static int g_iniSeenN = 0;
static bool IniHas(const char* key) {
    for (int i = 0; i < g_iniSeenN; i++) if (!_stricmp(g_iniSeen[i], key)) return true;
    return false;
}
static void IniSeen(const char* key) {
    if (g_iniSeenN < 96 && !IniHas(key)) lstrcpynA(g_iniSeen[g_iniSeenN++], key, 32);
}
static void AppendMissingKeys(const char* path) {
    FILE* a = nullptr;
    const char* notes = nullptr, *notesEnd = nullptr;   // the notes above the settings of this paragraph
    bool together = false;                        // the setting just above, under the same notes, was added
    for (const char* p = kIniText; *p; ) {
        const char* e = strchr(p, '\n');
        const char* next = e ? e + 1 : p + strlen(p);
        size_t len = (size_t)((e ? e : next) - p);
        if (*p == ';') { if (!notes) notes = p; }
        else if (!len || *p == '[') { notes = notesEnd = nullptr; together = false; }
        else {
            if (notes && !notesEnd) notesEnd = p;
            char key[64] = {};
            const char* eq = (const char*)memchr(p, '=', len);
            if (eq && (size_t)(eq - p) < sizeof(key)) memcpy(key, p, (size_t)(eq - p));
            if (key[0] && !IniHas(key)) {
                if (!a) {
                    a = fopen(path, "a");
                    if (!a) return;
                    fputs("\n\n; --- Settings this file didn't have yet, added by PUFrameFix v" PUFF_VERSION " ---\n", a);
                }
                if (!together) {
                    fputs("\n", a);
                    if (notes) fwrite(notes, 1, (size_t)(notesEnd - notes), a);
                }
                fwrite(p, 1, len, a); fputs("\n", a);
                together = true;
            } else together = false;
        }
        p = next;
    }
    if (a) fclose(a);
}

void LoadConfig() {
    GetModuleFileNameA(nullptr, g_gameDir, MAX_PATH);
    if (char* s = strrchr(g_gameDir, '\\')) s[1] = 0;
    snprintf(g_iniPath, sizeof g_iniPath, "%sPUFrameFix.ini", g_gameDir);
    FILE* f = fopen(g_iniPath, "r");
    if (!f) {
        f = fopen(g_iniPath, "w");
        if (f) { fputs(kIniText, f); fclose(f); }
        return;
    }
    char line[256];
    g_iniSeenN = 0;
    // (Sections don't matter: the game's own values in [Registry] match no setting.)
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '[' || line[0] == ';' || line[0] == '#' || line[0] == '\r' || line[0] == '\n') continue;
        char key[64] = {}, val[64] = {};
        int got = sscanf(line, " %63[^= \t] = %63s", key, val);
        if (got >= 1 && strchr(line, '=')) IniSeen(key);
        if (got < 2) continue;
        if      (!_stricmp(key, "interpolate"))          g_cfg.interpolate = atoi(val);
        else if (!_stricmp(key, "preciseTicks"))         g_cfg.preciseTicks = atoi(val);
        else if (!_stricmp(key, "targetFPS"))            g_cfg.targetFPS = atoi(val);
        else if (!_stricmp(key, "interpDelay"))          g_cfg.interpDelay = (float)atof(val);
        else if (!_stricmp(key, "maxStepDistance"))      g_cfg.maxStepDistance = (float)atof(val);
        else if (!_stricmp(key, "maxStepAngle"))         g_cfg.maxStepAngle = (float)atof(val);
        else if (!_stricmp(key, "widescreen"))           g_cfg.widescreen = atoi(val);
        else if (!_stricmp(key, "wsFixFOV"))             g_cfg.wsFixFOV = atoi(val);
        else if (!_stricmp(key, "wsMenus"))              g_cfg.wsMenus = atoi(val);
        else if (!_stricmp(key, "wsMenuResolution"))     g_cfg.wsMenuResolution = atoi(val);
        else if (!_stricmp(key, "wsUnlockResolutions"))  g_cfg.wsUnlockResolutions = atoi(val);
        else if (!_stricmp(key, "wsMenuFilter"))         g_cfg.wsMenuFilter = atoi(val);
        else if (!_stricmp(key, "wsRaceWidth"))          g_cfg.wsRaceWidth = atoi(val);
        else if (!_stricmp(key, "wsRaceHeight"))         g_cfg.wsRaceHeight = atoi(val);
        else if (!_stricmp(key, "wsRaceDepth"))          g_cfg.wsRaceDepth = atoi(val);
        else if (!_stricmp(key, "fovOffset"))            g_cfg.fovOffset = atoi(val);
        else if (!_stricmp(key, "fovOffsetInCar"))       g_cfg.fovOffsetInCar = atoi(val);
        else if (!_stricmp(key, "fovOffsetBumper"))      g_cfg.fovOffsetBumper = atoi(val);
        else if (!_stricmp(key, "fovOffsetChase"))       g_cfg.fovOffsetChase = atoi(val);
        else if (!_stricmp(key, "fovOffsetHeli"))        g_cfg.fovOffsetHeli = atoi(val);
        else if (!_stricmp(key, "fovHotkeys"))           g_cfg.fovHotkeys = atoi(val);
        else if (!_stricmp(key, "fovKeyUp"))             g_cfg.fovKeyUp = (int)strtol(val, nullptr, 0);
        else if (!_stricmp(key, "fovKeyDown"))           g_cfg.fovKeyDown = (int)strtol(val, nullptr, 0);
        else if (!_stricmp(key, "fovKeyReset"))          g_cfg.fovKeyReset = (int)strtol(val, nullptr, 0);
        else if (!_stricmp(key, "fovStep"))              g_cfg.fovStep = atoi(val);
        else if (!_stricmp(key, "alternatePixelCenter")) g_cfg.alternatePixelCenter = atoi(val);
        else if (!_stricmp(key, "dx7zBigBatches"))       g_cfg.dx7zBigBatches = atoi(val);
        else if (!_stricmp(key, "dx7zSkipSameState"))    g_cfg.dx7zSkipSameState = atoi(val);
        else if (!_stricmp(key, "noDrawSync"))           g_cfg.noDrawSync = atoi(val);
        else if (!_stricmp(key, "fixHardwareDetection")) g_cfg.fixHardwareDetection = atoi(val);
        else if (!_stricmp(key, "heapZero"))             g_cfg.heapZero = atoi(val);
        else if (!_stricmp(key, "fixDriverPicture"))     g_cfg.fixDriverPicture = atoi(val);
        else if (!_stricmp(key, "safeTerminate"))        g_cfg.safeTerminate = atoi(val);
        else if (!_stricmp(key, "safeTimers"))           g_cfg.safeTimers = atoi(val);
        else if (!_stricmp(key, "gameThreadsOneCore"))   g_cfg.gameThreadsOneCore = atoi(val);
        else if (!_stricmp(key, "widenAffinity"))        g_cfg.widenAffinity = atoi(val);
        else if (!_stricmp(key, "unlockQuickRace"))      g_cfg.unlockQuickRace = atoi(val);
        else if (!_stricmp(key, "portableInstall"))      g_cfg.portableInstall = atoi(val);
        else if (!_stricmp(key, "portableRegistry"))     g_cfg.portableRegistry = atoi(val);
        else if (!_stricmp(key, "exeCheck"))             g_cfg.exeCheck = atoi(val);
        else if (!_stricmp(key, "logToFile"))            g_cfg.logToFile = atoi(val);
        else if (!_stricmp(key, "logEverySeconds"))      g_cfg.logEverySeconds = atoi(val);
        else if (!_stricmp(key, "profile"))              g_cfg.profile = atoi(val);
    }
    fclose(f);
    AppendMissingKeys(g_iniPath);
}

// One setting's line rewritten in place (the FOV hotkeys' results). Called by
// the writer thread; the [Registry] writes take the same lock. The file is
// left alone if it doesn't fit the buffer.
void ReplaceIniLine(const char* key, int value) {
    if (!g_iniPath[0]) return;
    EnterCriticalSection(&g_iniLock);
    FILE* f = fopen(g_iniPath, "r");
    if (!f) { LeaveCriticalSection(&g_iniLock); return; }
    static char buf[32768];
    size_t n = 0; char line[256]; bool done = false, full = false; size_t kl = strlen(key);
    while (fgets(line, sizeof(line), f)) {
        char out[256];
        const char* p = line; while (*p == ' ' || *p == '\t') p++;
        if (!done && !_strnicmp(p, key, kl) && (p[kl] == '=' || p[kl] == ' ' || p[kl] == '\t')) {
            snprintf(out, sizeof(out), "%s=%d\n", key, value); done = true;
        } else snprintf(out, sizeof(out), "%s", line);
        size_t l = strlen(out);
        if (n + l < sizeof(buf)) { memcpy(buf + n, out, l); n += l; } else full = true;
    }
    fclose(f);
    if (!done) Logf("ini: %s not found (left unchanged)\n", key);
    else if (full) Logf("ini: too big to update %s (left unchanged)\n", key);
    else if ((f = fopen(g_iniPath, "w"))) { fwrite(buf, 1, n, f); fclose(f); }
    LeaveCriticalSection(&g_iniLock);
}
