// INI configuration loading.
#pragma once
#include "core.h"

struct Config {
    int enabled;
    int logEnabled;
    int forceHooks;
    char backend[16];
    int sapiRate;
    int sapiVolume;
    int braille;
    int dedupeMs;
    int debounceMs;
    int batchQuietMs;
    int burstWindowMs;
    int batchSuppressMs;
    int dialogMs;
    int statusVk;
    int repeatVk;
    int muteVk;
    int langPref;
};
extern Config g_cfg;
void LoadConfig();
