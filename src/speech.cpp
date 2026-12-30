#include "speech.h"
#include "config.h"
#include "text.h"

// ---- Speech (Tolk x64 + SAPI5 fallback) ------------------------------------
typedef void (__cdecl *TolkVoidFn)(void);
typedef bool (__cdecl *TolkBoolFn)(void);
typedef void (__cdecl *TolkTrySAPIFn)(bool);
typedef const wchar_t* (__cdecl *TolkDetectFn)(void);
typedef bool (__cdecl *TolkOutputFn)(const wchar_t*, bool);
typedef bool (__cdecl *TolkSilenceFn)(void);
typedef bool (__cdecl *TolkSpeakFn)(const wchar_t*, bool);
typedef bool (__cdecl *TolkBrailleFn)(const wchar_t*);

HMODULE g_tolk = nullptr;
TolkVoidFn g_tolkLoad = nullptr;
TolkVoidFn g_tolkUnload = nullptr;
TolkBoolFn g_tolkIsLoaded = nullptr;
TolkTrySAPIFn g_tolkTrySAPI = nullptr;
TolkDetectFn g_tolkDetect = nullptr;
TolkOutputFn g_tolkOutput = nullptr;
TolkSpeakFn g_tolkSpeak = nullptr;
TolkBrailleFn g_tolkBraille = nullptr;
TolkSilenceFn g_tolkSilence = nullptr;
bool g_useTolk = false;
bool g_useSapi = false;
ISpVoice* g_sapiVoice = nullptr;
const GUID kClsidSpVoice = { 0x96749377, 0x3391, 0x11D2, { 0x9E, 0xE3, 0x00, 0xC0, 0x4F, 0x79, 0x73, 0x96 } };
const GUID kIidISpVoice  = { 0x6C44DF74, 0x72B9, 0x4992, { 0xA1, 0xEC, 0xEF, 0x99, 0x6E, 0x04, 0x22, 0xD4 } };
wchar_t g_reader[64] = L"desconocido";
char g_backendUsed[32] = "ninguno";
wchar_t g_lastSpoken[1024] = { 0 };
DWORD   g_lastSpokenTick = 0;
CRITICAL_SECTION g_speechCs;

// All speech output is queued and dispatched from the mod worker thread
// (SAPI5 SpVoice is apartment-threaded; game callbacks call Speak() from the game thread).
struct SpeechOut { wchar_t text[1024]; bool interrupt; };
static const int SPEECH_QCAP = 32;
static SpeechOut g_outQ[SPEECH_QCAP];
static int g_outHead = 0, g_outTail = 0, g_outCount = 0;


void SpeechInit() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool preferSapi = (lstrcmpA(g_cfg.backend, "sapi") == 0);
    bool allowTolk = !preferSapi;
    bool allowSapi = (lstrcmpA(g_cfg.backend, "tolk") != 0);
    if (allowTolk) {
        wchar_t tolkPath[MAX_PATH];
        JoinPath(tolkPath, MAX_PATH, g_dir, L"\\Tolk.dll");
        g_tolk = LoadLibraryW(tolkPath);
        if (!g_tolk) {
            DWORD e = GetLastError();
            Log("LoadLibrary(Tolk.dll) failed err=%lu", e);
        } else {
            g_tolkLoad     = (TolkVoidFn)GetProcAddress(g_tolk, "Tolk_Load");
            g_tolkUnload   = (TolkVoidFn)GetProcAddress(g_tolk, "Tolk_Unload");
            g_tolkIsLoaded = (TolkBoolFn)GetProcAddress(g_tolk, "Tolk_IsLoaded");
            g_tolkTrySAPI  = (TolkTrySAPIFn)GetProcAddress(g_tolk, "Tolk_TrySAPI");
            g_tolkDetect   = (TolkDetectFn)GetProcAddress(g_tolk, "Tolk_DetectScreenReader");
            g_tolkOutput   = (TolkOutputFn)GetProcAddress(g_tolk, "Tolk_Output");
            g_tolkSpeak    = (TolkSpeakFn)GetProcAddress(g_tolk, "Tolk_Speak");
            g_tolkBraille  = (TolkBrailleFn)GetProcAddress(g_tolk, "Tolk_Braille");
            g_tolkSilence  = (TolkSilenceFn)GetProcAddress(g_tolk, "Tolk_Silence");
            if (!g_tolkLoad || (!g_tolkOutput && !g_tolkSpeak)) {
                Log("Tolk.dll: missing exports; unloading");
                FreeLibrary(g_tolk);
                g_tolk = nullptr;
            } else {
                // Backend=tolk: let Tolk itself fall back to SAPI as last resort.
                if (!allowSapi && g_tolkTrySAPI) g_tolkTrySAPI(true);
                if (g_tolkLoad) g_tolkLoad();
                const wchar_t* sr = g_tolkDetect ? g_tolkDetect() : nullptr;
                bool haveReader = (sr && sr[0]);
                if (haveReader) lstrcpynW(g_reader, sr, 64);
                else if (!allowSapi) lstrcpynW(g_reader, L"SAPI", 64);
                if (haveReader || !allowSapi) {
                    g_useTolk = true;
                    lstrcpynA(g_backendUsed, haveReader ? "Tolk" : "Tolk (SAPI)", 32);
                }
            }
        }
    }
    if (!g_useTolk && allowSapi) {
        ISpVoice* voice = nullptr;
        HRESULT hr = CoCreateInstance(kClsidSpVoice, nullptr, CLSCTX_ALL, kIidISpVoice, (void**)&voice);
        if (hr >= 0 && voice) {
            voice->SetRate(g_cfg.sapiRate);
            voice->SetVolume((USHORT)g_cfg.sapiVolume);
            g_sapiVoice = voice;
            g_useSapi = true;
            lstrcpynW(g_reader, L"SAPI5", 64);
            lstrcpynA(g_backendUsed, "SAPI5", 32);
        } else {
            Log("SAPI5 init failed hr=0x%08x", (unsigned)hr);
        }
    }
    char rb[64];
    WideToUtf8(g_reader, rb, sizeof(rb));
    Log("Speech: backend=%s reader=%s braille=%d sapiRate=%d sapiVol=%d",
        g_backendUsed, rb, g_cfg.braille, g_cfg.sapiRate, g_cfg.sapiVolume);
}

