# PUFrameFix changelog

PUFrameFix is an ASI plugin for **Need for Speed: Porsche Unleashed** (3.50 patch, exe without CD protection):
- frame-rate unlock with interpolation;
- precise game timing;
- Hor+ widescreen, and menus at your resolution;
- per-camera FOV;
- every car and track in Quick Race;
- fixes for today's Windows and CPUs;
- a portable install.

On any other exe, the mod leaves the game alone.

Tested renderer: Direct3D 7 (`dx7z.dll`, the 3.50 patch's driver), on Wine's DirectDraw and on dd2d9.

---

## 0.2.0: faster races, a clean look back

### Performance

- **Races no longer wait for the graphics card** (`noDrawSync`, `[Graphics]` section). Before drawing each race frame, the game had the renderer lock the screen and let go of it (its DRAWSYNC setting), which waits until the graphics card has finished the frame before and, under a wrapper, copies the whole screen back from it. The game and the card took turns, and on integrated graphics that wait was half of every frame. The call is now skipped, so the game prepares a frame while the card draws the one before: on a UHD 620 at 1366x768, races went from about 60 to about 120 fps.
- **Fewer draw calls** (`dx7zSkipSameState`). The renderer (`dx7z.dll`) sets every render state and texture stage state the game asks for, even one Direct3D already has, and draws the triangles it has gathered before each one. A state that's already set is now skipped, and the batch goes on.
- **Fuller batches** (`dx7zBigBatches`). The renderer's batches were full at a quarter of their room: it counted the room in 4-byte units and the vertices in bytes. They now use all of it.
- **A profiler** (`profile`, `[Advanced]` section). Writes to the log every `logEverySeconds` seconds where a frame's time goes (the simulation, the game's own drawing, the renderer, Direct3D, the page flip), what the renderer does per frame, and where the game's main thread spends its time. It writes the log even with `logToFile=0`.

### Fixed

- **Looking back in the chase view stuttered.** Looking back moves the chase camera to the other side of the car a step before it turns, and when letting go, that move could be short enough to be blended: for a frame the camera passed through the car. Chase cameras are now judged by where they are around the car, so looking back is a clean cut.
- **Camera cuts jumped ahead and back.** A frame that couldn't be blended (a camera cut, a car's reset) was drawn at the newest step, one to two steps ahead of the frames around it. It's now drawn at the step nearest its own time, and a camera switch is shown when that time reaches it.

## 0.1.2: no more wedges in the sky

### Fixed

- **Wedges in the sky at the edges of the view** with Hor+ (`wsFixFOV`). The wider view was only handed to the 3D projection, while the sky and parts of the scenery were still made for the 4:3 view, so wedges of the sky showed at the sides until the camera turned. The wider view is now set where the camera's field of view is, as a `fovOffset` is, so all of them get it, and the sky's horizon is drawn across the whole wider view.

## 0.1.1: every resolution, smoother menus, the player profile crash

### Fixed

