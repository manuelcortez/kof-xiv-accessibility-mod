// KOF XIV Accessibility Mod - SDL2 proxy DLL entry point and worker loop.
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include "core.h"
#include "config.h"
#include "text.h"
#include "speech.h"
#include "readers.h"
#include "hooks.h"

// ---- SDL wrapper (proof that we can intercept SDL calls) ------------------
extern "C" __declspec(dllexport) void SDL_GL_SwapWindow(void* window) {
    typedef void (__cdecl *SwapFn)(void*);
    static SwapFn fn = nullptr;
    static volatile LONG frames = 0;
    if (!fn) {
        HMODULE m = GetModuleHandleW(L"SDL2_orig.dll");
        if (!m) m = LoadLibraryW(L"SDL2_orig.dll");
        if (m) fn = (SwapFn)GetProcAddress(m, "SDL_GL_SwapWindow");
    }
    LONG n = InterlockedIncrement(&frames);
    if (n == 1) Log("SDL_GL_SwapWindow: first frame");
    else if (n % 600 == 0) Log("SDL_GL_SwapWindow: frame %ld", n);
    if (fn) fn(window);
}

static int SdlSymToVk(int sym) {
    if (sym >= 'a' && sym <= 'z') return sym - ('a' - 'A');
    if (sym >= '0' && sym <= '9') return sym;
    switch (sym) {
        case 0x08: return 0x08; case 0x09: return 0x09; case 0x0D: return 0x0D;
        case 0x1B: return 0x1B; case 0x20: return 0x20;
        case '[': return 0xDB; case ']': return 0xDD; case ';': return 0xBA;
        case '\'': return 0xDE; case ',': return 0xBC; case '.': return 0xBE;
        case '/': return 0xBF; case '\\': return 0xDC; case '`': return 0xC0;
        case '-': return 0xBD; case '=': return 0xBB;
        case 0x40000052: return 0x26; // UP
        case 0x40000051: return 0x28; // DOWN
        case 0x40000050: return 0x25; // LEFT
        case 0x4000004F: return 0x27; // RIGHT
        case 0x40000049: return 0x2D; // INSERT
        case 0x4000004C: return 0x2E; // DELETE
        case 0x4000004A: return 0x24; // HOME
        case 0x4000004D: return 0x23; // END
        case 0x4000004B: return 0x21; // PAGEUP
        case 0x4000004E: return 0x22; // PAGEDOWN
        case 0x40000053: return 0x90; // NUMLOCK
        case 0x40000058: return 0x0D; // KP_ENTER
        case 0x40000059: return 0x61; // KP_1
        case 0x4000005A: return 0x62;
        case 0x4000005B: return 0x63;
        case 0x4000005C: return 0x64;
        case 0x4000005D: return 0x65;
        case 0x4000005E: return 0x66;
        case 0x4000005F: return 0x67;
        case 0x40000060: return 0x68;
        case 0x40000061: return 0x69;
        case 0x40000062: return 0x60; // KP_0
        case 0x40000063: return 0x6E; // KP_PERIOD
        case 0x40000054: return 0x6F; // KP_DIVIDE
        case 0x40000055: return 0x6A; // KP_MULTIPLY
        case 0x40000056: return 0x6B; // KP_MINUS
        case 0x40000057: return 0x6D; // KP_PLUS
        case 0x400000E1: return 0xA0; case 0x400000E5: return 0xA1;
        case 0x400000E0: return 0xA2; case 0x400000E4: return 0xA3;
        case 0x400000E2: return 0xA4; case 0x400000E6: return 0xA5;
    }
    if (sym >= 0x4000003A && sym <= 0x40000045) return 0x70 + (sym - 0x4000003A); // F1..F12
    if (sym >= 0x20 && sym < 0x7F) return sym;
    return 0;
}

extern "C" __declspec(dllexport) int SDL_WaitEvent(void* event) {
    typedef int (__cdecl *WaitFn)(void*);
    static WaitFn fn = nullptr;
    if (!fn) {
        HMODULE m = GetModuleHandleW(L"SDL2_orig.dll");
        if (!m) m = LoadLibraryW(L"SDL2_orig.dll");
        if (m) fn = (WaitFn)GetProcAddress(m, "SDL_WaitEvent");
    }
    if (!fn) return 0;
    int r = fn(event);
    if (r && event) {
        const uint8_t* e = (const uint8_t*)event;
        uint32_t type = *(const uint32_t*)e;
        if (type == 0x300) { // SDL_KEYDOWN
            uint8_t repeat = e[13];
            int sym = *(const int32_t*)(e + 20);
            if (!repeat) {
                int vk = SdlSymToVk(sym);
                if (vk > 0) OnPhysicalKeyDown(vk);
            }
        }
    }
    return r;
}

