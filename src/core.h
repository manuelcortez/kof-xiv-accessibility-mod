// Core Win32 helpers, logging and shared process state.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <objbase.h>
#include <sapi.h>
#include <bcrypt.h>
#include <stdarg.h>
#include <stdint.h>

extern HMODULE g_self;
extern wchar_t g_dir[MAX_PATH];
extern wchar_t g_logPath[MAX_PATH];
extern HANDLE g_logHandle;
extern CRITICAL_SECTION g_logCs;
extern volatile LONG g_stop;
extern volatile LONG g_muted;
extern volatile LONG g_logDisabled;
extern uintptr_t g_base;
extern volatile LONG g_curScreenId;

void JoinPath(wchar_t* out, int cch, const wchar_t* dir, const wchar_t* suffix);
void WideToUtf8(const wchar_t* w, char* out, int outSize);
void Log(const char* fmt, ...);
int FormatString(char* out, int cap, const char* fmt, ...);
const char* Hex64(char* out, uintptr_t v);
bool SafeMem(const void* p, void* out, size_t len);
bool SafeReadStr(const char* p, char* out, int outMax);
bool SafeReadWStr(const wchar_t* p, wchar_t* out, int outMax);
void Sanitize(char* s);
bool KeyIs(const wchar_t* a, const wchar_t* b);
bool KeyStarts(const wchar_t* s, const wchar_t* pref);
bool KeyContains(const wchar_t* s, const wchar_t* sub);
bool LooksLikeTranslationKey(const wchar_t* s);
struct MenuEvt { wchar_t key[96]; wchar_t text[128]; };
const MenuEvt* MenuEvtPickInitial(const MenuEvt* evts, int count, const wchar_t* preferredKey);
const MenuEvt* MenuEvtPickNew(const MenuEvt* evts, int count, const wchar_t* currentKey);
void WCatN(wchar_t* dst, int cap, const wchar_t* src);
void WFormatN(wchar_t* out, int cap, const wchar_t* fmt, ...);
template <size_t N>
inline void WCat(wchar_t (&dst)[N], const wchar_t* src) { WCatN(dst, (int)N, src); }
template <size_t N, typename... Args>
inline void WFormat(wchar_t (&dst)[N], const wchar_t* fmt, Args... args) {
    WFormatN(dst, (int)N, fmt, args...);
}
