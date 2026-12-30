// Per-screen accessibility readers and speech assembly.
#pragma once
#include "core.h"

void FeedReader(const char* inst, const wchar_t* keyW, const wchar_t* rawResult);
void OnPhysicalKeyDown(int vk);
bool ReaderFlush(wchar_t* out, int outCap, bool* nonInterrupt, DWORD now);
void ReaderInitDefaults();
void OnScreenChanged(int screenId, DWORD now);
void ReaderOnCallScreenMenuInit();
void ReaderOnSetTransitionMenu();
void ReaderOnSetContinueCount();
void ReaderOnSetControllerSetting(int p1, int p2);
void ReaderOnSetResultTransitionMenu();
void ReaderOnSetMyBustupCharacterNo();
void ReaderOnSetKeyDataPrint(int v);
void ReaderOnSetTeamOrder(const int vals[4]);
void ReaderOnSetSoundSE(const char* snd);
void ReaderSetResultRank(const char* utf8);
bool ReaderScreenMenuQueryWanted();
void ReaderSetScreenMenuVisible(bool open);
void ReaderSetBattleCaharaArg(int v);
void ReaderSetBattleCaharaResult(int v);
void ReaderSetOrderTeamId(int team, int slot, int id);
void ReaderCancelSpeech();
void ReaderOnGalleryPage(int tab, int cate, int minpos, int maxpos);
void ReaderSetGalleryLock(int id, int locked);
void ReaderSetSystemMessageKey(const wchar_t* key, bool open);
void ReaderOnSystemMessageClose();