// ---- Worker thread --------------------------------------------------------
static DWORD WINAPI InitThread(LPVOID) {
    JoinPath(g_logPath, MAX_PATH, g_dir, L"\\kofxiv_a11y.log");
    g_logHandle = CreateFileW(g_logPath, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_logHandle != INVALID_HANDLE_VALUE) {
        static const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
        DWORD w = 0;
        WriteFile(g_logHandle, bom, 3, &w, nullptr);
    }
    Log("============================================================");
    Log("KOF XIV Accessibility Mod - init");
    {
        char dirU8[MAX_PATH * 3];
        WideToUtf8(g_dir, dirU8, sizeof(dirU8));
        Log("gameDir = %s", dirU8);
        { char hx[20]; Log("image base = 0x%s", Hex64(hx, g_base)); }
    }
    LoadConfig();
    InitLanguage();
    ReaderInitDefaults();
    lstrcpynW(g_reader, Tr(MSG_UNKNOWN_READER), 64);
    Log("config: enabled=%d log=%d backend=%s braille=%d dedupe=%d debounce=%d quiet=%d burst=%d suppress=%d dialog=%d",
        g_cfg.enabled, g_cfg.logEnabled, g_cfg.backend, g_cfg.braille,
        g_cfg.dedupeMs, g_cfg.debounceMs, g_cfg.batchQuietMs, g_cfg.burstWindowMs,
        g_cfg.batchSuppressMs, g_cfg.dialogMs);

    if (!g_cfg.enabled) {
        Log("Mod disabled by kofxiv_a11y.ini ([General] Enabled=0); no hooks installed.");
        g_hooksAllowed = false;
    } else {
        VerifyGameVersion();
    }

    InstallHooks();

    SpeechInit();

    Sleep(300);
    if (g_cfg.enabled) {
        if (g_hooksAllowed) Speak(Tr(MSG_STARTUP_BANNER), true);
        else Speak(Tr(MSG_STARTUP_UNSUPPORTED), true);
    }

    bool hkStatus = false, hkRepeat = false, hkRepeat11 = false, hkMute = false, ctrl = false;
    while (!g_stop) {
        Sleep(25);
        DWORD now = GetTickCount();

        wchar_t out[2048]; out[0] = 0;
        bool speakNonInterrupt = false;
        bool doSpeak = ReaderFlush(out, 2048, &speakNonInterrupt, now);
        if (doSpeak) Speak(out, !speakNonInterrupt, true);

        HooksTick(now);

        bool c = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        if (c && !ctrl) {
            ReaderCancelSpeech();
            SpeechSilence();
            Log("hotkey Ctrl: silence");
        }
        ctrl = c;

        bool kStatus = (g_cfg.statusVk && (GetAsyncKeyState(g_cfg.statusVk) & 0x8000) != 0);
        if (kStatus && !hkStatus) {
            wchar_t msg[320];
            if (g_muted) WFormat(msg, Tr(MSG_STATUS_MUTED), g_reader);
            else         WFormat(msg, Tr(MSG_STATUS_BASE), g_reader);
            if (!g_versionOk) WCat(msg, Tr(MSG_STATUS_UNSUPPORTED));
            Speak(msg, true);
        }
        hkStatus = kStatus;

        bool kRepeat = (g_cfg.repeatVk && (GetAsyncKeyState(g_cfg.repeatVk) & 0x8000) != 0);
        bool kRepeat11 = (GetAsyncKeyState(VK_F11) & 0x8000) != 0;
        if ((kRepeat && !hkRepeat) || (kRepeat11 && !hkRepeat11)) {
            Log("hotkey repeat");
            if (g_lastSpoken[0]) Speak(g_lastSpoken, true);
        }
        hkRepeat = kRepeat;
        hkRepeat11 = kRepeat11;

        bool kMute = (g_cfg.muteVk && (GetAsyncKeyState(g_cfg.muteVk) & 0x8000) != 0);
        if (kMute && !hkMute) {
            g_muted = g_muted ? 0 : 1;
            Log("hotkey mute: muted=%ld", g_muted);
            if (!g_muted) Speak(Tr(MSG_VOICE_ON), true);
        }
        hkMute = kMute;

        SpeechDrain();
    }
    return 0;
}


BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = hinst;
        DisableThreadLibraryCalls(hinst);
        GetModuleFileNameW(hinst, g_dir, MAX_PATH);
        int n = lstrlenW(g_dir);
        while (n > 0 && g_dir[n - 1] != L'\\') n--;
        if (n > 0) g_dir[n - 1] = 0;
        g_base = (uintptr_t)GetModuleHandleW(nullptr);
        InitializeCriticalSection(&g_logCs);
        InitializeCriticalSection(&g_speechCs);
        HANDLE h = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (h) CloseHandle(h);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop = 1;
    }
    return TRUE;
}
