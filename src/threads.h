// What the other parts use from threads.cpp.
#pragma once
#include "common.h"

void InstallGameThreadsOneCore();   // gameThreadsOneCore, widenAffinity
void AffinityWatch();               // the writer thread, once a second
