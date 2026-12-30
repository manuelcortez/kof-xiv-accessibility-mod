#include "config.h"

// ---- Config (kofxiv_a11y.ini) ----------------------------------------------
static Config g_cfg = { 1, 1, 0, "auto", 2, 100, 1, 700, 140, 80, 150, 300, 130, VK_F1, VK_F6, VK_F12, -1 };

static int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static int ParseHotkey(const wchar_t* s) {
    if (!s) return -1;
    while (*s == L' ' || *s == L'\t') s++;
    if (!*s) return -1;
    if (lstrcmpiW(s, L"none") == 0 || lstrcmpiW(s, L"off") == 0 || lstrcmpW(s, L"0") == 0) return 0;
    if ((s[0] == L'F' || s[0] == L'f') && s[1] >= L'1' && s[1] <= L'9') {
        int n = 0; const wchar_t* q = s + 1;
        while (*q >= L'0' && *q <= L'9') { n = n * 10 + (*q - L'0'); q++; }
        while (*q == L' ' || *q == L'\t') q++;
        if (*q == 0 && n >= 1 && n <= 24) return VK_F1 + (n - 1);
    }
    if (s[1] == 0) {
        SHORT v = VkKeyScanW(s[0]);
        if (v != -1) return (int)(v & 0xFF);
    }
    return -1;
}

static const char kDefaultIni[] =
    "; KOF XIV Accessibility Mod configuration\r\n"
    "; Changes require restarting the game.\r\n"
    "\r\n"
    "[General]\r\n"
    "; Disable the mod completely without removing the DLL (1/0)\r\n"
    "Enabled=1\r\n"
    "; Write kofxiv_a11y.log next to the game executable\r\n"
    "Log=1\r\n"
    "\r\n"
    "[Speech]\r\n"
    "; auto = Tolk screen reader, SAPI5 fallback | tolk | sapi\r\n"
    "Backend=auto\r\n"
    "; Language of the mod's own messages: auto (follow the game), es, en\r\n"
    "Language=auto\r\n"
    "; SAPI5 fallback settings (rate -10..10, volume 0..100)\r\n"
    "SapiRate=2\r\n"
    "SapiVolume=100\r\n"
    "; Send text to braille displays through Tolk\r\n"
    "EnableBraille=1\r\n"
    "; Ignore identical consecutive messages within this many ms\r\n"
    "DedupeMs=700\r\n"
    "\r\n"
    "[Reader]\r\n"
    "; Quiet time before speaking a change (ms)\r\n"
    "DebounceMs=140\r\n"
    "; Quiet gap that ends a screen-load translation batch (ms)\r\n"
    "BatchQuietMs=80\r\n"
    "; Window that gathers consecutive labels into a batch (ms)\r\n"
    "BurstWindowMs=150\r\n"
    "; Extra wait before speaking a load batch (ms)\r\n"
    "BatchSuppressMs=300\r\n"
    "; Dialog collection window (ms)\r\n"
    "DialogMs=130\r\n"
    "\r\n"
    "[Hotkeys]\r\n"
    "; F1..F24 / single character, or \"none\" to disable\r\n"
    "Status=F1\r\n"
    "Repeat=F6\r\n"
    "Mute=F12\r\n"
    "; Ctrl silences current speech (fixed)\r\n"
    "\r\n"
    "[Debug]\r\n"
    "; Install hooks even if kofxiv.exe is not the verified version (0/1)\r\n"
    "ForceHooks=0\r\n";

static void LoadConfig() {
    wchar_t path[MAX_PATH];
    JoinPath(path, MAX_PATH, g_dir, L"\\kofxiv_a11y.ini");
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) {
        HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD w = 0;
            WriteFile(h, kDefaultIni, (DWORD)(sizeof(kDefaultIni) - 1), &w, nullptr);
            CloseHandle(h);
        }
    }
    g_cfg.enabled = GetPrivateProfileIntW(L"General", L"Enabled", 1, path) != 0;
    g_cfg.logEnabled = GetPrivateProfileIntW(L"General", L"Log", 1, path) != 0;
    g_cfg.forceHooks = GetPrivateProfileIntW(L"Debug", L"ForceHooks", 0, path) != 0;
    wchar_t tmp[64];
    GetPrivateProfileStringW(L"Speech", L"Backend", L"auto", tmp, 64, path);
    WideToUtf8(tmp, g_cfg.backend, sizeof(g_cfg.backend));
    for (char* p = g_cfg.backend; *p; p++) if (*p >= 'A' && *p <= 'Z') *p = (char)(*p - 'A' + 'a');
    GetPrivateProfileStringW(L"Speech", L"Language", L"auto", tmp, 64, path);
    if ((tmp[0] == L'e' || tmp[0] == L'E') && (tmp[1] == L's' || tmp[1] == L'S')) g_cfg.langPref = 0;
    else if ((tmp[0] == L'e' || tmp[0] == L'E') && (tmp[1] == L'n' || tmp[1] == L'N')) g_cfg.langPref = 1;
    else g_cfg.langPref = -1;
    g_cfg.sapiRate = ClampInt((int)GetPrivateProfileIntW(L"Speech", L"SapiRate", 2, path), -10, 10);
    g_cfg.sapiVolume = ClampInt((int)GetPrivateProfileIntW(L"Speech", L"SapiVolume", 100, path), 0, 100);
    g_cfg.braille = GetPrivateProfileIntW(L"Speech", L"EnableBraille", 1, path) != 0;
    g_cfg.dedupeMs = ClampInt((int)GetPrivateProfileIntW(L"Speech", L"DedupeMs", 700, path), 0, 5000);
    g_cfg.debounceMs = ClampInt((int)GetPrivateProfileIntW(L"Reader", L"DebounceMs", 140, path), 20, 2000);
    g_cfg.batchQuietMs = ClampInt((int)GetPrivateProfileIntW(L"Reader", L"BatchQuietMs", 80, path), 10, 1000);
    g_cfg.burstWindowMs = ClampInt((int)GetPrivateProfileIntW(L"Reader", L"BurstWindowMs", 150, path), 20, 2000);
    g_cfg.batchSuppressMs = ClampInt((int)GetPrivateProfileIntW(L"Reader", L"BatchSuppressMs", 300, path), 0, 3000);
    g_cfg.dialogMs = ClampInt((int)GetPrivateProfileIntW(L"Reader", L"DialogMs", 130, path), 20, 2000);
    int v;
    GetPrivateProfileStringW(L"Hotkeys", L"Status", L"F1", tmp, 64, path);
    v = ParseHotkey(tmp); if (v != -1) g_cfg.statusVk = v;
    GetPrivateProfileStringW(L"Hotkeys", L"Repeat", L"F6", tmp, 64, path);
    v = ParseHotkey(tmp); if (v != -1) g_cfg.repeatVk = v;
    GetPrivateProfileStringW(L"Hotkeys", L"Mute", L"F12", tmp, 64, path);
    v = ParseHotkey(tmp); if (v != -1) g_cfg.muteVk = v;
    g_logDisabled = g_cfg.logEnabled ? 0 : 1;
}

