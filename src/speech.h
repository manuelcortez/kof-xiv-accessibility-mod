// Screen reader output (Tolk) and SAPI5 fallback.
#pragma once
#include "core.h"

extern wchar_t g_reader[64];
extern char g_backendUsed[32];
extern wchar_t g_lastSpoken[1024];
extern DWORD g_lastSpokenTick;
extern CRITICAL_SECTION g_speechCs;

void SpeechInit();
void SpeechSilence();
void Speak(const wchar_t* text, bool interrupt, bool dedupe = false);
void SpeechDrain();
