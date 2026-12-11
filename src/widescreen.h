// What the other parts use from widescreen.cpp.
#pragma once
#include "common.h"

void InstallWidescreen();    // widescreen, wsFixFOV
void PatchDx7zModes(HMODULE dx7z);   // wsUnlockResolutions, once the renderer is loaded
// Hor+ on a view's half angle (degrees), where the camera's FOV is set (fov.cpp's FovApply).
float WsWidenHalf(float halfDeg);
