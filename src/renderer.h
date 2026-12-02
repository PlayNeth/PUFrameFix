// What the other parts use from renderer.cpp.
#pragma once
#include "common.h"

// The menus' mapping: every pre-transformed vertex, clip rectangle and clear the
// game makes is moved from its 640x480 to this place on the real screen.
struct MenuMap { float sx = 1, sy = 1, ox = 0, oy = 0; };
extern volatile bool g_mapOn;           // the menus are being mapped now
extern MenuMap g_map;
extern int g_realW, g_realH, g_realBpp; // the display mode set last
extern bool g_dx7z;                     // the renderer is the 3.50 dx7z.dll (the mapping needs it)

// A row of the renderer's mode table: { w, h, bpp, ?, flags, pages, depth pages, ... }
const int* ModeRow(int idx);
int ModeCount();

// widescreen.cpp decides which mode a mode change sets (0 = the one asked for).
extern int (*g_pickMode)(int asked);

void InstallRenderer();    // alternatePixelCenter, and the driver hooks the menus' mapping needs
