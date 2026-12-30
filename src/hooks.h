// Game version verification, Scaleform hooks and screen-load hook.
#pragma once
#include "core.h"

extern bool g_versionOk;
extern bool g_hooksAllowed;
void VerifyGameVersion();
void InstallHooks();
void HooksTick(DWORD now);