static void SpeakDispatch(const wchar_t* text, bool interrupt) {
    if (!text || !text[0]) return;
    int ok = 0;
    if (g_useTolk) {
        if (g_cfg.braille && g_tolkOutput) ok = g_tolkOutput(text, interrupt) ? 1 : 0;
        else if (g_tolkSpeak) ok = g_tolkSpeak(text, interrupt) ? 1 : 0;
        else if (g_tolkOutput) ok = g_tolkOutput(text, interrupt) ? 1 : 0;
    } else if (g_useSapi && g_sapiVoice) {
        DWORD flags = SPF_ASYNC | SPF_IS_NOT_XML;
        if (interrupt) flags |= SPF_PURGEBEFORESPEAK;
        ok = (g_sapiVoice->Speak(text, flags, nullptr) >= 0) ? 1 : 0;
    }
    char u8[1024];
    WideToUtf8(text, u8, sizeof(u8));
    Log("[speak ok=%d] %s", ok, u8);
}

void SpeechSilence() {
    if (g_useTolk && g_tolkSilence) g_tolkSilence();
    else if (g_useSapi && g_sapiVoice) g_sapiVoice->Speak(L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
}

void Speak(const wchar_t* text, bool interrupt, bool dedupe) {
    if (!text || !text[0]) return;
    EnterCriticalSection(&g_speechCs);
    DWORD now = GetTickCount();
    if (dedupe && lstrcmpW(text, g_lastSpoken) == 0 && (now - g_lastSpokenTick) < (DWORD)g_cfg.dedupeMs) {
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    lstrcpynW(g_lastSpoken, text, 1024);
    g_lastSpokenTick = now;
    if (g_muted) {
        LeaveCriticalSection(&g_speechCs);
        Log("[speech suppressed: muted]");
        return;
    }
    if (g_outCount == SPEECH_QCAP) {
        // Drop the oldest queued message
        g_outHead = (g_outHead + 1) % SPEECH_QCAP;
        g_outCount--;
    }
    SpeechOut& it = g_outQ[g_outTail];
    lstrcpynW(it.text, text, 1024);
    it.interrupt = interrupt;
    g_outTail = (g_outTail + 1) % SPEECH_QCAP;
    g_outCount++;
    LeaveCriticalSection(&g_speechCs);
}

// Called from the mod worker thread: dispatch queued speech in order.
void SpeechDrain() {
    for (;;) {
        SpeechOut it;
        EnterCriticalSection(&g_speechCs);
        if (g_outCount == 0) { LeaveCriticalSection(&g_speechCs); return; }
        it = g_outQ[g_outHead];
        g_outHead = (g_outHead + 1) % SPEECH_QCAP;
        g_outCount--;
        LeaveCriticalSection(&g_speechCs);
        SpeakDispatch(it.text, it.interrupt);
    }
}