- **The player profile crashed the game at random** (`fixDriverPicture`, `[Fixes]` section). For the driver's picture the game has `gimme.dll`, EA's picture converter, take it out of `AllDrivr.fsh` (or the player's own picture). `gimme.dll` made its working copies of a picture smaller than the picture's data, and read past their end; when what it found there looked like a large count, it ran off the end of its memory. Its copies are now made at their full size and cleared.

### New

- **Every resolution in the options** (`wsUnlockResolutions`, `[Widescreen]` section). The renderer (`dx7z.dll`) keeps the first 30 display modes it's given, and Windows lists the 16-bit and the small ones first, so on displays with many modes the larger 32-bit ones never made it into the list. It now gets every size from 640x480 up, each once, 32-bit first, and the largest in 16-bit too for the menus.
- **Smoother enlarged menus** (`wsMenuFilter`). Menus enlarged by `wsMenus` to a size that isn't a whole multiple of 640x480 showed uneven pixels. They're now filtered (bilinear), pictures cut into tiles stay seamless, pictures with see-through parts keep clean edges, and the loading screen is smoothed too.

### Changed

- **Logging is off by default** (`logToFile=0`). An INI from 0.1.0 keeps its setting. Turn it on to check the mod or to report a problem.
- **The crash log names the module** a crash happened in, with its offset, and the module of each return address on the stack, one line each.

## 0.1.0: first release

### Frame rate and timing

- **Unlocked frame rate with interpolation** (`interpolate`, `targetFPS`, `interpDelay`, `maxStepDistance`, `maxStepAngle`; `[Frame rate]` section). The game runs its simulation at 64 steps a second and drew a frame only after each step, so races were capped at 64 fps. Races are now drawn at the display's refresh rate, with the cars and the cameras blended between steps. Resets and camera cuts aren't blended.
- **A precise game timer** (`preciseTicks`). The game's 128 Hz timer was a chain of one-shot 1 ms Windows timers, so steps came unevenly. It now runs from a high-resolution clock on an exact grid, and the interpolation takes its step length from that grid.

### Widescreen

- **Hor+ in races** (`widescreen`, `wsFixFOV`; `[Widescreen]` section). The game stretched its 4:3 view to the screen's width. The 4:3 view's height is now kept, and you see more at the sides. The HUD and the rear-view mirror stay where they belong.
- **Menus at your resolution** (`wsMenus`, `wsMenuResolution`). The game switched the display to 640×480 for its menus. They now run at the resolution of your last race, shown 4:3 in the middle (`wsMenus=1`) or stretched (`wsMenus=2`). `wsMenuResolution=2` uses the desktop's resolution instead.
  - The game starts at 640×480 every time and never saves the race resolution. The mod keeps it in the INI (`wsRaceWidth`, `wsRaceHeight`, `wsRaceDepth`), so the menus open at it from the first screen.
  - The intro movies and the loading screen on the way back from a race are placed with the menus.

### Camera

- **Field of view per camera** (`fovOffset`, `fovOffsetInCar`, `fovOffsetBumper`, `fovOffsetChase`, `fovOffsetHeli`; `[Camera]` section): degrees added to the game's view, for every race camera or one at a time. Replays and the rear-view mirror keep the game's own.
- **Hotkeys in a race** (`fovHotkeys`, `fovKeyUp`, `fovKeyDown`, `fovKeyReset`, `fovStep`): F8 widens the current camera's view, F7 narrows it and F6 resets it. Changes are saved to the INI.

### Gameplay

- **Every car and track in Quick Race** (`unlockQuickRace`; `[Gameplay]` section). Every car and track can be picked in Quick Race and the other races outside Evolution, without unlocking them in Evolution first. Evolution and the save are left as they are.

### Fixes

- **Hardware detection** (`fixHardwareDetection`; `[Fixes]` section). The game measures today's CPU speeds and memory sizes wrong and picked its lowest defaults, such as low audio quality and low textures. It's now told a CPU speed of up to 2 GHz and memory sizes of up to 2 GB. The driver's gear-shift animation, timed with the CPU's clock, also plays at its proper speed.
- **Heap memory comes zeroed** (`heapZero`). On Windows 9x, fresh heap memory was often zeroed; since NT it can hold what other code left there, and the game reads some of its memory before writing it. The memory the game and its renderer take from the heap now comes zeroed, as dd2d9 does it, so the game no longer depends on one particular wrapper for this.
- **Safe thread ending** (`safeTerminate`). The game ends some of its threads by force. On more than one core, a thread could be caught in the middle of its ending, holding the lock every thread needs to start or end, and the game froze. The thread now gets a moment to end by itself, and is never killed while holding that lock.
- **The sound timer gets its registers back** (`safeTimers`). Windows up to XP gave a timer callback back the CPU registers it should have kept; Windows 10 and 11 crash after a callback that doesn't keep them. The game's sound timer now gets them back.
- **Sharp 2D on Direct3D** (`alternatePixelCenter`; `[Graphics]` section). Every 2D vertex is moved half a pixel up and left, so menus, HUD, gauges and text land exactly on the pixels.

### Sound

- **The game's threads on one CPU core** (`gameThreadsOneCore`, `widenAffinity`; `[Sound]` section). The game's own threads (main, sound, streaming) run on one core, as its code was written for one CPU; the system's threads, DirectSound's mixer among them, keep the other cores. If the whole game was started on one core, or something pins it to one later (a launcher option, a wrapper's single-core option), it gets all cores back and only its own threads stay on one.

### Portable install

- **The game runs from its own folder** (`portableInstall`; `[Portable]` section). `install.txt` is read from the game's folder, and when there's none the full install's list is used. A missing `fe.txt` is written.
- **No registry needed** (`portableRegistry`). The game's settings (renderer, resolution, language...) are kept in the INI's `[Registry]` section instead of the Windows registry, which needs the installer and administrator rights.

### Other

- **`PUFrameFix.ini`** follows the layout of HSFrameFix and HPFrameFix: sections, a note for each setting, and settings an older file lacks added at its end.
- **`PUFrameFix.log`**: what was patched, frame statistics every `logEverySeconds` seconds, and the game's fatal errors, crashes and exits.
- **`exeCheck`**: on an exe that isn't the supported 3.50, the mod turns itself off; `0` patches anyway, each patch site still checked.
