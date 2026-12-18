# PUFrameFix

An unlocked frame rate with smooth interpolation, and widescreen, for **Need for Speed: Porsche Unleashed** on PC.

The game simulates at a fixed 64 Hz and only draws a frame after each simulation step. PUFrameFix draws at your display's refresh rate and blends motion between steps, so the game is smooth at 60, 120, 144 Hz and higher. It also adds Hor+ widescreen, menus at your resolution, per-camera field of view and every car and track in Quick Race, and fixes the game's trouble on today's Windows. It's a single file, `PUFrameFix.asi`, and it doesn't touch the game's files on disk.

---

## Contents

- [Requirements](#requirements)
- [Installing](#installing)
- [Uninstalling](#uninstalling)
- [What it changes](#what-it-changes)
- [Settings](#settings)
- [Files the mod creates](#files-the-mod-creates)
- [Troubleshooting](#troubleshooting)
- [Building from source](#building-from-source)
- [How PUFrameFix is made](#how-puframefix-is-made)
- [License](#license)

---

## Requirements

- **Need for Speed: Porsche Unleashed** for PC, with the **3.50 patch** and its exe without the CD protection (tested with SHA-1 `c3f65190400b915e59de1f90e114dbcbbbd6f1ab`). The exe protected by SafeDisc isn't supported. On an exe that isn't 3.50, the mod turns itself off.
- An **ASI loader**, such as [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader), installed as `dinput.dll`.
- The game's **Direct3D renderer**, the 3.50 patch's `drivers\dx7z.dll` (the game's default). It runs on Windows' own DirectDraw, on Wine's, or on a wrapper such as [dd2d9](https://github.com/PlayNeth/dd2d9). On other renderers the menus stay 640×480 and `alternatePixelCenter` is off.

It runs on Windows, and on Linux through Wine or Proton.

## Installing

1. Put Ultimate ASI Loader's `dinput.dll` in the game's folder. Under Wine or Proton, also set `WINEDLLOVERRIDES="dinput=n,b"`.
2. Copy **`PUFrameFix.asi`** into the game's folder, or into the loader's `scripts` folder.
3. Start the game.

On the first start the mod creates `PUFrameFix.ini`, with every setting explained, in the game's folder. To check it's working, set `logToFile=1` in the INI and look in `PUFrameFix.log`: its first line names the mod's version and settings.

## Uninstalling

Delete `PUFrameFix.asi`, and the ASI loader if nothing else uses it. You can also delete `PUFrameFix.ini` and `PUFrameFix.log`. With `portableRegistry=1` the game's settings are in `PUFrameFix.ini`, not in the Windows registry: without the mod, the game no longer finds them.

---

## What it changes

Almost everything can be switched off or adjusted in `PUFrameFix.ini`.

### Frame rate and timing

- **Unlocked frame rate with interpolation:** races are drawn at your display's refresh rate, with the cars and the camera blended between simulation steps.
- **A precise game timer:** the game's 128 Hz timer runs from a high-resolution clock instead of the original 1 ms timer chain, so steps arrive evenly.
- **Looking back in the chase view is a clean cut:** the view no longer swings through the car or jumps ahead and back.

### Performance

- **No wait for the graphics card:** before each race frame the game waited until the card had finished the one before, so the two took turns. They now work at the same time, which can double the frame rate on integrated graphics.
- **Fewer draw calls:** the renderer (`dx7z.dll`) no longer sets render states Direct3D already has, nor ends its batch of triangles for them, and its batches use all of their room instead of a quarter.
- **A built-in profiler** (`profile=1`) writes to the log where each frame's time goes, for reports on slow machines.

### Widescreen

- **The 3D view is Hor+:** the 4:3 vertical view stays, and you see more at the sides. The HUD and the rear-view mirror stay in place.
- **Menus** run at the resolution of your last race, shown 4:3 in the middle or stretched, instead of switching the display to 640×480. The resolution is remembered from one start to the next; the game itself starts at 640×480 every time.
- **The intro movies and the loading screen** are placed with the menus.
- **Enlarged menus are smoothed** (bilinear) instead of showing uneven pixels.
- **Every resolution in the options:** the renderer listed only the first 30 display modes it was given, small and 16-bit ones included, so on displays with many modes the larger 32-bit ones were missing.

### Camera

- **Field of view per camera:** in-car, bumper, chase and helicopter views can each be widened.
- **Hotkeys in a race:** F8 widens the current camera's view, F7 narrows it and F6 resets it. Changes are saved to the INI.

### Gameplay

- **Every car and track in Quick Race:** every car and track can be picked in Quick Race and the other races outside Evolution, without unlocking them in Evolution first. Evolution and your save are left as they are.

### Fixes for today's PCs

- **No more random crash in the player profile:** the picture converter the game uses for the driver's picture (`gimme.dll`) read past the end of its own copies of a picture.
- **Hardware detection:** the game reads today's CPU speeds and memory sizes wrong and picks its lowest defaults, such as low audio quality and low textures. It's now told a speed and memory size it can count. The driver's gear-shift animation also plays at its proper speed.
- **Heap memory comes zeroed,** as fresh memory often was on Windows 9x. The game reads some of its memory before writing it, which goes wrong on NT-based Windows.
- **The game's threads run on one CPU core,** while the system's threads keep the others. The game's code was written for one CPU.
- **Ending a thread is made safe:** the game ends some of its threads by force, which could freeze it on more than one core.
- **The sound timer gets its CPU registers back,** as Windows up to XP gave them back. Windows 10 and 11 crash after a timer that doesn't keep them.
- **Sharp 2D:** on Direct3D, menus, HUD and text land exactly on the pixels.

### Portable install

- **The game runs from its own folder:** `install.txt` is read from it (the full install's list is used when there's none), and a missing `fe.txt` is written.
- **No registry needed:** the game's settings (renderer, resolution, language...) are kept in `PUFrameFix.ini` instead of the Windows registry, which needs the installer and administrator rights. The game folder can be copied or moved.

---

## Settings

**`PUFrameFix.ini`** is in the game's folder. It is grouped into sections and every setting has a note saying what it does. A file from an older version keeps its layout (new settings are added at its end); delete it to get a fresh one. The settings:

| Setting | Default | What it does |
|---|---|---|
| `interpolate` | `1` | Draws at the refresh rate, blending motion between simulation steps. |
| `preciseTicks` | `1` | Runs the game's 128 Hz timer from a precise clock (needed for smooth blending). |
| `targetFPS` | `0` | Frame limiter; `0` is off (use v-sync). Without v-sync, set it to your refresh rate. |
| `interpDelay` | `1.0` | How many steps behind the newest one frames are drawn; raise it to `1.5` if you see hitches. |
| `maxStepDistance`, `maxStepAngle` | `10`, `90` | Movement bigger than this in one step (metres, degrees) isn't blended: resets and camera cuts. |
| `fovOffset` | `0` | Degrees added to every race camera's view. `fovOffsetInCar`, `fovOffsetBumper`, `fovOffsetChase` and `fovOffsetHeli` set single cameras. Replays and the rear-view mirror keep the game's own. |
| `fovHotkeys` | `1` | The F8 / F7 / F6 hotkeys in a race. `fovKeyUp`, `fovKeyDown`, `fovKeyReset` and `fovStep` change the keys and the step. |
| `alternatePixelCenter` | `1` | Direct3D: every 2D vertex is moved half a pixel up and left, so menus, HUD and text come out sharp. |
| `noDrawSync` | `1` | Races don't wait for the graphics card to finish each frame before preparing the next (the game's DRAWSYNC). |
| `dx7zSkipSameState` | `1` | The renderer doesn't set a state Direct3D already has, nor draw its batch for it. |
| `dx7zBigBatches` | `1` | The renderer's batches use all of their room (four times the vertices). |
| `widescreen` | `1` | Master switch for the widescreen features. |
| `wsFixFOV` | `1` | The Hor+ 3D view. |
| `wsMenuFilter` | `1` | Menus enlarged by `wsMenus` (resolutions taller than 480) are smoothed (bilinear), the loading screen too, instead of showing uneven pixels. |
| `wsUnlockResolutions` | `1` | Every resolution from 640×480 up in the game's options, 32-bit first. The renderer kept only the first 30 modes the display listed, so on displays with many modes the larger 32-bit ones were missing. |
| `wsMenus` | `1` | `1` menus 4:3 in the middle, `2` stretched, `0` the original 640×480. |
| `wsMenuResolution` | `1` | `1` menus at the resolution chosen in the game's options (at startup, the one used last time), `2` at the desktop's. |
| `unlockQuickRace` | `1` | Every car and track in Quick Race; Evolution and the save are left as they are. |
| `gameThreadsOneCore` | `1` | The game's own threads (main, sound, streaming) run on one CPU core. The system's threads keep the other cores. |
| `widenAffinity` | `1` | If the whole game was started on one core (`taskset`, a launcher option, a wrapper's single-core option), it gets all cores back and only its own threads stay on one. Needs `gameThreadsOneCore=1`. |
| `fixHardwareDetection` | `1` | CPU speed and memory sizes the game can count, and the gear-shift animation at its speed. |
| `fixDriverPicture` | `1` | The player profile no longer crashes the game at random: the picture converter it uses read past the end of its copies of a picture. |
| `heapZero` | `1` | The game's heap memory comes zeroed. |
| `safeTerminate` | `1` | A thread the game ends gets a moment to end by itself, and is never killed while it holds the lock every thread needs to start or end. |
| `safeTimers` | `1` | The game's sound timer gets back the CPU registers it should have kept. |
| `portableInstall` | `1` | `install.txt` and `fe.txt` from the game's folder. |
| `portableRegistry` | `1` | The game's settings kept in the INI's `[Registry]` section instead of the Windows registry. |
| `exeCheck` | `1` | Turns the mod off if the exe differs; `0` patches anyway (only for a modified exe you know is the same version). |
| `logToFile` | `0` | `1` writes `PUFrameFix.log`, with frame statistics every `logEverySeconds` seconds. |
| `profile` | `0` | `1` adds to the log where each frame's time goes (the game, the renderer, Direct3D, the page flip) and where the game's main thread spends it. |

[CHANGELOG.md](CHANGELOG.md) has the version history.

## Files the mod creates

All in the game's folder:

| File | |
|---|---|
| `PUFrameFix.ini` | Settings. The mod also saves your FOV hotkey changes and your race resolution there, and with `portableRegistry=1` the game's own settings. |
| `PUFrameFix.log` | What the mod did, with `logToFile=1`; send it with any bug report. |
| `fe.txt` | Only if it was missing (`portableInstall=1`). |

## Troubleshooting

- **Nothing changed:** the ASI loader isn't loading. Check that `dinput.dll` is in the game's folder (and the `WINEDLLOVERRIDES` line under Wine), and that `PUFrameFix.asi` is in the game's folder or the loader's `scripts` folder. With `logToFile=1`, a missing `PUFrameFix.log` confirms it.
- **The log says the exe isn't the supported 3.50, and the mod is off:** your exe isn't the 3.50 patch's without CD protection. The mod leaves the game alone to be safe.
- **The menus stay 640×480 at the first start:** they take the resolution of your last race. Play one race, and from then on they use it.
- **Occasional hitches:** raise `interpDelay` to `1.5`.
- **Tearing, or the frame rate runs too high:** turn on v-sync, or set `targetFPS` to your refresh rate.
- **Something feels off:** most features can be switched off in the INI one at a time. Please report bugs with your `PUFrameFix.log` (`logToFile=1`).

## Building from source

The source is `PUFrameFix.cpp` and the files under `src/`: one `.cpp` for each area of the mod, each with a header (`.h`) for what the other files use. It is built with MinGW-w64, 32-bit, from the repository's folder:

```
i686-w64-mingw32-g++ -std=c++17 -O2 -shared -s -static-libgcc -static-libstdc++ \
  -o PUFrameFix.asi PUFrameFix.cpp src/*.cpp -lwinmm
```

## How PUFrameFix is made

PUFrameFix is built with AI assistance for reverse engineering the game's executable and writing a good part of the code. I direct the changes, review them and test them in the actual game on Windows and Wine, with EXE checks, logging and crash diagnostics.

## License

GPL-3.0. See [LICENSE](LICENSE). Need for Speed: Porsche Unleashed is © Electronic Arts; this mod contains no game files.
