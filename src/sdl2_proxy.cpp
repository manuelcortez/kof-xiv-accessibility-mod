// KOF XIV Accessibility Mod - SDL2 proxy DLL (x64)
// Phase 1 PoC + Phase 2 hook logger.
// Forwards every SDL2 export used by kofxiv.exe to SDL2_orig.dll (see sdl2_proxy.def).
#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <objbase.h>
#include <sapi.h>
#include <bcrypt.h>
#include <stdarg.h>
#include <stdint.h>

static HMODULE g_self = nullptr;
static wchar_t g_dir[MAX_PATH] = { 0 };
static wchar_t g_logPath[MAX_PATH] = { 0 };
static HANDLE g_logHandle = INVALID_HANDLE_VALUE;
static CRITICAL_SECTION g_logCs;
static volatile LONG g_stop = 0;
static volatile LONG g_muted = 0;
static volatile LONG g_logDisabled = 0;
static uintptr_t g_base = 0;

// ---- helpers (Win32 only, no CRT stdio) -----------------------------------
static void JoinPath(wchar_t* out, int cch, const wchar_t* dir, const wchar_t* suffix) {
    lstrcpynW(out, dir, cch);
    int n = lstrlenW(out);
    if (n + 1 < cch) lstrcpynW(out + n, suffix, cch - n);
}

static void WideToUtf8(const wchar_t* w, char* out, int outSize) {
    if (!out || outSize <= 0) return;
    if (!w) { out[0] = 0; return; }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, outSize, nullptr, nullptr);
    out[outSize - 1] = 0;
}

// Bounded formatter (no CRT, no user32 wsprintf overflow/format limitations)
static void AppendCh(char*& p, char* end, char c) { if (p < end) *p++ = c; }
static void AppendS(char*& p, char* end, const char* s) {
    if (!s) s = "(null)";
    while (*s && p < end) *p++ = *s++;
}
static void AppendNum(char*& p, char* end, unsigned long long v, int width, char pad, int base, int upper) {
    char tmp[32]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    while (v && n < 30) {
        int d = (int)(v % (unsigned)base);
        tmp[n++] = (char)(d < 10 ? ('0' + d) : ((upper ? 'A' : 'a') + d - 10));
        v /= (unsigned)base;
    }
    while (n < width && n < 30) tmp[n++] = pad;
    while (n > 0) AppendCh(p, end, tmp[--n]);
}
static void AppendFmt(char*& p, char* end, const char* fmt, va_list ap) {
    while (*fmt && p < end) {
        if (*fmt != '%') { *p++ = *fmt++; continue; }
        fmt++;
        if (*fmt == '%') { AppendCh(p, end, '%'); fmt++; continue; }
        char pad = ' '; int width = 0; int zero = 0;
        if (*fmt == '0') { zero = 1; pad = '0'; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') { width = width * 10 + (*fmt - '0'); fmt++; if (width > 30) width = 30; }
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'I' || *fmt == '6' || *fmt == '4') fmt++;
        char spec = *fmt ? *fmt++ : 0;
        switch (spec) {
            case 's': AppendS(p, end, va_arg(ap, const char*)); break;
            case 'd': case 'i': {
                int v = va_arg(ap, int);
                if (v < 0) { AppendCh(p, end, '-'); AppendNum(p, end, (unsigned long long)(-(long long)v), width ? width - 1 : 0, pad, 10, 0); }
                else AppendNum(p, end, (unsigned long long)v, width, pad, 10, 0);
                break;
            }
            case 'u': AppendNum(p, end, va_arg(ap, unsigned int), width, pad, 10, 0); break;
            case 'x': AppendNum(p, end, va_arg(ap, unsigned int), width, pad, 16, 0); break;
            case 'X': AppendNum(p, end, va_arg(ap, unsigned int), width, pad, 16, 1); break;
            case 'c': AppendCh(p, end, (char)va_arg(ap, int)); break;
            default:
                // unsupported specifier: print it literally (never crash)
                AppendCh(p, end, '%');
                if (spec) AppendCh(p, end, spec);
                break;
        }
    }
    if (p <= end) *p = 0;
}

static void Log(const char* fmt, ...) {
    if (g_logDisabled) return;
    if (g_logHandle == INVALID_HANDLE_VALUE) return;
    char buf[2048];
    char* p = buf;
    char* end = buf + sizeof(buf) - 3;
    SYSTEMTIME st;
    GetLocalTime(&st);
    // "[HH:MM:SS.mmm] " manual timestamp
    char ts[20];
    ts[0] = '['; ts[1] = (char)('0' + st.wHour / 10); ts[2] = (char)('0' + st.wHour % 10); ts[3] = ':';
    ts[4] = (char)('0' + st.wMinute / 10); ts[5] = (char)('0' + st.wMinute % 10); ts[6] = ':';
    ts[7] = (char)('0' + st.wSecond / 10); ts[8] = (char)('0' + st.wSecond % 10); ts[9] = '.';
    ts[10] = (char)('0' + st.wMilliseconds / 100); ts[11] = (char)('0' + (st.wMilliseconds / 10) % 10);
    ts[12] = (char)('0' + st.wMilliseconds % 10); ts[13] = ']'; ts[14] = ' '; ts[15] = 0;
    AppendS(p, end, ts);
    va_list ap;
    va_start(ap, fmt);
    AppendFmt(p, end, fmt, ap);
    va_end(ap);
    if (p < end) { *p++ = '\r'; *p++ = '\n'; }
    *p = 0;
    EnterCriticalSection(&g_logCs);
    DWORD written = 0;
    WriteFile(g_logHandle, buf, (DWORD)(p - buf), &written, nullptr);
    LeaveCriticalSection(&g_logCs);
}

static const char* Hex64(char* out, uintptr_t v) {
    static const char* H = "0123456789ABCDEF";
    for (int i = 0; i < 16; i++) out[i] = H[(v >> (60 - 4 * i)) & 0xF];
    out[16] = 0;
    return out;
}

// Safe reads (guard against bad pointers from the game)
static bool SafeMem(const void* p, void* out, size_t len) {
    if (!p || len == 0) return false;
    uintptr_t a = (uintptr_t)p;
    uintptr_t end = a + len;
    if (end < a) return false;
    uintptr_t cur = a;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        cur = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    }
    memcpy(out, p, len);
    return true;
}

static bool SafeReadStr(const char* p, char* out, int outMax) {
    if (!out || outMax <= 0) return false;
    out[0] = 0;
    if (!p) return false;
    int i = 0;
    while (i < outMax - 1) {
        const char* q = p + i;
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(q, &mbi, sizeof(mbi))) break;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
        int avail = (int)((const char*)mbi.BaseAddress + mbi.RegionSize - q);
        if (avail <= 0) break;
        int j = 0;
        while (j < avail && i < outMax - 1) {
            char c = q[j];
            if (c == 0) { out[i] = 0; return true; }
            out[i++] = c;
            j++;
        }
    }
    out[i] = 0;
    return i > 0;
}

static bool SafeReadWStr(const wchar_t* p, wchar_t* out, int outMax) {
    if (!out || outMax <= 0) return false;
    out[0] = 0;
    if (!p) return false;
    int i = 0;
    while (i < outMax - 1) {
        const wchar_t* q = p + i;
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(q, &mbi, sizeof(mbi))) break;
        if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
        int avail = (int)(((const char*)mbi.BaseAddress + mbi.RegionSize) - (const char*)q) / 2;
        if (avail <= 0) break;
        int j = 0;
        while (j < avail && i < outMax - 1) {
            wchar_t c = q[j];
            if (c == 0) { out[i] = 0; return true; }
            out[i++] = c;
            j++;
        }
    }
    out[i] = 0;
    return i > 0;
}

// ---- Config (kofxiv_a11y.ini) ----------------------------------------------
struct Config {
    int enabled;
    int logEnabled;
    int forceHooks;
    char backend[16];      // auto | tolk | sapi
    int sapiRate;          // -10..10
    int sapiVolume;        // 0..100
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
    int langPref;          // -1 auto, 0 es, 1 en
};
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

// ---- Speech (Tolk x64 + SAPI5 fallback) ------------------------------------
typedef void (__cdecl *TolkVoidFn)(void);
typedef bool (__cdecl *TolkBoolFn)(void);
typedef void (__cdecl *TolkTrySAPIFn)(bool);
typedef const wchar_t* (__cdecl *TolkDetectFn)(void);
typedef bool (__cdecl *TolkOutputFn)(const wchar_t*, bool);
typedef bool (__cdecl *TolkSilenceFn)(void);
typedef bool (__cdecl *TolkSpeakFn)(const wchar_t*, bool);
typedef bool (__cdecl *TolkBrailleFn)(const wchar_t*);

static HMODULE g_tolk = nullptr;
static TolkVoidFn g_tolkLoad = nullptr;
static TolkVoidFn g_tolkUnload = nullptr;
static TolkBoolFn g_tolkIsLoaded = nullptr;
static TolkTrySAPIFn g_tolkTrySAPI = nullptr;
static TolkDetectFn g_tolkDetect = nullptr;
static TolkOutputFn g_tolkOutput = nullptr;
static TolkSpeakFn g_tolkSpeak = nullptr;
static TolkBrailleFn g_tolkBraille = nullptr;
static TolkSilenceFn g_tolkSilence = nullptr;
static bool g_useTolk = false;
static bool g_useSapi = false;
static ISpVoice* g_sapiVoice = nullptr;
static const GUID kClsidSpVoice = { 0x96749377, 0x3391, 0x11D2, { 0x9E, 0xE3, 0x00, 0xC0, 0x4F, 0x79, 0x73, 0x96 } };
static const GUID kIidISpVoice  = { 0x6C44DF74, 0x72B9, 0x4992, { 0xA1, 0xEC, 0xEF, 0x99, 0x6E, 0x04, 0x22, 0xD4 } };
static wchar_t g_reader[64] = L"desconocido";
static char g_backendUsed[32] = "ninguno";
static char g_gameLang[16] = { 0 };
static wchar_t g_lastSpoken[1024] = { 0 };
static DWORD   g_lastSpokenTick = 0;
static CRITICAL_SECTION g_speechCs;

// All speech output is queued and dispatched from the mod worker thread
// (SAPI5 SpVoice is apartment-threaded; game callbacks call Speak() from the game thread).
struct SpeechOut { wchar_t text[1024]; bool interrupt; };
static const int SPEECH_QCAP = 32;
static SpeechOut g_outQ[SPEECH_QCAP];
static int g_outHead = 0, g_outTail = 0, g_outCount = 0;

// ---- i18n for the mod's own messages ---------------------------------------
// Text that comes from the game (menus, descriptions, titles) is already
// localized by the game itself; these are the strings the mod adds on top.
enum Lang { LANG_ES = 0, LANG_EN = 1 };
static volatile LONG g_lang = LANG_EN;

static const wchar_t* const kCharaNamesEs[58] = {
    L"KYO KUSANAGI", L"BENIMARU NIKAIDO", L"GORO DAIMON", L"RYO SAKAZAKI",
    L"ROBERT GARCIA", L"YURI SAKAZAKI", L"TERRY BOGARD", L"ANDY BOGARD",
    L"JOE HIGASHI", L"LEONA HEIDERN", L"RALF JONES", L"CLARK STILL",
    L"IORI YAGAMI", L"MATURE", L"VICE", L"K\u00b4",
    L"KULA DIAMOND", L"MAXIMA", L"GEESE HOWARD", L"BILLY KANE",
    L"HEIN", L"KING", L"MAI SHIRANUI", L"ALICE",
    L"KIM", L"GANG-IL", L"LUONG", L"ATHENA ASAMIYA",
    L"SIE KENSOU", L"CHIN GENTSAI", L"XANADU", L"CHANG KOEHAN",
    L"CHOI BOUNGE", L"NAKORURU", L"MUIMUI", L"LOVE HEART",
    L"RAMON", L"ANGEL", L"KING OF DINOSAURS", L"SHUN'EI",
    L"TUNG FU RUE", L"MEITENKUN", L"ZARINA", L"BANDEIRAS HATTORI",
    L"NELSON", L"SYLVIE PAULA PAULA", L"KUKRI", L"MIAN",
    L"ANTONOV", L"VERSE", L"ROCK HOWARD", L"BLUE MARY",
    L"RYUJI YAMAZAKI", L"VANESSA", L"OSWALD", L"HEIDERN",
    L"WHIP", L"NAJD",
};
static const wchar_t* const kCharaNamesEn[58] = {
    L"KYO KUSANAGI", L"BENIMARU NIKAIDO", L"GORO DAIMON", L"RYO SAKAZAKI",
    L"ROBERT GARCIA", L"YURI SAKAZAKI", L"TERRY BOGARD", L"ANDY BOGARD",
    L"JOE HIGASHI", L"LEONA HEIDERN", L"RALF JONES", L"CLARK STILL",
    L"IORI YAGAMI", L"MATURE", L"VICE", L"K\u00b4",
    L"KULA DIAMOND", L"MAXIMA", L"GEESE HOWARD", L"BILLY KANE",
    L"HEIN", L"KING", L"MAI SHIRANUI", L"ALICE",
    L"KIM", L"GANG-IL", L"LUONG", L"ATHENA ASAMIYA",
    L"SIE KENSOU", L"CHIN GENTSAI", L"XANADU", L"CHANG KOEHAN",
    L"CHOI BOUNGE", L"NAKORURU", L"MUIMUI", L"LOVE HEART",
    L"RAMON", L"ANGEL", L"KING OF DINOSAURS", L"SHUN'EI",
    L"TUNG FU RUE", L"MEITENKUN", L"ZARINA", L"BANDEIRAS HATTORI",
    L"NELSON", L"SYLVIE PAULA PAULA", L"KUKRI", L"MIAN",
    L"ANTONOV", L"VERSE", L"ROCK HOWARD", L"BLUE MARY",
    L"RYUJI YAMAZAKI", L"VANESSA", L"OSWALD", L"HEIDERN",
    L"WHIP", L"NAJD",
};

static uint32_t DecodeRankDword(uint32_t u) {
    u ^= 0x7b48a35eu;
    uint32_t v = ((u >> 14) ^ u) & 0xccccu;
    u = (v << 14) ^ v ^ u;
    v = ((u >> 7) ^ u) & 0x550055u;
    u = (v << 7) ^ v ^ u;
    return u;
}

static const wchar_t* CharaIdName(int id) {
    if (id < 0 || id >= 58) return L"?";
    return (g_lang == LANG_ES) ? kCharaNamesEs[id] : kCharaNamesEn[id];
}

static const wchar_t* RankLetter(int score) {
    if (score > 299999) return L"SS";
    if (score > 199999) return L"S";
    if (score > 99999) return L"A";
    if (score < 50000) return L"C";
    return L"B";
}

enum MsgId {
    MSG_STARTUP_BANNER,
    MSG_STARTUP_UNSUPPORTED,
    MSG_STATUS_BASE,
    MSG_STATUS_MUTED,
    MSG_STATUS_UNSUPPORTED,
    MSG_VOICE_ON,
    MSG_CMD_OPEN,
    MSG_CMD_LIST_TITLE,
    MSG_CMD_SELECT_CHAR,
    MSG_CMD_LIST_START,
    MSG_CMD_LIST_END,
    MSG_CMD_ONE_MOVE,
    MSG_CMD_N_MOVES,
    MSG_CMD_LIST_FALLBACK,
    MSG_CMD_POS,
    MSG_KEY_UNASSIGNED,
    MSG_KEY_UNKNOWN,
    MSG_BC_PRESS_KEY,
    MSG_BC_ACTION,
    MSG_BC_ASSIGNED,
    MSG_BC_CLEAR,
    MSG_BC_KEY,
    MSG_KEYBOARD,
    MSG_STATE_ON,
    MSG_STATE_OFF,
    MSG_KEYDATA_PREFIX,
    MSG_WINNER_P1,
    MSG_WINNER_P2,
    MSG_DRAW,
    MSG_DIALOG_OPTIONS,
    MSG_DIALOG_FOCUS,
    MSG_MENU_FALLBACK,
    MSG_UNKNOWN_READER,
    MSG_ORDER_MYTEAM,
    MSG_ORDER_RIVALS,
    MSG_ORDER_PROMPT,
    MSG_ORDER_FIRST,
    MSG_ORDER_SECOND,
    MSG_ORDER_THIRD,
    MSG_COLOR_LABEL,
    MSG_CTRL_P1_CPU,
    MSG_CTRL_CPU_CPU,
    MSG_CTRL_CPU_P2,
    MSG_RESULT_MENU_NAME,
    MSG_CONTINUE_ASK,
    MSG_CONTINUE_TIME,
    MSG_CONTINUE_TIMEOUT,
    MSG_RANK_ENTRY,
    MSG_RANK_NONE,
    MSG_SERVICE_MENU_NAME,
    MSG_COUNT
};
static const wchar_t* const kMsgEs[MSG_COUNT] = {
    L"Mod de accesibilidad KOF 14 cargado. Prueba de lector activa.",
    L"Mod de accesibilidad KOF 14: version del juego no soportada. Hooks desactivados.",
    L"Mod de accesibilidad K O F 14 activo. Lector: %s.",
    L"Mod de accesibilidad K O F 14 activo. Lector: %s. Voz silenciada.",
    L" Version del juego no soportada: hooks desactivados.",
    L"Voz activada.",
    L"Lista de comandos. Selecciona un personaje",
    L"LISTA DE COMANDOS",
    L"Selecci\u00f3n de personaje",
    L"Principio de la lista.",
    L"Final de la lista.",
    L"1 movimiento. ",
    L"%d movimientos. ",
    L"Lista de comandos",
    L" (%d de %d)",
    L"sin asignar",
    L"tecla desconocida",
    L"Pulsa una tecla para asignar: ",
    L"accion",
    L". Asignado a ",
    L"Sin asignar: ",
    L". Tecla: ",
    L"Teclado",
    L"ACTIVADO",
    L"DESACTIVADO",
    L"Datos clave. ",
    L"Ganador: PLAYER 1",
    L"Ganador: PLAYER 2",
    L"Empate",
    L". Opciones: ",
    L". En foco: ",
    L"Men\u00fa",
    L"desconocido",
    L"Tu equipo",
    L"Rivales",
    L"Tu equipo: pulsa 1 para %s, 2 para %s y 3 para %s",
    L"Primer miembro: ",
    L"Segundo miembro: ",
    L"Tercer miembro: ",
    L"Color ",
    L"Jugador 1 contra CPU",
    L"CPU contra CPU",
    L"CPU contra Jugador 2",
    L"Men\u00fa de resultado",
    L"\u00bfDeseas continuar? ",
    L". Cuenta atr\u00e1s: %d segundos.",
    L"Se acab\u00f3 el tiempo.",
    L"%d. Rango %s. Equipo: %s, %s, %s. Puntuaci\u00f3n: %d.",
    L"Sin registros.",
    L"Men\u00fa de servicio",
};
static const wchar_t* const kMsgEn[MSG_COUNT] = {
    L"KOF 14 accessibility mod loaded. Screen reader test.",
    L"KOF 14 accessibility mod: unsupported game version. Hooks disabled.",
    L"K O F 14 accessibility mod active. Reader: %s.",
    L"K O F 14 accessibility mod active. Reader: %s. Speech muted.",
    L" Unsupported game version: hooks disabled.",
    L"Speech on.",
    L"Move list. Select a character",
    L"MOVE LIST",
    L"Character select",
    L"Start of list.",
    L"End of list.",
    L"1 move. ",
    L"%d moves. ",
    L"Move list",
    L" (%d of %d)",
    L"unassigned",
    L"unknown key",
    L"Press a key to assign: ",
    L"action",
    L". Assigned to ",
    L"Unassigned: ",
    L". Key: ",
    L"Keyboard",
    L"ON",
    L"OFF",
    L"Key data. ",
    L"Winner: PLAYER 1",
    L"Winner: PLAYER 2",
    L"Draw",
    L". Options: ",
    L". Focused: ",
    L"Menu",
    L"unknown",
    L"Your team",
    L"Opponents",
    L"Your team: press 1 for %s, 2 for %s and 3 for %s",
    L"First member: ",
    L"Second member: ",
    L"Third member: ",
    L"Color ",
    L"Player 1 vs CPU",
    L"CPU vs CPU",
    L"CPU vs Player 2",
    L"Result menu",
    L"Do you want to continue? ",
    L". Countdown: %d seconds.",
    L"Time's up.",
    L"%d. Rank %s. Team: %s, %s, %s. Score: %d.",
    L"No records.",
    L"Service menu",
};

static const wchar_t* Tr(MsgId id) {
    return (g_lang == LANG_EN ? kMsgEn : kMsgEs)[id];
}

static void UpdateLangFromGameLang() {
    if (g_cfg.langPref == 0) { g_lang = LANG_ES; return; }
    if (g_cfg.langPref == 1) { g_lang = LANG_EN; return; }
    bool es = (g_gameLang[0] == 'e' && g_gameLang[1] == 's');
    g_lang = es ? LANG_ES : LANG_EN;
}

static void InitLanguage() {
    // Fallback before the game language is known: Windows UI language.
    LANGID lid = GetUserDefaultUILanguage();
    g_lang = (PRIMARYLANGID(lid) == LANG_SPANISH) ? LANG_ES : LANG_EN;
    if (g_cfg.langPref == 0) g_lang = LANG_ES;
    else if (g_cfg.langPref == 1) g_lang = LANG_EN;
    Log("lang: pref=%d initial=%s", g_cfg.langPref, g_lang == LANG_ES ? "es" : "en");
}

// ---- Menu reader state (Phase 3) -------------------------------------------
static volatile LONG g_curScreenId = -1;
static wchar_t g_curLabel[512] = { 0 };
static wchar_t g_curLabelKey[128] = { 0 };
static wchar_t g_curValue[256] = { 0 };
static wchar_t g_curDesc[1024] = { 0 };
static bool    g_curHasValue = false;
static bool    g_curHasDesc = false;
static int     g_lastLabelKind = 0;     // 1 = title, 2 = title_text
static DWORD   g_lastLabelTick = 0;
static bool    g_dirty = false;
static DWORD   g_dirtyTick = 0;
static DWORD   g_burstStart = 0;
static int     g_burstCount = 0;
static bool    g_batchMode = false;
static DWORD   g_suppressUntil = 0;
static DWORD   g_lastBatchEventTick = 0;
static bool    g_candValid = false;
static wchar_t g_candLabel[512] = { 0 };
static wchar_t g_candValue[256] = { 0 };
static wchar_t g_candKey[128] = { 0 };
static wchar_t g_pendingTitleKey[128] = { 0 };
static DWORD   g_pendingTitleTick = 0;

struct DescEntry { wchar_t key[128]; wchar_t desc[512]; };
static DescEntry g_descMap[64];
static int g_descCount = 0;

static void DescPut(const wchar_t* key, const wchar_t* desc) {
    if (!key || !key[0] || !desc || !desc[0]) return;
    for (int i = 0; i < g_descCount; i++) {
        if (lstrcmpW(g_descMap[i].key, key) == 0) { lstrcpynW(g_descMap[i].desc, desc, 512); return; }
    }
    if (g_descCount < 64) {
        lstrcpynW(g_descMap[g_descCount].key, key, 128);
        lstrcpynW(g_descMap[g_descCount].desc, desc, 512);
        g_descCount++;
    } else {
        for (int i = 1; i < 64; i++) g_descMap[i - 1] = g_descMap[i];
        lstrcpynW(g_descMap[63].key, key, 128);
        lstrcpynW(g_descMap[63].desc, desc, 512);
    }
}
static const wchar_t* DescGet(const wchar_t* key) {
    if (!key || !key[0]) return nullptr;
    for (int i = g_descCount - 1; i >= 0; i--)
        if (lstrcmpW(g_descMap[i].key, key) == 0) return g_descMap[i].desc;
    return nullptr;
}

// Options screen tabs/state (18_Option.gfx, screen 35)
static wchar_t g_optTabName[64] = { 0 };
static wchar_t g_optTabKey[64] = { 0 };
static DWORD   g_optTabTick = 0;
static bool    g_optTabPending = false;
static DWORD   g_optHiddenUntil = 0;

static void OptReset() {
    g_optTabName[0] = 0;
    g_optTabKey[0] = 0;
    g_optTabTick = 0;
    g_optTabPending = false;
    g_optHiddenUntil = 0;
}

static void OptPrependTab(wchar_t* out, int cap, DWORD now) {
    if (!out || !out[0] || !g_optTabPending || !g_optTabName[0]) return;
    if ((now - g_optTabTick) > 1500) { g_optTabPending = false; return; }
    wchar_t tmp[2048];
    lstrcpynW(tmp, g_optTabName, 512);
    lstrcatW(tmp, L". ");
    lstrcatW(tmp, out);
    lstrcpynW(out, tmp, cap);
    g_optTabPending = false;
}

// Dialogs
static bool    g_dialogActive = false;
static bool    g_dialogCollect = false;
static DWORD   g_dialogCollectTick = 0;
static DWORD   g_dialogLastTick = 0;
static wchar_t g_dialogQuestion[512] = { 0 };
static wchar_t g_dialogBody[1024] = { 0 };
static wchar_t g_dialogOptKey[6][64];
static wchar_t g_dialogOptLabel[6][64];
static int     g_dialogOptCount = 0;
static wchar_t g_dialogFocusKey[64] = { 0 };
static wchar_t g_dialogFocusLabel[64] = { 0 };
static wchar_t g_dialogNavKeys[4][64];
static int     g_dialogNavCount = 0;
static DWORD   g_dialogNavTick = 0;
static bool    g_dialogOpenPending = false;

// Tutorial / story messages (message_text + name_text instances)
static wchar_t g_speakerName[128] = { 0 };
static DWORD   g_speakerTick = 0;
static wchar_t g_msgPending[1600] = { 0 };
static DWORD   g_msgPendingTick = 0;
static bool    g_msgPendingValid = false;
// Telop / subtitle texts (story cutscenes, prologue, victory quotes)
static wchar_t g_telopPendingMsg[1600] = { 0 };
static DWORD   g_telopPendingTick = 0;
static bool    g_telopPendingValid = false;

// Order select screen (04_OrderSelect.gfx): two three-character teams
static wchar_t g_orderTitle[128] = { 0 };
static wchar_t g_orderMsg[512] = { 0 };
static wchar_t g_orderNames[8][128];
static int     g_orderNameCount = 0;
static DWORD   g_orderTick = 0;
static bool    g_orderPending = false;
static bool    g_orderAnnounced = false;
static int     g_orderChosen[3] = { -1, -1, -1 };

static void OrderReset() {
    g_orderTitle[0] = 0;
    g_orderMsg[0] = 0;
    g_orderNameCount = 0;
    g_orderTick = 0;
    g_orderPending = false;
    g_orderAnnounced = false;
    g_orderChosen[0] = g_orderChosen[1] = g_orderChosen[2] = -1;
}

static void OrderAppendSep(wchar_t* out) {
    if (!out[0]) return;
    wchar_t last = out[lstrlenW(out) - 1];
    if (last == L'.' || last == L'!' || last == L'?' || last == L':') lstrcatW(out, L" ");
    else lstrcatW(out, L". ");
}

static void BuildOrderSpeech(wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (g_orderTitle[0]) lstrcpynW(out, g_orderTitle, cap);
    if (g_orderMsg[0]) {
        OrderAppendSep(out);
        lstrcatW(out, g_orderMsg);
    }
    int half = g_orderNameCount;
    if (g_orderNameCount >= 2 && (g_orderNameCount % 2) == 0) half = g_orderNameCount / 2;
    if (half > 0) {
        OrderAppendSep(out);
        if (half == 3) {
            wchar_t p[1024];
            p[0] = 0;
            wsprintfW(p, Tr(MSG_ORDER_PROMPT), g_orderNames[2], g_orderNames[1], g_orderNames[0]);
            lstrcatW(out, p);
        } else {
            lstrcatW(out, Tr(MSG_ORDER_MYTEAM));
            lstrcatW(out, L": ");
            for (int i = 0; i < half; i++) {
                if (i) lstrcatW(out, L", ");
                lstrcatW(out, g_orderNames[i]);
            }
        }
    }
    if (g_orderNameCount > half) {
        OrderAppendSep(out);
        lstrcatW(out, Tr(MSG_ORDER_RIVALS));
        lstrcatW(out, L": ");
        for (int i = half; i < g_orderNameCount; i++) {
            if (i > half) lstrcatW(out, L", ");
            lstrcatW(out, g_orderNames[i]);
        }
    }
}

// Character customization (03_MemberSelect_sp.gfx): color + clothing selectors
static bool    g_customActive = false;
static wchar_t g_colorTitle[128] = { 0 };
static wchar_t g_clothesTitle[128] = { 0 };
static wchar_t g_colorValue[64] = { 0 };
static wchar_t g_clothesValue[128] = { 0 };
static wchar_t g_colorLast[64] = { 0 };
static wchar_t g_clothesLast[128] = { 0 };
static DWORD   g_customTick = 0;
static bool    g_customPending = false;
static bool    g_customAnnounced = false;

static void CustomReset() {
    g_customActive = false;
    g_colorTitle[0] = 0;
    g_clothesTitle[0] = 0;
    g_colorValue[0] = 0;
    g_clothesValue[0] = 0;
    g_colorLast[0] = 0;
    g_clothesLast[0] = 0;
    g_customTick = 0;
    g_customPending = false;
    g_customAnnounced = false;
}

// Versus controller select (03_MemberSelect_sp.gfx, ControllerSelect part)
static bool    g_ctrlSelActive = false;
static int     g_ctrlPos = 0; // 0 = P1 (left), 1 = neither (middle), 2 = P2 (right)
static wchar_t g_ctrlTitle[128] = { 0 };
static DWORD   g_ctrlTick = 0;
static bool    g_ctrlPending = false;
static bool    g_ctrlAnnounced = false;

static void CtrlSelReset() {
    g_ctrlSelActive = false;
    g_ctrlPos = 0;
    g_ctrlTitle[0] = 0;
    g_ctrlTick = 0;
    g_ctrlPending = false;
    g_ctrlAnnounced = false;
}

// Result transition menu (06_Result.gfx, SetTransitionMenu)
struct ResEvt { wchar_t key[64]; wchar_t text[128]; };
static bool    g_resMenuActive = false;
static bool    g_resMenuFocused = false;
static wchar_t g_resFocusKey[64] = { 0 };
static wchar_t g_resFocusLabel[128] = { 0 };
static ResEvt  g_resEvt[12];
static int     g_resEvtCount = 0;
static DWORD   g_resEvtTick = 0;
static bool    g_resEvtDirty = false;

static void ResMenuReset() {
    g_resMenuActive = false;
    g_resMenuFocused = false;
    g_resFocusKey[0] = 0;
    g_resFocusLabel[0] = 0;
    g_resEvtCount = 0;
    g_resEvtTick = 0;
    g_resEvtDirty = false;
}

// Versus Handicap selection ($MEMBER_HANDICAP, textField options _01.._05)
struct HandicapEvt { wchar_t key[64]; wchar_t text[128]; };
static bool    g_handicapActive = false;
static bool    g_handicapFocused = false;
static wchar_t g_handicapTitle[128] = { 0 };
static wchar_t g_handicapFocusKey[64] = { 0 };
static HandicapEvt g_handicapEvt[8];
static int     g_handicapEvtCount = 0;
static DWORD   g_handicapEvtTick = 0;
static bool    g_handicapEvtDirty = false;

static void HandicapReset() {
    g_handicapActive = false;
    g_handicapFocused = false;
    g_handicapTitle[0] = 0;
    g_handicapFocusKey[0] = 0;
    g_handicapEvtCount = 0;
    g_handicapEvtTick = 0;
    g_handicapEvtDirty = false;
}

// Story result score rows ($RESULT_STORY_SCORE_*, values read from game result struct / rank EXI)
struct ResultScoreRow { wchar_t key[64]; wchar_t text[128]; };
static ResultScoreRow g_resScoreRows[12];
static int     g_resScoreCount = 0;
static DWORD   g_resScoreTick = 0;
static bool    g_resScoreDirty = false;
static bool    g_resScoreAnnounced = false;
static wchar_t g_resultUnit[32] = { 0 };
static wchar_t g_resultRank[32] = { 0 };
static int     g_lastGameParamId = -1;

static void ResultScoreReset() {
    g_resScoreCount = 0;
    g_resScoreTick = 0;
    g_resScoreDirty = false;
    g_resScoreAnnounced = false;
    g_resultUnit[0] = 0;
    g_resultRank[0] = 0;
    g_lastGameParamId = -1;
}

// Story continue countdown (09_Continue overlay, SetContinueCount + info_text)
static bool    g_continueActive = false;
static bool    g_continuePromptPending = false;
static bool    g_continuePromptSpoken = false;
static wchar_t g_continueInstr[128] = { 0 };
static DWORD   g_continueTick = 0;
static int     g_continueRemaining = 0;
static int     g_continueSay = -1;
static DWORD   g_continueSayTick = 0;

static void ContinueReset() {
    g_continueActive = false;
    g_continuePromptPending = false;
    g_continuePromptSpoken = false;
    g_continueInstr[0] = 0;
    g_continueTick = 0;
    g_continueRemaining = 0;
    g_continueSay = -1;
    g_continueSayTick = 0;
}

// Player Data > My Ranking (17_MyRanking.gfx, screen 27)
static bool    g_myRankActive = false;
static bool    g_myRankPending = false;
static wchar_t g_myRankTitle[128] = { 0 };
static wchar_t g_myRankTabKey[64] = { 0 };
static wchar_t g_myRankTabName[64] = { 0 };
static DWORD   g_myRankTick = 0;

static void MyRankReset() {
    g_myRankActive = false;
    g_myRankPending = false;
    g_myRankTitle[0] = 0;
    g_myRankTabKey[0] = 0;
    g_myRankTabName[0] = 0;
    g_myRankTick = 0;
}

// Story Continue Service menu (STORY_CONTINUESERVICE, options _01.._05)
struct ServiceEvt { wchar_t key[64]; wchar_t text[128]; };
static bool    g_serviceActive = false;
static bool    g_serviceFocused = false;
static wchar_t g_serviceFocusKey[64] = { 0 };
static ServiceEvt g_serviceEvt[10];
static int     g_serviceEvtCount = 0;
static DWORD   g_serviceEvtTick = 0;
static bool    g_serviceEvtDirty = false;

static void ServiceReset() {
    g_serviceActive = false;
    g_serviceFocused = false;
    g_serviceFocusKey[0] = 0;
    g_serviceEvtCount = 0;
    g_serviceEvtTick = 0;
    g_serviceEvtDirty = false;
}

// ScreenMenu (pause / tutorial / training screen menu) tracking
struct SmEvt { wchar_t key[96]; wchar_t text[128]; };
static DWORD   g_smIgnoreBlockUntil = 0;
static bool    g_smAvailable = false;
static bool    g_smOpen = false;
static bool    g_smAwaitOpen = false;
static bool    g_smPageChange = false;
static bool    g_smClosePending = false;
static DWORD   g_smCloseTick = 0;
static wchar_t g_smTitle[128] = { 0 };
static wchar_t g_smPageText[128] = { 0 };
static wchar_t g_smFocusKey[96] = { 0 };
static wchar_t g_smFocusLabel[128] = { 0 };
static wchar_t g_smFocusValue[96] = { 0 };
static SmEvt   g_smEvt[96];
static int     g_smEvtCount = 0;
static DWORD   g_smEvtTick = 0;
static bool    g_smEvtDirty = false;
static bool    g_smVisible = false;
static bool    g_smPreloaded = false;
static bool    g_smOpenAnnounce = false;
static DWORD   g_smOpenAnnounceTick = 0;
static int     g_smVisLastLogged = -1;
static DWORD   g_smLastVisQuery = 0;
static bool    g_smVisAvailChecked = false;
static bool    g_smVisAvail = false;
static bool    QueryScreenMenuOpen(void* wrapper);

static void SmClose() {
    g_smOpen = false;
    g_smPreloaded = false;
    g_smOpenAnnounce = false;
    g_smClosePending = false;
    g_smEvtDirty = false;
    g_smEvtCount = 0;
    g_smAwaitOpen = false;
    g_smPageChange = false;
    g_smTitle[0] = 0;
    g_smPageText[0] = 0;
    g_smFocusKey[0] = 0;
    g_smFocusLabel[0] = 0;
    g_smFocusValue[0] = 0;
}

// ---- Command list (training pause > Lista de comandos) ---------------------
#define CMD_MAX_MOVES 72
struct CmdMove { wchar_t section[128]; wchar_t name[192]; wchar_t cmd[384]; };
static bool    g_cmdOpen = false;
static int     g_cmdLevel = 0; // 0 = character selector, 1 = move list
static wchar_t g_cmdCharName[128] = { 0 };
static wchar_t g_cmdPageTitle[160] = { 0 };
static wchar_t g_cmdSection[128] = { 0 };
static CmdMove g_cmdMoves[CMD_MAX_MOVES];
static int     g_cmdMoveCount = 0;
static int     g_cmdCursor = 0;
static int     g_cmdPendingMove = -1;
static bool    g_cmdPagePending = false;
static DWORD   g_cmdPageTick = 0;
static wchar_t g_cmdLastSpokenSection[128] = { 0 };
static bool    g_cmdOpenSpeechPending = false;
static DWORD   g_cmdOpenSpeechTick = 0;
// Character selector roster/events
static wchar_t g_cmdRosterName[64][48];
static wchar_t g_cmdRosterKey[64][32];
static int     g_cmdRosterCount = 0;
static wchar_t g_cmdCharEvts[8][64];
static int     g_cmdCharEvtCount = 0;
static int     g_cmdCharEvtSeen = 0;
static DWORD   g_cmdCharEvtTick = 0;
static bool    g_cmdCharEvtDirty = false;
static int     g_lastBattleCaharaArg = -1;
static int     g_battleCaharaNo[2] = { -1, -1 };

// Options > Control tab + Button Config
enum UiMode { UI_NONE = 0, UI_CONTROL, UI_BUTTONCFG };
static int     g_uiMode = UI_NONE;
static int     g_bcPlayer = 1;
static int     g_bcFocusIdx = 0;
static int     g_bcAssignIdx = -1;
static wchar_t g_bcActionLabel[17][128];
static bool    g_bcActionLabelValid[17] = { false };
static wchar_t g_bcFocusLabel[128] = { 0 };
static wchar_t g_bcNavLabel[128] = { 0 };
static int     g_bcNavIdx = -1;
static bool    g_bcNavDirty = false;
static DWORD   g_bcNavTick = 0;
static bool    g_bcAssigning = false;
static DWORD   g_bcEventStart = 0;
static int     g_bcActionEvents = 0;
static bool    g_bcFrameFull = false;
static bool    g_bcOpenPending = false;
static DWORD   g_bcOpenTick = 0;
static wchar_t g_bcDeviceName[64] = { 0 };
static int     g_pendingBcPlayer = 1;

// Unsaved binding overrides (keys assigned during current Options session)
static bool    g_bcOverlayValid = false;
static int     g_bcOverlay[16];

static bool KeyIs(const wchar_t* a, const wchar_t* b) { return a && b && lstrcmpW(a, b) == 0; }
static bool KeyStarts(const wchar_t* s, const wchar_t* pref) {
    if (!s || !pref) return false;
    while (*pref) { if (*s != *pref) return false; s++; pref++; }
    return true;
}
static bool KeyContains(const wchar_t* s, const wchar_t* sub) {
    if (!s || !sub) return false;
    int n = lstrlenW(sub);
    if (n == 0) return true;
    for (; *s; s++) {
        int i = 0; while (i < n && s[i] == sub[i]) i++;
        if (i == n) return true;
    }
    return false;
}

static bool IsOptionTabKey(const wchar_t* k) {
    return KeyIs(k, L"$OPTION_SYSTEM_TAB") || KeyIs(k, L"$OPTION_GAME_TAB") ||
           KeyIs(k, L"$OPTION_SOUND_TAB") || KeyIs(k, L"$OPTION_DISPLAY_TAB") ||
           KeyIs(k, L"$OPTION_GRAPHICS_TAB") || KeyIs(k, L"PAUSE_BUTTONCONFIG_S");
}

static bool IsResultMenuKey(const wchar_t* k) {
    return KeyIs(k, L"$PAUSE_REMATCH") || KeyIs(k, L"$RESULTMENU_ORDERSELECT") ||
           KeyIs(k, L"$RESULTMENU_PLAY") || KeyIs(k, L"$RESULTMENU_PLAYER1") ||
           KeyIs(k, L"$RESULTMENU_REPLAYDATA") || KeyIs(k, L"$PAUSE_MEMBERSELECT") ||
           KeyIs(k, L"$PAUSE_MAINMENU") || KeyIs(k, L"$PAUSE_ROOMBACK");
}

static bool IsHandicapOptionKey(const wchar_t* k) {
    return KeyIs(k, L"$MEMBER_HANDICAP_01") || KeyIs(k, L"$MEMBER_HANDICAP_02") ||
           KeyIs(k, L"$MEMBER_HANDICAP_03") || KeyIs(k, L"$MEMBER_HANDICAP_04") ||
           KeyIs(k, L"$MEMBER_HANDICAP_05");
}

static bool IsServiceOptionKey(const wchar_t* k) {
    return KeyIs(k, L"$STORY_CONTINUESERVICE_01") || KeyIs(k, L"$STORY_CONTINUESERVICE_02") ||
           KeyIs(k, L"$STORY_CONTINUESERVICE_03") || KeyIs(k, L"$STORY_CONTINUESERVICE_04") ||
           KeyIs(k, L"$STORY_CONTINUESERVICE_05");
}

static bool IsMyRankTabKey(const wchar_t* k) {
    return KeyIs(k, L"$PLAYERDATA_PLAYERRECORD_STORY") ||
           KeyIs(k, L"$PLAYERDATA_CHARACTERRECORD_TIMEATTACK_S") ||
           KeyIs(k, L"$PLAYERDATA_CHARACTERRECORD_SURVIVAL_S");
}

static bool SmIsLabelKey(const wchar_t* k) {
    if (!k || !k[0]) return false;
    if (KeyStarts(k, L"$PAUSE_")) {
        if (KeyIs(k, L"$PAUSE_CANCEL") || KeyIs(k, L"$PAUSE_CLOSE") ||
            KeyIs(k, L"$PAUSE_DELETE") || KeyIs(k, L"$PAUSE_PAUSE") ||
            KeyIs(k, L"$PAUSE_TITLE")) return false;
        return true;
    }
    static const wchar_t* const exact[] = {
        L"$OPTION_DISPLAY_HUD_L", L"$OPTION_DEFAULT_L", L"$TUTORIAL_BASIC_CATEGORY_12",
        L"$TRAINING_ACTION", L"$TRAINING_GUARD", L"$TRAINING_COUNTER", L"$TRAINING_END",
        L"$TRAINING_1P_POWERGAUGE", L"$TRAINING_2P_POWERGAUGE",
        L"$TRAINING_1P_MAXGAUGE", L"$TRAINING_2P_MAXGAUGE",
        L"$TRAINING_1P_GUARD_GAUGE", L"$TRAINING_2P_GUARD_GAUGE",
        L"$TRAINING_1P_STUN", L"$TRAINING_2P_STUN",
        L"$TRAINING_SP1", L"$TRAINING_SP3", L"$TRAINING_SP8", L"$TRAINING_SP9",
        L"$TRAINING_SP10", L"$TRAINING_SP11", L"$TRAINING_SP12", L"$TRAINING_SP13"
    };
    for (int i = 0; i < (int)(sizeof(exact) / sizeof(exact[0])); i++)
        if (KeyIs(k, exact[i])) return true;
    return false;
}

// Keys that are normally row labels but also serve as the value of a specific row.
static bool SmIsSharedValueFor(const wchar_t* lblKey, const wchar_t* valKey) {
    if (KeyIs(lblKey, L"$TRAINING_SP1") && KeyIs(valKey, L"$TRAINING_SP3")) return true; // GRABACION = REVERSAL
    if (KeyIs(lblKey, L"$TRAINING_SP8") &&
        (KeyIs(valKey, L"$TRAINING_SP9") || KeyIs(valKey, L"$TRAINING_SP10") ||
         KeyIs(valKey, L"$TRAINING_SP11") || KeyIs(valKey, L"$TRAINING_SP12") ||
         KeyIs(valKey, L"$TRAINING_SP13"))) return true; // ESPACIO DE GRABACION = ESPACIO N
    if (KeyIs(lblKey, L"$TRAINING_GUARD") && KeyIs(valKey, L"$TRAINING_GUARD")) return true;
    if (KeyIs(lblKey, L"$TRAINING_ACTION") && KeyIs(valKey, L"$TUTORIAL_BASIC_CATEGORY_12")) return true;
    return false;
}

// Determine the focused row from the tail of a full page render block.
static void SmFocusFromTail(int n) {
    if (n <= 0) return;
    if (n >= 4 &&
        lstrcmpW(g_smEvt[n - 4].key, g_smEvt[n - 2].key) == 0 &&
        lstrcmpW(g_smEvt[n - 3].key, g_smEvt[n - 1].key) == 0) {
        lstrcpynW(g_smFocusKey, g_smEvt[n - 2].key, 96);
        lstrcpynW(g_smFocusLabel, g_smEvt[n - 2].text, 128);
        lstrcpynW(g_smFocusValue, g_smEvt[n - 1].text, 96);
        return;
    }
    if (n >= 2) {
        const SmEvt& last = g_smEvt[n - 1];
        const SmEvt& prev = g_smEvt[n - 2];
        if (!SmIsLabelKey(last.key)) {
            lstrcpynW(g_smFocusKey, prev.key, 96);
            lstrcpynW(g_smFocusLabel, prev.text, 128);
            lstrcpynW(g_smFocusValue, last.text, 96);
            return;
        }
        if (lstrcmpW(last.key, prev.key) == 0) {
            lstrcpynW(g_smFocusKey, last.key, 96);
            lstrcpynW(g_smFocusLabel, last.text, 128);
            if (KeyIs(last.key, L"$TRAINING_GUARD")) lstrcpynW(g_smFocusValue, last.text, 96);
            else g_smFocusValue[0] = 0;
            return;
        }
        if (SmIsSharedValueFor(prev.key, last.key)) {
            lstrcpynW(g_smFocusKey, prev.key, 96);
            lstrcpynW(g_smFocusLabel, prev.text, 128);
            lstrcpynW(g_smFocusValue, last.text, 96);
            return;
        }
        lstrcpynW(g_smFocusKey, last.key, 96);
        lstrcpynW(g_smFocusLabel, last.text, 128);
        g_smFocusValue[0] = 0;
        return;
    }
    lstrcpynW(g_smFocusKey, g_smEvt[0].key, 96);
    lstrcpynW(g_smFocusLabel, g_smEvt[0].text, 128);
    g_smFocusValue[0] = 0;
}

static const wchar_t* const kActionKeys[16] = {
    L"$TRAINING_ATTACK_LP", L"$TRAINING_ATTACK_LK", L"$TRAINING_ATTACK_HP", L"$TRAINING_ATTACK_HK",
    L"$OPTION_BUTTON_LPLK_1", L"$OPTION_BUTTON_HPLK_1", L"$OPTION_BUTTON_HPHK_1",
    L"$OPTION_BUTTON_LPHP", L"$OPTION_BUTTON_LKHK",
    L"$OPTION_BUTTON_REC", L"$OPTION_BUTTON_PLAY", L"$OPTION_BUTTONCONFIG_REPEAT",
    L"$OPTION_BUTTON_UP", L"$OPTION_BUTTON_DOWN", L"$TRAINING_LEFT", L"$TRAINING_RIGHT"
};
static int ActionKeyIndex(const wchar_t* k) {
    if (!k) return -1;
    for (int i = 0; i < 16; i++) if (KeyIs(k, kActionKeys[i])) return i;
    return -1;
}
static bool IsDialogOptionKey(const wchar_t* k) {
    if (!k) return false;
    return KeyStarts(k, L"$COMMON_") || KeyIs(k, L"$PAUSE_CANCEL") || KeyIs(k, L"$OPTION_HUD_CANCEL");
}
static bool IsControlRowKey(const wchar_t* k) {
    return KeyIs(k, L"$OPTION_CONTROLS_DEVICE_PLAYER1") || KeyIs(k, L"$OPTION_CONTROLS_BUTTONCONFIG_PLAYER1") ||
           KeyIs(k, L"$OPTION_CONTROLS_DEVICE_PLAYER2") || KeyIs(k, L"$OPTION_CONTROLS_BUTTONCONFIG_PLAYER2");
}
static bool IsControlDeviceKey(const wchar_t* k) {
    return KeyIs(k, L"$OPTION_CONTROLS_DEVICE_PLAYER1") || KeyIs(k, L"$OPTION_CONTROLS_DEVICE_PLAYER2");
}
static bool IsControlValueKey(const wchar_t* k) {
    return KeyIs(k, L"$OPTION_BUTTONCONFIG_KEYBOARD_DEVICE") || KeyIs(k, L"$OPTION_BUTTONCONFIG_UNKOWN_DEVICE");
}

static void Sanitize(char* s) {
    if (!s) return;
    for (; *s; s++) if (*s == '\r' || *s == '\n' || *s == '\t') *s = ' ';
}

static const wchar_t* CmdImgName(const wchar_t* name) {
    struct Ent { const wchar_t* n; const wchar_t* es; const wchar_t* en; };
    static const Ent tab[] = {
        { L"cmd_10_s", L"arriba", L"up" }, { L"cmd_11_s", L"arriba derecha", L"up-right" },
        { L"cmd_12_s", L"derecha", L"right" }, { L"cmd_13_s", L"abajo derecha", L"down-right" },
        { L"cmd_14_s", L"abajo", L"down" }, { L"cmd_15_s", L"abajo izquierda", L"down-left" },
        { L"cmd_16_s", L"izquierda", L"left" }, { L"cmd_17_s", L"arriba izquierda", L"up-left" },
        { L"cmd_18_s", L"HP", L"HP" }, { L"cmd_19_s", L"HK", L"HK" },
        { L"cmd_20_s", L"LP", L"LP" }, { L"cmd_21_s", L"LK", L"LK" },
        { L"cmd_22_s", L"EX", L"EX" }, { L"cmd_23_s", L"Super Cancel", L"Super Cancel" },
        { L"cmd_24_s", L"Advanced Cancel", L"Advanced Cancel" },
        { L"cmd_25_s", L"Special", L"Special" }, { L"cmd_26_s", L"m\u00e1s", L"plus" },
        { L"cmd_27_s", L"o", L"or" }, { L"cmd_28_s", L"cerca", L"close" },
        { L"cmd_29_s", L"en el aire", L"in the air" },
        { L"cmd_30_s", L"cerca en el aire", L"close in the air" },
        { L"cmd_31_s", L"tambi\u00e9n en el aire", L"also in the air" },
        { L"cmd_32_s", L"durante izquierda", L"during left" },
        { L"cmd_33_s", L"durante derecha", L"during right" },
        { L"cmd_34_s", L"r\u00e1pidamente", L"rapidly" },
        { L"cmd_35_s", L"tambi\u00e9n r\u00e1pidamente", L"also rapidly" },
        { L"cmd_36_s", L"m\u00e1s", L"more" }, { L"cmd_37_s", L"mantener", L"hold" },
        { L"cmd_38_s", L"soltar", L"release" },
        { L"cmd_40_s", L"cerca de la pantalla en el aire", L"near screen in the air" },
        { L"cmd_41_s", L"", L"" }, { L"cmd_42_s", L"Climax Cancel", L"Climax Cancel" },
        { L"cmd_43_s", L"CROSS", L"CROSS" }, { L"cmd_44_s", L"usar MAX", L"use MAX" },
        { L"cmd_45_s", L"MAX", L"MAX" },
        { L"cmd_46_s", L"bot\u00f3n izquierda", L"left button" },
        { L"cmd_47_s", L"bot\u00f3n arriba", L"up button" },
        { L"cmd_48_s", L"bot\u00f3n derecha", L"right button" },
        { L"cmd_49_s", L"bot\u00f3n abajo", L"down button" },
        { L"cmd_50_s", L"uso r\u00e1pido", L"quick use" },
        { L"btn_key_enter", L"Enter", L"Enter" }, { L"btn_key_Esc", L"Esc", L"Esc" },
        { L"btn_key_Tab", L"Tab", L"Tab" }, { L"btn_key_Del", L"Supr", L"Del" },
        { L"btn_key_T", L"T", L"T" }, { L"btn_key_Y", L"Y", L"Y" },
        { L"btn_key_Page_Up", L"ReP\u00e1g", L"PgUp" },
        { L"btn_key_Page_Down", L"AvP\u00e1g", L"PgDn" },
        { L"btn_key_01", L"1", L"1" }, { L"btn_key_02", L"2", L"2" }, { L"btn_key_03", L"3", L"3" },
        { L"btn_key_Z", L"Z", L"Z" }, { L"btn_key_HNBM", L"H, N, B, M", L"H, N, B, M" },
    };
    bool es = (g_lang == LANG_ES);
    for (int i = 0; i < (int)(sizeof(tab) / sizeof(tab[0])); i++)
        if (lstrcmpW(name, tab[i].n) == 0) return es ? tab[i].es : tab[i].en;
    return nullptr;
}

static const wchar_t* BracketTokenName(const wchar_t* nm) {
    struct Ent { const wchar_t* n; const wchar_t* es; const wchar_t* en; };
    static const Ent tab[] = {
        { L"1_CMD", L"abajo izquierda", L"down-left" }, { L"2_CMD", L"abajo", L"down" },
        { L"3_CMD", L"abajo derecha", L"down-right" }, { L"4_CMD", L"izquierda", L"left" },
        { L"5_CMD", L"neutro", L"neutral" }, { L"6_CMD", L"derecha", L"right" },
        { L"7_CMD", L"arriba izquierda", L"up-left" }, { L"8_CMD", L"arriba", L"up" },
        { L"9_CMD", L"arriba derecha", L"up-right" },
        { L"LP", L"LP", L"LP" }, { L"LK", L"LK", L"LK" }, { L"HP", L"HP", L"HP" }, { L"HK", L"HK", L"HK" },
        { L"EX", L"EX", L"EX" }, { L"SC", L"Super Cancel", L"Super Cancel" },
        { L"AC", L"Advanced Cancel", L"Advanced Cancel" }, { L"SEC", L"Special", L"Special" },
        { L"+", L"más", L"plus" }, { L"OR", L"o", L"or" }, { L"CLOSE", L"cerca", L"close" },
        { L"AIR", L"en el aire", L"in the air" }, { L"CLOSE_AIR", L"cerca en el aire", L"close in the air" },
        { L"ALSO_AIR", L"también en el aire", L"also in the air" },
        { L"DURING_LEFT", L"durante izquierda", L"during left" },
        { L"DURING_RIGHT", L"durante derecha", L"during right" },
        { L"RAPIDLY", L"rápidamente", L"rapidly" }, { L"ALSO_RAPIDLY", L"también rápidamente", L"also rapidly" },
        { L"MORE", L"más", L"more" }, { L"HOLD", L"mantener", L"hold" }, { L"RELEASE", L"soltar", L"release" },
        { L"NEARSCREEN_AIR", L"cerca de la pantalla en el aire", L"near screen in the air" },
        { L"CC", L"Climax Cancel", L"Climax Cancel" }, { L"CROSS", L"CROSS", L"CROSS" },
        { L"MAX_USE", L"usar MAX", L"use MAX" }, { L"MAX", L"MAX", L"MAX" },
        { L"QUICK_USE", L"uso rápido", L"quick use" }, { L"REC", L"REC", L"REC" },
        { L"PLAY", L"REPRODUCIR", L"PLAY" }, { L"REPEAT", L"REPETIR", L"REPEAT" },
        { L"T", L"T", L"T" }, { L"Y", L"Y", L"Y" }, { L"1", L"1", L"1" }, { L"2", L"2", L"2" },
        { L"3", L"3", L"3" }, { L"Z", L"Z", L"Z" }, { L"DEL", L"Supr", L"Del" },
        { L"PgUp", L"RePág", L"PgUp" }, { L"PgDn", L"AvPág", L"PgDn" }, { L"HNBM", L"H, N, B, M", L"H, N, B, M" },
    };
    bool es = (g_lang == LANG_ES);
    for (int i = 0; i < (int)(sizeof(tab) / sizeof(tab[0])); i++)
        if (lstrcmpW(nm, tab[i].n) == 0) return es ? tab[i].es : tab[i].en;
    return nullptr;
}

static void CleanText(const wchar_t* src, wchar_t* dst, int cap) {
    if (!dst || cap <= 0) return;
    dst[0] = 0;
    if (!src) return;
    int n = 0;
    bool lastSpace = true;
    const wchar_t* p = src;
    while (*p && n < cap - 1) {
        wchar_t c = *p;
        if (c == L'<') {
            // Find tag end
            const wchar_t* q = p;
            while (*q && *q != L'>') q++;
            // Extract src='...' or src="..." if present
            const wchar_t* s = p;
            const wchar_t* nameStart = nullptr;
            while (s < q) {
                if ((s[0] == L's' || s[0] == L'S') && s[1] == L'r' && s[2] == L'c' && s[3] == L'=') {
                    s += 4;
                    if (*s == L'\'' || *s == L'\"') { s++; nameStart = s; break; }
                }
                s++;
            }
            if (nameStart) {
                wchar_t nm[96]; int k = 0;
                while (nameStart < q && *nameStart && *nameStart != L'\'' && *nameStart != L'\"' && *nameStart != L' ' && k < 95)
                    nm[k++] = *nameStart++;
                nm[k] = 0;
                const wchar_t* rep = CmdImgName(nm);
                if (rep && rep[0]) {
                    if (n > 0 && !lastSpace) { dst[n++] = L' '; }
                    for (const wchar_t* r = rep; *r && n < cap - 2; r++) {
                        if (*r == L' ') { if (!lastSpace) { dst[n++] = L' '; lastSpace = true; } }
                        else { dst[n++] = *r; lastSpace = false; }
                    }
                    if (n < cap - 2 && !lastSpace) { dst[n++] = L' '; lastSpace = true; }
                }
            }
            p = (*q == L'>') ? q + 1 : q;
            continue;
        }
        if (c == L'[') {
            const wchar_t* q = p + 1;
            while (*q && *q != L']' && (q - p) < 24) q++;
            if (*q == L']') {
                wchar_t nm[32]; int k = 0;
                for (const wchar_t* s2 = p + 1; s2 < q && k < 31; s2++) nm[k++] = *s2;
                nm[k] = 0;
                const wchar_t* rep = BracketTokenName(nm);
                if (rep) {
                    if (n > 0 && !lastSpace) { dst[n++] = L' '; }
                    for (const wchar_t* r = rep; *r && n < cap - 2; r++) {
                        if (*r == L' ') { if (!lastSpace) { dst[n++] = L' '; lastSpace = true; } }
                        else { dst[n++] = *r; lastSpace = false; }
                    }
                    if (n < cap - 2 && !lastSpace) { dst[n++] = L' '; lastSpace = true; }
                    p = q + 1;
                    continue;
                }
            }
        }
        if (c == L'&') {
            if (KeyStarts(p, L"&quot;")) { c = L'\"'; p += 6; }
            else if (KeyStarts(p, L"&amp;")) { c = L'&'; p += 5; }
            else if (KeyStarts(p, L"&lt;")) { c = L'<'; p += 4; }
            else if (KeyStarts(p, L"&gt;")) { c = L'>'; p += 4; }
            else if (KeyStarts(p, L"&nbsp;")) { c = L' '; p += 6; }
            else if (KeyStarts(p, L"&#39;")) { c = L'\''; p += 5; }
            else if (KeyStarts(p, L"&apos;")) { c = L'\''; p += 6; }
            else { p++; continue; }
        } else {
            p++;
        }
        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (c == L' ') {
            if (!lastSpace) { dst[n++] = L' '; lastSpace = true; }
        } else {
            dst[n++] = c;
            lastSpace = false;
        }
    }
    while (n > 0 && dst[n - 1] == L' ') n--;
    dst[n] = 0;
    // Small locale polish: official es_MX strings use "or" as separator
    if (g_lang == LANG_ES) {
        for (int i = 0; i + 4 < n; i++) {
            if (dst[i] == L' ' && dst[i + 1] == L'o' && dst[i + 2] == L'r' &&
                (dst[i + 3] == L' ' || dst[i + 3] == 0)) dst[i + 2] = L' ';
        }
        int w = 0; bool sp = true;
        for (int i = 0; i < n; i++) {
            if (dst[i] == L' ') { if (!sp) dst[w++] = L' '; sp = true; }
            else { dst[w++] = dst[i]; sp = false; }
        }
        while (w > 0 && dst[w - 1] == L' ') w--;
        dst[w] = 0;
    }
}

static void SpeechInit() {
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

static void SpeechSilence() {
    if (g_useTolk && g_tolkSilence) g_tolkSilence();
    else if (g_useSapi && g_sapiVoice) g_sapiVoice->Speak(L"", SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
}

static void Speak(const wchar_t* text, bool interrupt, bool dedupe = false) {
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
static void SpeechDrain() {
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

// ---- Command list helpers --------------------------------------------------
static void CmdResetPage() {
    g_cmdMoveCount = 0;
    g_cmdCursor = 0;
    g_cmdPendingMove = -1;
    g_cmdSection[0] = 0;
    g_cmdPageTitle[0] = 0;
    g_cmdLastSpokenSection[0] = 0;
}

static void CmdOpenStartLocked() {
    SmClose();
    g_cmdOpen = true;
    g_cmdLevel = 0;
    CmdResetPage();
    g_cmdCharName[0] = 0;
    g_cmdCharEvtCount = 0;
    g_cmdCharEvtSeen = 0;
    g_cmdCharEvtDirty = false;
    g_cmdPagePending = false;
    g_cmdOpenSpeechPending = true;
    g_cmdOpenSpeechTick = GetTickCount();
}

static void CmdRosterAdd(const wchar_t* key, const wchar_t* text) {
    if (!key || !key[0] || !text || !text[0]) return;
    for (int i = 0; i < g_cmdRosterCount; i++)
        if (lstrcmpW(g_cmdRosterKey[i], key) == 0) return;
    if (g_cmdRosterCount < 64) {
        lstrcpynW(g_cmdRosterKey[g_cmdRosterCount], key, 32);
        lstrcpynW(g_cmdRosterName[g_cmdRosterCount], text, 48);
        g_cmdRosterCount++;
    }
}

static void CmdBuildMoveText(int idx, bool includeSection, wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (idx < 0 || idx >= g_cmdMoveCount) return;
    const CmdMove& m = g_cmdMoves[idx];
    if (includeSection && m.section[0] && lstrcmpW(m.section, g_cmdLastSpokenSection) != 0 &&
        lstrcmpW(m.section, g_cmdPageTitle) != 0) {
        lstrcpynW(out, m.section, cap);
        lstrcatW(out, L". ");
        lstrcpynW(g_cmdLastSpokenSection, m.section, 128);
    }
    int n = lstrlenW(out);
    lstrcpynW(out + n, m.name, cap - n);
    if (m.cmd[0]) {
        lstrcatW(out, L". ");
        lstrcatW(out, m.cmd);
    }
    wchar_t pos[64];
    wsprintfW(pos, Tr(MSG_CMD_POS), idx + 1, g_cmdMoveCount);
    lstrcatW(out, pos);
}

static void CmdBuildOpenSpeech(wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    lstrcpynW(out, Tr(MSG_CMD_OPEN), cap);
    int idx = (g_lastBattleCaharaArg == 1) ? g_battleCaharaNo[1] : g_battleCaharaNo[0];
    if (idx >= 0 && idx < g_cmdRosterCount && g_cmdRosterName[idx][0]) {
        lstrcatW(out, L". ");
        lstrcatW(out, g_cmdRosterName[idx]);
    }
}

// Feed command-list translations (called with g_speechCs held).
static void CmdFeed(const char* inst, const wchar_t* key, const wchar_t* clean, DWORD now) {
    if (!g_cmdOpen) return;
    if (lstrcmpA(inst, "player") == 0) {
        lstrcpynW(g_cmdCharName, clean, 128);
        g_cmdLevel = 1;
        CmdResetPage();
        g_cmdOpenSpeechPending = false;
        g_cmdPagePending = true;
        g_cmdPageTick = now;
        return;
    }
    if (lstrcmpA(inst, "title_text") == 0) {
        if (KeyIs(key, L"$PAUSE_COMMANDLIST")) return;
        if (g_cmdLevel == 0) g_cmdLevel = 1;
        CmdResetPage();
        lstrcpynW(g_cmdPageTitle, clean, 160);
        g_cmdPagePending = true;
        g_cmdPageTick = now;
        return;
    }
    if (lstrcmpA(inst, "name_text") == 0) {
        if (g_cmdLevel == 0) {
            CmdRosterAdd(key, clean);
            if (g_cmdCharEvtCount < 8) lstrcpynW(g_cmdCharEvts[g_cmdCharEvtCount++], clean, 64);
            if (g_cmdCharEvtSeen < 1000) g_cmdCharEvtSeen++;
            g_cmdCharEvtTick = now;
            g_cmdCharEvtDirty = true;
            return;
        }
        if (KeyStarts(key, L"$SKILL_")) {
            if (g_cmdMoveCount < CMD_MAX_MOVES) {
                CmdMove& m = g_cmdMoves[g_cmdMoveCount];
                lstrcpynW(m.section, g_cmdSection, 128);
                lstrcpynW(m.name, clean, 192);
                m.cmd[0] = 0;
                g_cmdPendingMove = g_cmdMoveCount;
                g_cmdMoveCount++;
            }
            g_cmdPagePending = true;
            g_cmdPageTick = now;
        } else {
            lstrcpynW(g_cmdSection, clean, 128);
            g_cmdPagePending = true;
            g_cmdPageTick = now;
        }
        return;
    }
    if (lstrcmpA(inst, "command_text") == 0) {
        if (g_cmdLevel == 0) g_cmdLevel = 1;
        if (g_cmdPendingMove >= 0 && g_cmdPendingMove < g_cmdMoveCount) {
            CmdMove& m = g_cmdMoves[g_cmdPendingMove];
            if (m.cmd[0]) { lstrcatW(m.cmd, L" "); lstrcatW(m.cmd, clean); }
            else lstrcpynW(m.cmd, clean, 384);
            g_cmdPendingMove = -1;
        }
        g_cmdPagePending = true;
        g_cmdPageTick = now;
        return;
    }
}

// Called from OnPhysicalKeyDown when the command list is open.
static void CmdOnPhysicalKey(int vk) {
    if (!g_cmdOpen) return;
    if (vk == 0x1B) {
        if (g_cmdLevel == 0) {
            EnterCriticalSection(&g_speechCs);
            g_cmdOpen = false;
            g_cmdOpenSpeechPending = false;
            g_cmdCharEvtCount = 0; g_cmdCharEvtSeen = 0; g_cmdCharEvtDirty = false;
            g_cmdPagePending = false;
            g_smOpen = true;
            g_smClosePending = false;
            g_smEvtCount = 0; g_smEvtDirty = false;
            lstrcpynW(g_smFocusKey, L"$PAUSE_COMMANDLIST", 96);
            lstrcpynW(g_smFocusLabel, Tr(MSG_CMD_LIST_TITLE), 128);
            g_smFocusValue[0] = 0;
            LeaveCriticalSection(&g_speechCs);
            Speak(Tr(MSG_CMD_LIST_TITLE), true, true);
        } else {
            wchar_t name[128];
            EnterCriticalSection(&g_speechCs);
            g_cmdLevel = 0;
            g_cmdCharEvtCount = 0; g_cmdCharEvtSeen = 0; g_cmdCharEvtDirty = false;
            g_cmdOpenSpeechPending = false;
            g_cmdPagePending = false;
            lstrcpynW(name, g_cmdCharName, 128);
            LeaveCriticalSection(&g_speechCs);
            wchar_t msg[256];
            lstrcpynW(msg, Tr(MSG_CMD_SELECT_CHAR), 256);
            if (name[0]) { lstrcatW(msg, L". "); lstrcatW(msg, name); }
            Speak(msg, true, true);
        }
        return;
    }
    if (g_cmdLevel != 1) return;
    if (vk == 0x26 || vk == 0x28) { // Up / Down move cursor in the move list
        wchar_t msg[1600];
        msg[0] = 0;
        EnterCriticalSection(&g_speechCs);
        if (g_cmdMoveCount > 0) {
            int nc = g_cmdCursor + (vk == 0x28 ? 1 : -1);
            if (nc < 0) lstrcpynW(msg, Tr(MSG_CMD_LIST_START), 1600);
            else if (nc >= g_cmdMoveCount) lstrcpynW(msg, Tr(MSG_CMD_LIST_END), 1600);
            else {
                g_cmdCursor = nc;
                CmdBuildMoveText(nc, true, msg, 1600);
            }
        }
        LeaveCriticalSection(&g_speechCs);
        if (msg[0]) Speak(msg, true, true);
    }
}

// ---- Key bindings (Options > Control > Button Config) ---------------------
static bool ReadBindings(int playerIdx, int out[16]) {
    if (!out) return false;
    uintptr_t base = 0;
    if (!SafeMem((const void*)(g_base + 0xa97480), &base, 8) || !base) return false;
    uint8_t src[0x400];
    if (!SafeMem((const void*)(base + 0x218810 + (uintptr_t)playerIdx * 0x420), src, 0x400)) return false;
    int dst[64];
    for (int i = 0; i < 64; i++) dst[i] = -1;
    typedef int (*ConvFn)(const void*, int*);
    ((ConvFn)(g_base + 0xda310))(src, dst);
    for (int i = 0; i < 16; i++) out[i] = dst[i];
    if (g_bcOverlayValid) for (int i = 0; i < 16; i++) if (g_bcOverlay[i] != 0x7fffffff) out[i] = g_bcOverlay[i];
    return true;
}

static void VkName(int vk, wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    if (vk <= 0) { lstrcpynW(out, Tr(MSG_KEY_UNASSIGNED), cap); return; }
    UINT sc = MapVirtualKeyW((UINT)vk, 0);
    LONG lp = (LONG)(sc << 16);
    if ((vk >= 0x21 && vk <= 0x28) || vk == 0x2D || vk == 0x2E || vk == 0x90 || vk == 0x91) lp |= (1 << 24);
    wchar_t buf[64];
    int n = GetKeyNameTextW(lp, buf, 64);
    if (n > 0 && buf[0]) lstrcpynW(out, buf, cap);
    else lstrcpynW(out, Tr(MSG_KEY_UNKNOWN), cap);
}

static void OnPhysicalKeyDown(int vk);

// Feed translated UI text from TranslatorImpl::Translate
static void FeedReader(const char* inst, const wchar_t* keyW, const wchar_t* rawResult) {
    if (!rawResult || !rawResult[0]) return;
    wchar_t clean[1024];
    CleanText(rawResult, clean, 1024);
    if (!clean[0]) return;
    bool isTitleMain = (lstrcmpA(inst, "title") == 0);
    bool isTitleText = (lstrcmpA(inst, "title_text") == 0);
    wchar_t keyCopy[128] = { 0 };
    if (keyW) lstrcpynW(keyCopy, keyW, 128);
    bool isPercentValue = isTitleText && KeyContains(keyCopy, L"$RESULT_COMMON_SCORE_PERCENT");
    bool isValue     = (lstrcmpA(inst, "content_text") == 0) || isPercentValue;
    bool isDescField = (lstrcmpA(inst, "textField") == 0);
    bool isDescText  = (lstrcmpA(inst, "text") == 0);
    bool isInfoText  = (lstrcmpA(inst, "info") == 0);
    bool isMessageText = (lstrcmpA(inst, "message_text") == 0);
    bool isCommandText = (lstrcmpA(inst, "command_text") == 0);
    bool isNameText  = (lstrcmpA(inst, "name_text") == 0);
    bool isFieldTitle = (lstrcmpA(inst, "textFieldTitle") == 0);
    bool isLabel = (isTitleMain || isTitleText) && !isPercentValue;

    DWORD now = GetTickCount();
    EnterCriticalSection(&g_speechCs);

    // --- Story telop / subtitles ---
    if (lstrcmpA(inst, "telop_text") == 0) {
        lstrcpynW(g_telopPendingMsg, clean, 1600);
        g_telopPendingTick = now;
        g_telopPendingValid = true;
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Versus controller select ---
    if (isTitleText && KeyIs(keyCopy, L"$CONTROLLERSELECT_TITLE")) {
        g_ctrlSelActive = true;
        g_ctrlPos = 0;
        lstrcpynW(g_ctrlTitle, clean, 128);
        g_ctrlPending = true;
        g_ctrlAnnounced = false;
        g_ctrlTick = now;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_ctrlSelActive && (lstrcmpA(inst, "left_cpu_text") == 0 || lstrcmpA(inst, "right_cpu_text") == 0)) {
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_ctrlSelActive && isLabel) {
        g_ctrlSelActive = false;
        g_ctrlPending = false;
    }

    // --- Player Data: My Ranking ---
    if (isTitleText && KeyIs(keyCopy, L"$PLAYERDATA_MYRANKING")) {
        MyRankReset();
        g_myRankActive = true;
        lstrcpynW(g_myRankTitle, clean, 128);
        g_myRankPending = true;
        g_myRankTick = now;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_curScreenId == 27 && IsMyRankTabKey(keyCopy) &&
        (isDescField || lstrcmpA(inst, "textField_line") == 0)) {
        if (lstrcmpA(inst, "textField_line") == 0) {
            lstrcpynW(g_myRankTabKey, keyCopy, 64);
            lstrcpynW(g_myRankTabName, clean, 64);
            g_myRankActive = true;
            g_myRankPending = true;
            g_myRankTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Story Continue Service menu ---
    if (isTitleText && (KeyIs(keyCopy, L"STORY_CONTINUESERVICE") || KeyIs(keyCopy, L"$STORY_CONTINUESERVICE"))) {
        ContinueReset();
        ServiceReset();
        g_serviceActive = true;
        g_serviceEvtTick = now;
        g_serviceEvtDirty = true;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_serviceActive && isDescField && IsServiceOptionKey(keyCopy)) {
        if (g_serviceEvtCount < 10) {
            ServiceEvt& e = g_serviceEvt[g_serviceEvtCount++];
            lstrcpynW(e.key, keyCopy, 64);
            lstrcpynW(e.text, clean, 128);
            g_serviceEvtTick = now;
            g_serviceEvtDirty = true;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_serviceActive && isLabel &&
        !KeyIs(keyCopy, L"STORY_CONTINUESERVICE") && !KeyIs(keyCopy, L"$STORY_CONTINUESERVICE")) {
        g_serviceActive = false;
        g_serviceEvtDirty = false;
    }

    // --- Story continue prompt ---
    if (lstrcmpA(inst, "info_text") == 0 && KeyStarts(keyCopy, L"$BATTLE_PRESSOPTION")) {
        if (g_continueActive) {
            lstrcpynW(g_continueInstr, clean, 128);
            g_continuePromptPending = true;
            g_continueTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Story result score rows ---
    if (g_curScreenId == 14) {
        if (isTitleMain && KeyStarts(keyCopy, L"$RESULT_STORY_SCORE_")) {
            if (g_resScoreCount < 12) {
                ResultScoreRow& r = g_resScoreRows[g_resScoreCount++];
                lstrcpynW(r.key, keyCopy, 64);
                lstrcpynW(r.text, clean, 128);
                g_resScoreTick = now;
                g_resScoreDirty = true;
            }
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (lstrcmpA(inst, "unit") == 0 && KeyContains(keyCopy, L"$RESULT_COMMON_SCORE_")) {
            if (KeyContains(keyCopy, L"SCORE_PT")) lstrcpynW(g_resultUnit, clean, 32);
            LeaveCriticalSection(&g_speechCs);
            return;
        }
    }

    // --- Result transition menu (Rematch / Order / Member / Main menu / Replay) ---
    if ((g_resMenuActive || g_curScreenId == 14) && isDescField && IsResultMenuKey(keyCopy)) {
        if (!g_resMenuActive) { ResMenuReset(); g_resMenuActive = true; }
        if (g_resEvtCount < 12) {
            ResEvt& e = g_resEvt[g_resEvtCount++];
            lstrcpynW(e.key, keyCopy, 64);
            lstrcpynW(e.text, clean, 128);
            g_resEvtTick = now;
            g_resEvtDirty = true;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Versus Handicap selection ---
    if (isTitleText && KeyIs(keyCopy, L"$MEMBER_HANDICAP")) {
        HandicapReset();
        g_handicapActive = true;
        lstrcpynW(g_handicapTitle, clean, 128);
        g_handicapEvtTick = now;
        g_handicapEvtDirty = true;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_handicapActive && isDescField && IsHandicapOptionKey(keyCopy)) {
        if (g_handicapEvtCount < 8) {
            HandicapEvt& e = g_handicapEvt[g_handicapEvtCount++];
            lstrcpynW(e.key, keyCopy, 64);
            lstrcpynW(e.text, clean, 128);
            g_handicapEvtTick = now;
            g_handicapEvtDirty = true;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_handicapActive && isLabel) {
        g_handicapActive = false;
        g_handicapEvtDirty = false;
    }

    // --- Customization: color + clothing selection ---
    // On the custom screen both selectors are rendered together:
    // title_text $MEMBER_CUSTOM_COLORSELECT + inst="text" "<font...>$COMMON_N</font>"
    // title_text $MEMBER_CUSTOM_CLOTHESSELECT + inst="text" $MEMBERSELECT_CLOTHES_*
    if (isTitleText && KeyIs(keyCopy, L"$MEMBER_CUSTOM_COLORSELECT")) {
        g_customActive = true;
        lstrcpynW(g_colorTitle, clean, 128);
        g_colorValue[0] = 0;
        g_clothesTitle[0] = 0;
        g_clothesValue[0] = 0;
        g_colorLast[0] = 0;
        g_clothesLast[0] = 0;
        g_customPending = true;
        g_customAnnounced = false;
        g_customTick = now;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (isTitleText && KeyIs(keyCopy, L"$MEMBER_CUSTOM_CLOTHESSELECT")) {
        g_customActive = true;
        lstrcpynW(g_clothesTitle, clean, 128);
        g_customPending = true;
        g_customTick = now;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (isTitleText && KeyIs(keyCopy, L"$MEMBER_CUSTOM")) {
        g_customActive = true;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_customActive && isDescText && KeyContains(keyCopy, L"$COMMON_")) {
        if (lstrcmpW(g_colorValue, clean) != 0 || !g_customAnnounced) {
            lstrcpynW(g_colorValue, clean, 64);
            g_customPending = true;
            g_customTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_customActive && isDescText && KeyContains(keyCopy, L"CLOTHES")) {
        if (lstrcmpW(g_clothesValue, clean) != 0 || !g_customAnnounced) {
            lstrcpynW(g_clothesValue, clean, 128);
            g_customPending = true;
            g_customTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_customActive && isLabel) {
        // Another title/label means we left the custom screen.
        g_customActive = false;
        g_customPending = false;
    }
    if (g_customActive && isDescField &&
        (KeyStarts(keyCopy, L"FULLNAME_") || KeyStarts(keyCopy, L"NAME_"))) {
        g_customActive = false;
        g_customPending = false;
    }

    // --- Order select screen (04_OrderSelect.gfx) ---
    // The movie translates all six roster names as name_text at load. Do not treat them as a
    // dialogue speaker; collect both teams and announce them together with the screen title.
    if (g_curScreenId == 12) {
        if (isTitleText && KeyIs(keyCopy, L"$ORDER_TITLE")) {
            g_orderTitle[0] = 0; g_orderMsg[0] = 0; g_orderNameCount = 0;
            lstrcpynW(g_orderTitle, clean, 128);
            g_orderPending = true; g_orderAnnounced = false; g_orderTick = now;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (isDescField && KeyIs(keyCopy, L"$ORDER_MESSAGE")) {
            lstrcpynW(g_orderMsg, clean, 512);
            g_orderPending = true; g_orderTick = now;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (isNameText && (KeyStarts(keyCopy, L"NAME_") || KeyStarts(keyCopy, L"FULLNAME_"))) {
            // Both teams can share characters (e.g. mirror teams), so duplicates are valid.
            if (g_orderNameCount < 8) lstrcpynW(g_orderNames[g_orderNameCount++], clean, 128);
            g_orderPending = true; g_orderTick = now;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (isDescField && KeyStarts(keyCopy, L"$GUIDE_")) {
            LeaveCriticalSection(&g_speechCs);
            return;
        }
    }

    // --- Command list (training pause > Lista de comandos) ---
    if (g_cmdOpen && isDescField && KeyStarts(keyCopy, L"$PAUSE_")) {
        // Safety: pause menu text arriving while command list was open means it closed by another path.
        g_cmdOpen = false;
        g_cmdOpenSpeechPending = false;
        g_cmdPagePending = false;
        g_smOpen = true;
    }
    bool isCmdPlayer = (lstrcmpA(inst, "player") == 0);
    if (!g_cmdOpen) {
        bool startCmd = false;
        if (isTitleText && KeyIs(keyCopy, L"$PAUSE_COMMANDLIST")) startCmd = true;
        else if (isNameText && KeyStarts(keyCopy, L"$SKILL_")) startCmd = true;
        else if (isNameText && g_smOpen && (KeyStarts(keyCopy, L"NAME_") || KeyStarts(keyCopy, L"FULLNAME_"))) startCmd = true;
        if (startCmd) CmdOpenStartLocked();
    }
    if (g_cmdOpen && (isTitleText || isNameText || isCommandText || isCmdPlayer)) {
        CmdFeed(inst, keyCopy, clean, now);
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Tutorial / story message texts ---
    if (isMessageText || isCommandText || isNameText) {
        g_dialogActive = false;
        SmClose();
        if (isNameText) {
            lstrcpynW(g_speakerName, clean, 128);
            g_speakerTick = now;
        } else {
            if (g_msgPendingValid && (now - g_msgPendingTick) < 120 && g_msgPending[0]) {
                int curLen = lstrlenW(g_msgPending);
                if (curLen < 1300) {
                    lstrcatW(g_msgPending, L". ");
                    int pos2 = lstrlenW(g_msgPending);
                    lstrcpynW(g_msgPending + pos2, clean, 1600 - pos2);
                }
            } else {
                g_msgPending[0] = 0;
                if (g_speakerName[0] && (now - g_speakerTick) < 700) {
                    lstrcpynW(g_msgPending, g_speakerName, 1600);
                    lstrcatW(g_msgPending, L". ");
                    lstrcatW(g_msgPending, clean);
                    g_speakerName[0] = 0;
                } else {
                    lstrcpynW(g_msgPending, clean, 1600);
                }
            }
            g_msgPendingValid = true;
            g_msgPendingTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Button Config device title ("Teclado") ---
    if (isFieldTitle && KeyContains(keyCopy, L"OPTION_BUTTONCONFIG")) {
        SmClose();
        lstrcpynW(g_bcDeviceName, clean, 64);
        if (g_uiMode != UI_BUTTONCFG) {
            g_uiMode = UI_BUTTONCFG;
            g_bcPlayer = g_pendingBcPlayer;
            g_bcFocusIdx = 0;
            g_bcOpenPending = true;
            g_bcOpenTick = now;
            g_bcFrameFull = false;
            g_bcActionEvents = 0;
            g_bcEventStart = now;
            g_bcNavDirty = false;
            g_bcAssigning = false;
            g_bcAssignIdx = -1;
            for (int i = 0; i < 17; i++) { g_bcActionLabel[i][0] = 0; g_bcActionLabelValid[i] = false; }
            g_dirty = false; g_batchMode = false; g_candValid = false;
            g_burstCount = 0; g_burstStart = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- dialogs ---
    if (g_dialogActive && (now - g_dialogLastTick) > 2500) {
        g_dialogActive = false; g_dialogCollect = false; g_dialogOpenPending = false;
    }
    if (isTitleText && KeyStarts(keyCopy, L"$POPUP_")) {
        g_dialogActive = true; g_dialogCollect = true; g_dialogOpenPending = true;
        SmClose();
        lstrcpynW(g_dialogQuestion, clean, 512);
        g_dialogBody[0] = 0;
        g_dialogOptCount = 0;
        g_dialogFocusKey[0] = 0; g_dialogFocusLabel[0] = 0;
        g_dialogNavCount = 0;
        g_dialogCollectTick = now; g_dialogLastTick = now;
        g_batchMode = false; g_candValid = false; g_dirty = false;
        g_burstCount = 0; g_burstStart = now;
        if (g_uiMode == UI_BUTTONCFG) g_bcNavDirty = false;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_dialogActive && isDescText && g_dialogCollect) {
        lstrcpynW(g_dialogBody, clean, 1024);
        g_dialogCollectTick = now; g_dialogLastTick = now;
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (g_dialogActive && isDescField && IsDialogOptionKey(keyCopy)) {
        g_dialogLastTick = now;
        if (g_dialogCollect) {
            bool exists = false;
            for (int i = 0; i < g_dialogOptCount; i++) if (KeyIs(g_dialogOptKey[i], keyCopy)) exists = true;
            if (!exists && g_dialogOptCount < 6) {
                lstrcpynW(g_dialogOptKey[g_dialogOptCount], keyCopy, 64);
                lstrcpynW(g_dialogOptLabel[g_dialogOptCount], clean, 64);
                g_dialogOptCount++;
            }
            g_dialogCollectTick = now;
        } else {
            bool exists = false;
            for (int i = 0; i < g_dialogNavCount; i++) if (KeyIs(g_dialogNavKeys[i], keyCopy)) exists = true;
            if (!exists && g_dialogNavCount < 4) {
                lstrcpynW(g_dialogNavKeys[g_dialogNavCount], keyCopy, 64);
                g_dialogNavCount++;
                g_dialogNavTick = now;
            }
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- ScreenMenu (pause / tutorial / training screen menu) ---
    if (g_smOpen) {
        if (isTitleText && !KeyStarts(keyCopy, L"$POPUP_")) {
            g_smClosePending = false;
            lstrcpynW(g_smTitle, clean, 128);
            g_smEvtCount = 0;
            g_smEvtTick = now;
            g_smEvtDirty = true;
            g_smAwaitOpen = true;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (lstrcmpA(inst, "page") == 0) {
            g_smClosePending = false;
            lstrcpynW(g_smPageText, clean, 128);
            g_smEvtCount = 0;
            g_smEvtTick = now;
            g_smEvtDirty = true;
            g_smPageChange = true;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (isDescField) {
            if (!KeyContains(keyCopy, L"GUIDE_")) g_smClosePending = false;
            if (KeyContains(keyCopy, L"GUIDE_") || now < g_smIgnoreBlockUntil) {
                LeaveCriticalSection(&g_speechCs);
                return;
            }
            if (g_smEvtCount < 96) {
                SmEvt& e = g_smEvt[g_smEvtCount++];
                lstrcpynW(e.key, keyCopy, 96);
                lstrcpynW(e.text, clean, 128);
                g_smEvtTick = now;
                g_smEvtDirty = true;
            }
            LeaveCriticalSection(&g_speechCs);
            return;
        }
    }

    // --- Options tab header (textField / textField_line) ---
    if ((isDescField || lstrcmpA(inst, "textField_line") == 0) && IsOptionTabKey(keyCopy)) {
        if (lstrcmpA(inst, "textField_line") == 0) {
            lstrcpynW(g_optTabKey, keyCopy, 64);
            lstrcpynW(g_optTabName, clean, 64);
            g_optTabTick = now;
            g_optTabPending = true;
            // Start a fresh row state for the new tab.
            g_curLabel[0] = 0; g_curLabelKey[0] = 0;
            g_curValue[0] = 0; g_curDesc[0] = 0;
            g_curHasValue = false; g_curHasDesc = false;
            g_lastLabelKind = 0; g_lastLabelTick = 0;
            g_dirty = false; g_dirtyTick = 0;
            g_batchMode = false; g_candValid = false;
            g_burstCount = 0; g_burstStart = now;
            g_suppressUntil = 0; g_lastBatchEventTick = now;
            if (!KeyIs(keyCopy, L"PAUSE_BUTTONCONFIG_S")) g_uiMode = UI_NONE;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Options > Control tab rows (textField instances) ---
    if (isDescField && (IsControlRowKey(keyCopy) || IsControlValueKey(keyCopy))) {
        if (!KeyIs(g_optTabKey, L"PAUSE_BUTTONCONFIG_S")) {
            // Hidden preload of the Control tab while another tab is active.
            g_optHiddenUntil = now + 120;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        g_dialogActive = false;
        SmClose();
        if (g_uiMode != UI_CONTROL) {
            g_uiMode = UI_CONTROL;
            g_batchMode = true; g_dirty = false; g_candValid = false;
            g_candLabel[0] = 0; g_candValue[0] = 0; g_candKey[0] = 0;
            g_suppressUntil = now + (DWORD)g_cfg.batchSuppressMs;
            g_lastBatchEventTick = now;
            g_burstCount = 0; g_burstStart = now;
        }
        if (g_batchMode) {
            if (g_suppressUntil < now + (DWORD)g_cfg.batchSuppressMs) g_suppressUntil = now + (DWORD)g_cfg.batchSuppressMs;
            g_lastBatchEventTick = now;
        }
        if (IsControlRowKey(keyCopy)) {
            lstrcpynW(g_curLabel, clean, 512);
            lstrcpynW(g_curLabelKey, keyCopy, 128);
            g_curValue[0] = 0; g_curHasValue = false;
            const wchar_t* d = DescGet(keyCopy);
            if (d && d[0]) { lstrcpynW(g_curDesc, d, 1024); g_curHasDesc = true; }
            else { g_curDesc[0] = 0; g_curHasDesc = false; }
            if (KeyIs(keyCopy, L"$OPTION_CONTROLS_BUTTONCONFIG_PLAYER1")) g_pendingBcPlayer = 1;
            else if (KeyIs(keyCopy, L"$OPTION_CONTROLS_BUTTONCONFIG_PLAYER2")) g_pendingBcPlayer = 2;
            if (g_batchMode) {
                if (!g_candValid) {
                    g_candValid = true;
                    lstrcpynW(g_candLabel, clean, 512);
                    lstrcpynW(g_candKey, keyCopy, 128);
                    g_candValue[0] = 0;
                }
            } else {
                g_dirty = true; g_dirtyTick = now;
            }
        } else {
            if (g_batchMode) {
                if (g_candValid && IsControlDeviceKey(g_candKey)) lstrcpynW(g_candValue, clean, 256);
            }
            if (IsControlDeviceKey(g_curLabelKey)) {
                lstrcpynW(g_curValue, clean, 256); g_curHasValue = true;
                if (!g_batchMode) { g_dirty = true; g_dirtyTick = now; }
            }
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- Button Config action rows (textField) ---
    int actIdx = -1;
    if (isDescField) {
        if (KeyIs(keyCopy, L"$OPTION_DEFAULT") && g_uiMode == UI_BUTTONCFG) actIdx = 16;
        else actIdx = ActionKeyIndex(keyCopy);
    }
    if (actIdx >= 0) {
        g_dialogActive = false;
        SmClose();
        if (g_uiMode != UI_BUTTONCFG) {
            g_uiMode = UI_BUTTONCFG;
            g_bcPlayer = g_pendingBcPlayer;
            g_bcFocusIdx = 0;
            g_bcOpenPending = true; g_bcOpenTick = now;
            g_bcFrameFull = false; g_bcActionEvents = 0; g_bcEventStart = now;
            g_bcNavDirty = false; g_bcAssigning = false; g_bcAssignIdx = -1;
            for (int i = 0; i < 17; i++) { g_bcActionLabel[i][0] = 0; g_bcActionLabelValid[i] = false; }
            g_dirty = false; g_batchMode = false; g_candValid = false;
            g_burstCount = 0; g_burstStart = now;
        }
        if (now - g_bcEventStart > (DWORD)g_cfg.batchQuietMs) {
            g_bcEventStart = now; g_bcActionEvents = 0; g_bcFrameFull = false;
        }
        g_bcActionEvents++;
        lstrcpynW(g_bcActionLabel[actIdx], clean, 128);
        g_bcActionLabelValid[actIdx] = true;
        if (g_bcActionEvents >= 5) {
            g_bcFrameFull = true;
            g_bcNavDirty = false;
            if (g_bcActionLabelValid[g_bcFocusIdx]) lstrcpynW(g_bcFocusLabel, g_bcActionLabel[g_bcFocusIdx], 128);
        } else if (!g_bcFrameFull) {
            g_bcNavIdx = actIdx;
            lstrcpynW(g_bcNavLabel, clean, 128);
            g_bcNavDirty = true;
            g_bcNavTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- guide strings ---
    if (isDescField && KeyContains(keyCopy, L"GUIDE_")) {
        if (KeyContains(keyCopy, L"GUIDE_ANY_BTN_ALLOCATION")) {
            g_bcAssigning = true;
            g_bcAssignIdx = g_bcFocusIdx;
            g_bcNavDirty = false;
            g_bcOpenPending = false;
            wchar_t msg[512];
            lstrcpynW(msg, Tr(MSG_BC_PRESS_KEY), 512);
            lstrcatW(msg, g_bcFocusLabel[0] ? g_bcFocusLabel : Tr(MSG_BC_ACTION));
            LeaveCriticalSection(&g_speechCs);
            Speak(msg, true, true);
            return;
        }
        if (g_bcAssigning) { g_bcAssigning = false; g_bcAssignIdx = -1; }
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    // --- Options standalone action rows: Apply / Restore defaults ---
    if (isDescField && (KeyIs(keyCopy, L"$OPTION_DEFAULT") || KeyIs(keyCopy, L"$OPTION_APPLY"))) {
        if (now < g_optHiddenUntil) {
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        g_dialogActive = false;
        SmClose();
        lstrcpynW(g_curLabel, clean, 512);
        lstrcpynW(g_curLabelKey, keyCopy, 128);
        g_curValue[0] = 0; g_curHasValue = false;
        g_curDesc[0] = 0; g_curHasDesc = false;
        g_lastLabelKind = 1;
        g_lastLabelTick = now;
        if (!g_batchMode) {
            g_dirty = true;
            g_dirtyTick = now;
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // --- screen/mode cleanup ---
    SmClose();
    if (isLabel && !KeyStarts(keyCopy, L"$OPTION_CONTROLS_")) {
        g_uiMode = UI_NONE;
        g_bcAssigning = false;
        if (KeyStarts(keyCopy, L"$MAINMENU_")) {
            g_bcOverlayValid = false;
            g_pendingBcPlayer = 1;
            g_smAvailable = false;
        }
    }
    if (!isLabel && !isValue && !isDescField && !isDescText && !isInfoText) {
        LeaveCriticalSection(&g_speechCs);
        return;
    }

    // A new event after the batch quiet gap is a user-driven focus change,
    // not part of a screen-load retranslation batch: drop the stale candidate.
    if (g_batchMode && (now - g_lastBatchEventTick) > (DWORD)g_cfg.batchQuietMs) {
        g_batchMode = false;
        g_candValid = false;
        g_dirty = false;
        if (isLabel) { g_burstStart = now; g_burstCount = 0; }
    }
    if (isLabel) {
        if (now - g_burstStart > (DWORD)g_cfg.burstWindowMs) {
            g_burstStart = now;
            g_burstCount = 0;
            g_candValid = false;
        }
        g_burstCount++;
        lstrcpynW(g_curLabel, clean, 512);
        lstrcpynW(g_curLabelKey, keyCopy, 128);
        g_curValue[0] = 0; g_curHasValue = false;
        g_curDesc[0] = 0; g_curHasDesc = false;
        g_lastLabelKind = isTitleText ? 2 : 1;
        g_lastLabelTick = now;
        if (isTitleText) {
            lstrcpynW(g_pendingTitleKey, keyCopy, 128);
            g_pendingTitleTick = now;
        }
        if (g_burstCount >= 3) {
            g_batchMode = true;
            g_lastBatchEventTick = now;
            g_dirty = false;
        }
        if (g_batchMode) {
            if (g_suppressUntil < now + (DWORD)g_cfg.batchSuppressMs) g_suppressUntil = now + (DWORD)g_cfg.batchSuppressMs;
            g_lastBatchEventTick = now;
        } else {
            g_dirty = true;
            g_dirtyTick = now;
        }
    } else if (isValue) {
        lstrcpynW(g_curValue, clean, 256);
        g_curHasValue = true;
        if (!g_candValid && g_pendingTitleKey[0] && (now - g_pendingTitleTick) < 600) {
            g_candValid = true;
            lstrcpynW(g_candLabel, g_curLabel, 512);
            lstrcpynW(g_candValue, clean, 256);
            lstrcpynW(g_candKey, g_pendingTitleKey, 128);
        }
        if (g_batchMode) {
            if (g_suppressUntil < now + (DWORD)g_cfg.batchSuppressMs) g_suppressUntil = now + (DWORD)g_cfg.batchSuppressMs;
            g_lastBatchEventTick = now;
        } else {
            const wchar_t* d = DescGet(g_curLabelKey);
            if (d) { lstrcpynW(g_curDesc, d, 1024); g_curHasDesc = true; }
            g_dirty = true;
            g_dirtyTick = now;
        }
    } else if (isDescField) {
        // Character names (Member Select etc.) come as plain keys FULLNAME_xxx / NAME_xxx
        bool isNameKey = false;
        if (keyCopy[0]) {
            const wchar_t* pref[2] = { L"FULLNAME_", L"NAME_" };
            for (int pi = 0; pi < 2 && !isNameKey; pi++) {
                const wchar_t* a = keyCopy; const wchar_t* b = pref[pi];
                while (*a && *b && *a == *b) { a++; b++; }
                if (*b == 0) isNameKey = true;
            }
        }
        if (isNameKey) {
            // Selecting a member (especially the last/third one) re-emits the same FULLNAME_*
            // after color confirmation. Do not announce the same focused character twice.
            bool sameName = (lstrcmpW(g_curLabelKey, keyCopy) == 0 && lstrcmpW(g_curLabel, clean) == 0);
            if (!sameName) {
                lstrcpynW(g_curLabel, clean, 512);
                lstrcpynW(g_curLabelKey, keyCopy, 128);
                g_curValue[0] = 0; g_curHasValue = false;
                g_curDesc[0] = 0; g_curHasDesc = false;
                g_lastLabelKind = 1;
                g_lastLabelTick = now;
                if (g_batchMode) {
                    if (g_suppressUntil < now + (DWORD)g_cfg.batchSuppressMs) g_suppressUntil = now + (DWORD)g_cfg.batchSuppressMs;
                    g_lastBatchEventTick = now;
                } else {
                    g_dirty = true;
                    g_dirtyTick = now;
                }
            }
        } else if (g_lastLabelKind == 1 && (now - g_lastLabelTick) < 800) {
            lstrcpynW(g_curDesc, clean, 1024);
            g_curHasDesc = true;
            if (!g_batchMode) { g_dirty = true; g_dirtyTick = now; }
        }
    } else if (isInfoText) {
        lstrcpynW(g_curDesc, clean, 1024);
        g_curHasDesc = true;
        if (!g_batchMode) { g_dirty = true; g_dirtyTick = now; }
    } else if (isDescText) {
        // row description map from title_text -> text
        if (g_lastLabelKind == 2 && (now - g_lastLabelTick) < 60 && g_pendingTitleKey[0]) {
            if (g_curLabelKey[0] && lstrcmpW(g_curLabelKey, g_pendingTitleKey) == 0) {
                lstrcpynW(g_curDesc, clean, 1024);
                g_curHasDesc = true;
            }
            DescPut(g_pendingTitleKey, clean);
        }
        // "$...MESSAGE..." -> map base key (strip MESSAGE up to '|')
        if (keyCopy[0] == L'$') {
            wchar_t base[128];
            lstrcpynW(base, keyCopy, 128);
            wchar_t* bar = base;
            while (*bar && *bar != L'|') bar++;
            *bar = 0;
            int L = lstrlenW(base);
            if (L > 7 && lstrcmpW(base + L - 7, L"MESSAGE") == 0) {
                base[L - 7] = 0;
                DescPut(base, clean);
                if (g_curLabelKey[0] && lstrcmpW(g_curLabelKey, base) == 0) {
                    lstrcpynW(g_curDesc, clean, 1024);
                    g_curHasDesc = true;
                }
            }
        }
        if (g_lastLabelKind == 1 && (now - g_lastLabelTick) < 800) {
            lstrcpynW(g_curDesc, clean, 1024);
            g_curHasDesc = true;
            if (!g_batchMode) { g_dirty = true; g_dirtyTick = now; }
        }
        if (g_batchMode) {
            if (g_suppressUntil < now + (DWORD)g_cfg.batchSuppressMs) g_suppressUntil = now + (DWORD)g_cfg.batchSuppressMs;
            g_lastBatchEventTick = now;
        }
    }
    LeaveCriticalSection(&g_speechCs);
}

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

static void OnPhysicalKeyDown(int vk) {
    if (vk <= 0) return;
    if (g_cmdOpen) { CmdOnPhysicalKey(vk); return; }
    if (g_ctrlSelActive && (vk == 0x25 || vk == 0x27)) {
        EnterCriticalSection(&g_speechCs);
        if (g_ctrlSelActive) {
            int np = g_ctrlPos + (vk == 0x27 ? 1 : -1);
            if (np < 0) np = 0;
            if (np > 2) np = 2;
            if (np != g_ctrlPos) {
                g_ctrlPos = np;
                g_ctrlPending = true;
                g_ctrlTick = GetTickCount();
            }
        }
        LeaveCriticalSection(&g_speechCs);
        return;
    }
    if (vk == 0x0D) { // Enter on pause menu "Lista de comandos" opens the command list
        bool openCmd = false;
        EnterCriticalSection(&g_speechCs);
        if (g_smOpen && KeyIs(g_smFocusKey, L"$PAUSE_COMMANDLIST")) {
            CmdOpenStartLocked();
            openCmd = true;
        }
        LeaveCriticalSection(&g_speechCs);
        if (openCmd) return;
    }
    if (vk == 0x1B) { // Esc may close the ScreenMenu; defer so an open/re-init right after is not lost
        bool wasOpen = false;
        EnterCriticalSection(&g_speechCs);
        if (g_smOpen) { g_smClosePending = true; g_smCloseTick = GetTickCount(); wasOpen = true; }
        LeaveCriticalSection(&g_speechCs);
        if (wasOpen) return;
    }
    bool assigned = false, cleared = false;
    wchar_t label[128] = { 0 };
    EnterCriticalSection(&g_speechCs);
    if (g_uiMode == UI_BUTTONCFG && g_bcAssigning) {
        int idx = g_bcAssignIdx;
        if (idx < 0) idx = g_bcFocusIdx;
        if (idx >= 0 && idx < 16) {
            if (!g_bcOverlayValid) { for (int i = 0; i < 16; i++) g_bcOverlay[i] = 0x7fffffff; g_bcOverlayValid = true; }
            g_bcOverlay[idx] = vk;
            assigned = true;
            lstrcpynW(label, g_bcActionLabel[idx], 128);
        }
        g_bcAssigning = false; g_bcAssignIdx = -1;
        g_bcNavDirty = false;
    } else if (g_uiMode == UI_BUTTONCFG && g_bcOverlayValid == false && vk == VK_DELETE) {
        // (delete is handled the same whether or not an overlay exists)
    }
    if (!assigned && g_uiMode == UI_BUTTONCFG && vk == VK_DELETE && !g_bcAssigning) {
        int idx = g_bcFocusIdx;
        if (idx >= 0 && idx < 16) {
            if (!g_bcOverlayValid) { for (int i = 0; i < 16; i++) g_bcOverlay[i] = 0x7fffffff; g_bcOverlayValid = true; }
            g_bcOverlay[idx] = -1;
            cleared = true;
            lstrcpynW(label, g_bcActionLabel[idx], 128);
        }
    }
    LeaveCriticalSection(&g_speechCs);
    if (assigned) {
        wchar_t kn[64], msg[400];
        VkName(vk, kn, 64);
        msg[0] = 0;
        lstrcpynW(msg, kn, 400);
        lstrcatW(msg, Tr(MSG_BC_ASSIGNED));
        lstrcatW(msg, label);
        Speak(msg, true, true);
        Log("BC assign vk=0x%x -> %ls", vk, label);
    } else if (cleared) {
        wchar_t msg[400];
        msg[0] = 0;
        lstrcpynW(msg, Tr(MSG_BC_CLEAR), 400);
        lstrcatW(msg, label);
        Speak(msg, true, true);
        Log("BC clear -> %ls", label);
    }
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

// ===========================================================================
// Phase 2: hook logger
// ===========================================================================
// RVAs (kofxiv.exe v1.26)
#define RVA_TRANSLATOR_VTABLE  0x9296e8
#define RVA_EXI_VTABLE         0x929768
#define RVA_FSC_VTABLE         0x929718
#define RVA_TRANSLATE_IMPL     0x2747a0   // TranslatorImpl::Translate (vtable slot 2)
#define RVA_EXI_CALLBACK       0x278650   // Exi::Callback (vtable slot 1)
#define RVA_FSC_CALLBACK       0x278740   // Fsc::callback (vtable slot 1)
#define RVA_INVOKE_THUNK       0x2e46b0   // movie-wrapper Invoke thunk
#define RVA_ISAVAIL_THUNK      0x2e4760   // movie-wrapper IsAvailable thunk
#define RVA_SETRET_THUNK       0x2ea030   // movie-wrapper SetExternalInterfaceRetVal thunk
#define RVA_SCREEN_LOAD        0x157d70   // UIManager::LoadScreen(this, screenId, param)
#define RVA_SCREEN_TABLE       0x89e3b0   // const char* kScreenFiles[42]
#define SCREEN_TABLE_COUNT     42

// ---- Version / signature verification (kofxiv.exe v1.26 pinned by SHA-256) --
static const unsigned char kExpectedExeSha256[32] = {
    0x52,0x84,0x65,0xaa,0x54,0xcf,0xa4,0xa5,0x80,0xd2,0xce,0x8f,0xbb,0xb1,0xda,0x1c,
    0x8d,0x47,0xfe,0x6f,0xce,0x01,0xed,0xac,0x89,0x38,0xcf,0x28,0x2a,0xae,0xfc,0xf1
};
static const char kExpectedExeHex[] = "528465aa54cfa4a580d2ce8fbbb1da1c8d47fe6fce01edac8938cf282aaefcf1";
static bool g_versionOk = false;
static bool g_hooksAllowed = false;
static bool g_hookSigWarned = false;

// Function prologues / thunk bodies / vtable slots for kofxiv.exe v1.26
static const uint8_t kSigTranslate[] = {
    0x40,0x55,0x41,0x54,0x41,0x57,0x48,0x8d,0xac,0x24,0xa0,0xc8,0xff,0xff,0xb8,0x60,0x38,0x00,0x00 };
static const uint8_t kSigExiCb[] = {
    0x40,0x55,0x56,0x57,0x48,0x83,0xec,0x70,0x48,0xc7,0x44,0x24,0x30,0xfe,0xff,0xff,0xff };
static const uint8_t kSigFscCb[] = {
    0x40,0x55,0x53,0x56,0x57,0x41,0x56,0x48,0x8d,0x6c,0x24,0xc9,0x48,0x81,0xec,0xa0,0x00,0x00,0x00 };
static const uint8_t kSigInvokeThunk[] = {
    0x48,0x8b,0x49,0x18,0x4c,0x8b,0x11,0x49,0xff,0xa2,0xc8,0x01,0x00,0x00 };
static const uint8_t kSigAvailThunk[] = {
    0x48,0x8b,0x49,0x18,0x48,0x8b,0x01,0x48,0xff,0xa0,0xb8,0x01,0x00,0x00 };
static const uint8_t kSigSetRetThunk[] = {
    0x48,0x8b,0x49,0x18,0x48,0x8b,0x01,0x48,0xff,0xa0,0x48,0x01,0x00,0x00 };
static const uint8_t kSigScreenLoad[] = {
    0x40,0x55,0x56,0x57,0x48,0x81,0xec,0x90,0x00,0x00,0x00,
    0x48,0xc7,0x44,0x24,0x50,0xfe,0xff,0xff,0xff };
static const uintptr_t kTrVtSlots[5]  = { 0x274730, 0xbbaa0, 0x2747a0, 0x2759c0, 0x275a00 };
static const uintptr_t kExiVtSlots[2] = { 0x278840, 0x278650 };
static const uintptr_t kFscVtSlots[2] = { 0x2788e0, 0x278740 };

static bool FileSha256(const wchar_t* path, unsigned char out[32]) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return false;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) >= 0) {
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            static unsigned char buf[65536];
            DWORD got = 0;
            bool readOk = true;
            while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got > 0) {
                if (BCryptHashData(hash, buf, got, 0) < 0) { readOk = false; break; }
            }
            CloseHandle(f);
            if (readOk && BCryptFinishHash(hash, out, 32, 0) >= 0) ok = true;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

static void Hex32(const unsigned char* d, char* out) {
    static const char* H = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[i * 2] = H[d[i] >> 4]; out[i * 2 + 1] = H[d[i] & 15]; }
    out[64] = 0;
}

static bool CheckSigAt(uintptr_t va, const uint8_t* sig, size_t len) {
    uint8_t tmp[32];
    if (len > sizeof(tmp)) len = sizeof(tmp);
    if (!SafeMem((const void*)va, tmp, len)) return false;
    return memcmp(tmp, sig, len) == 0;
}

static bool CheckVtable(uintptr_t rva, const uintptr_t* slots, int n) {
    for (int i = 0; i < n; i++) {
        uintptr_t got = 0;
        if (!SafeMem((const void*)(g_base + rva + (uintptr_t)i * 8), &got, 8)) return false;
        if (got != g_base + slots[i]) return false;
    }
    return true;
}

static void VerifyGameVersion() {
    wchar_t exePath[MAX_PATH] = { 0 };
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    unsigned char hash[32];
    char hex[65];
    hex[0] = 0;
    bool hashed = FileSha256(exePath, hash);
    if (hashed) {
        Hex32(hash, hex);
        g_versionOk = (memcmp(hash, kExpectedExeSha256, 32) == 0);
    } else {
        lstrcpynA(hex, "(hash error)", 65);
        g_versionOk = false;
    }
    Log("exe sha256=%s expected=%s match=%d", hex, kExpectedExeHex, g_versionOk ? 1 : 0);
    if (!g_versionOk && !g_cfg.forceHooks) {
        Log("UNSUPPORTED kofxiv.exe: build targets v1.26. Hooks disabled ([Debug] ForceHooks=1 overrides).");
        g_hooksAllowed = false;
    } else {
        if (!g_versionOk) Log("WARNING: ForceHooks=1 on unverified exe; per-hook signature checks still apply");
        g_hooksAllowed = true;
    }
}

// ---- TranslatorImpl::Translate hook ---------------------------------------
typedef void (*TranslateFn)(void* self, void* info);
static TranslateFn g_translateOrig = nullptr;

static void HookTranslate(void* self, void* info) {
    const wchar_t* key = nullptr;
    const char* inst = nullptr;
    if (info) {
        if (!SafeMem(info, &key, sizeof(key))) key = nullptr;
        if (!SafeMem((const char*)info + 0x10, &inst, sizeof(inst))) inst = nullptr;
    }
    wchar_t wk[1024];
    char k8[3072];
    char n8[192];
    if (!SafeReadWStr(key, wk, 1024)) wk[0] = 0;
    WideToUtf8(wk, k8, sizeof(k8));
    Sanitize(k8);
    if (!SafeReadStr(inst, n8, sizeof(n8))) n8[0] = 0;

    if (g_translateOrig) g_translateOrig(self, info);

    // Read the translated result (WStringBuffer: +0 pText (wchar_t*), +8 length)
    uint8_t flags = 0;
    void* resBuf = nullptr;
    if (info && SafeMem((const char*)info + 0x18, &flags, 1) &&
        SafeMem((const char*)info + 0x08, &resBuf, sizeof(resBuf)) && resBuf) {
        const wchar_t* wdata = nullptr;
        if (SafeMem(resBuf, &wdata, sizeof(wdata)) && wdata) {
            wchar_t wr[1024];
            char r8[3072];
            if (SafeReadWStr(wdata, wr, 1024)) {
                WideToUtf8(wr, r8, sizeof(r8));
                Sanitize(r8);
                // Real localised translation: flag Translated set and result differs from key
                // (works both for "$KEY" static fields and plain dynamic keys like NAME_KYO)
                bool real = (flags & 1) && wk[0] && r8[0] && lstrcmpW(wk, wr) != 0;
                if (real) Log("TR inst=\"%s\" key=\"%s\" -> \"%s\"", n8, k8, r8);
                if (real) FeedReader(n8, wk, wr);
            }
        }
    }
}

// ---- Exi::Callback hook (AS -> C++ ExternalInterface) ----------------------
// Scaleform 4: Callback(Movie* pmovieView, const char* methodName, const Value* args, unsigned argCount)
typedef void (*ExiFn)(void* self, void* movie, const char* name, const void* args, unsigned nargs);
static ExiFn g_exiOrig = nullptr;

// Read a GFx Value string argument (type 6 = UTF-8 char*) as wide text
static bool ReadGfxStrArg(const void* args, int idx, wchar_t* out, int cap) {
    if (!out || cap <= 0) return false;
    out[0] = 0;
    if (!args) return false;
    const uint8_t* p = (const uint8_t*)args + (size_t)idx * 0x30;
    uint32_t type = 0;
    if (!SafeMem(p + 0x18, &type, 4)) return false;
    if ((type & 0x1F) != 6) return false;
    const void* sp = nullptr;
    if (type & 0x40) { void* h = nullptr; if (!SafeMem(p + 0x20, &h, 8) || !h) return false; if (!SafeMem(h, &sp, 8)) return false; }
    else { if (!SafeMem(p + 0x20, &sp, 8)) return false; }
    char tmp[2048];
    if (!sp || !SafeReadStr((const char*)sp, tmp, sizeof(tmp))) return false;
    // HTML cleanup happens on wide text later; convert UTF-8 -> wide
    int n = MultiByteToWideChar(CP_UTF8, 0, tmp, -1, out, cap);
    if (n <= 0) { out[0] = 0; return false; }
    out[cap - 1] = 0;
    return true;
}

static bool ReadGfxIntArg(const void* args, int idx, int* out) {
    if (!args || !out) return false;
    const uint8_t* p = (const uint8_t*)args + (size_t)idx * 0x30;
    uint32_t type = 0;
    if (!SafeMem(p + 0x18, &type, 4)) return false;
    uint32_t t = type & 0x1F;
    if (t == 3) {
        int32_t v = 0;
        if (!SafeMem(p + 0x20, &v, 4)) return false;
        *out = (int)v;
        return true;
    }
    if (t == 4) {
        uint32_t v = 0;
        if (!SafeMem(p + 0x20, &v, 4)) return false;
        *out = (int)v;
        return true;
    }
    return false;
}

static bool ReadGfxStrValue(const void* val, char* out, int cap) {
    if (!out || cap <= 0) return false;
    out[0] = 0;
    if (!val) return false;
    const uint8_t* p = (const uint8_t*)val;
    uint32_t type = 0;
    if (!SafeMem(p + 0x18, &type, 4)) return false;
    if ((type & 0x1F) != 6) return false;
    const void* sp = nullptr;
    if (type & 0x40) { void* h = nullptr; if (!SafeMem(p + 0x20, &h, 8) || !h) return false; if (!SafeMem(h, &sp, 8)) return false; }
    else { if (!SafeMem(p + 0x20, &sp, 8)) return false; }
    return sp && SafeReadStr((const char*)sp, out, cap);
}

// Throttle repeated identical INVOKE log lines (polling calls such as _root.IsHasNotification)
static char  g_lastInvLog[128] = { 0 };
static DWORD g_lastInvLogTick = 0;

// GFx::Value layout in this build: stride 0x30, Type at +0x18, value union at +0x20
static void LogGfxValue(const char* tag, unsigned idx, const uint8_t* p) {
    uint32_t type = 0;
    if (!SafeMem(p + 0x18, &type, 4)) return;
    uint32_t t = type & 0x1F;
    const uint8_t* v = p + 0x20;
    uintptr_t raw = 0;
    SafeMem(v, &raw, 8);
    char hx[20];
    if (t == 6 || t == 7) {
        const void* s = nullptr;
        if (type & 0x40) {
            void* h = nullptr;
            if (SafeMem(v, &h, 8) && h) { if (!SafeMem(h, &s, 8)) s = nullptr; }
        } else {
            SafeMem(v, &s, 8);
        }
        if (t == 6 && s) {
            char sb[256];
            if (SafeReadStr((const char*)s, sb, sizeof(sb))) Log("%s[%u] type=%u str=\"%s\"", tag, idx, t, sb);
            else Log("%s[%u] type=%u str=? raw=0x%s", tag, idx, t, Hex64(hx, raw));
        } else if (t == 7 && s) {
            wchar_t sw[256]; char sb[768];
            if (SafeReadWStr((const wchar_t*)s, sw, 256)) {
                WideToUtf8(sw, sb, sizeof(sb));
                Log("%s[%u] type=%u wstr=\"%s\"", tag, idx, t, sb);
            } else Log("%s[%u] type=%u wstr=? raw=0x%s", tag, idx, t, Hex64(hx, raw));
        } else {
            Log("%s[%u] type=%u str=? raw=0x%s", tag, idx, t, Hex64(hx, raw));
        }
        return;
    }
    if (t == 5) {
        double d = 0;
        if (SafeMem(v, &d, 8)) { Log("%s[%u] type=%u number raw=0x%s", tag, idx, t, Hex64(hx, raw)); return; }
    }
    if (t == 3) { int32_t x = 0; if (SafeMem(v, &x, 4)) { Log("%s[%u] type=%u int=%d", tag, idx, t, x); return; } }
    if (t == 4) { uint32_t x = 0; if (SafeMem(v, &x, 4)) { Log("%s[%u] type=%u uint=%u", tag, idx, t, x); return; } }
    if (t == 2) { uint8_t bb = 0; if (SafeMem(v, &bb, 1)) { Log("%s[%u] type=%u bool=%u", tag, idx, t, bb & 1); return; } }
    Log("%s[%u] type=%u raw=0x%s", tag, idx, t, Hex64(hx, raw));
}

static char g_lastExiName[160] = { 0 };

// ---- Key bindings reader (diagnostic) --------------------------------------
static DWORD g_lastBindDump = 0;

static void DumpBindings(const char* tag) {
    DWORD now = GetTickCount();
    if (now - g_lastBindDump < 1200) return;
    g_lastBindDump = now;
    uintptr_t base = 0;
    if (!SafeMem((const void*)(g_base + 0xa97480), &base, 8) || !base) {
        Log("BIND %s: global pointer null", tag);
        return;
    }
    Log("BIND %s: global=0x%08x%08x", tag, (unsigned)(base >> 32), (unsigned)base);
    typedef int (*ConvFn)(const void*, int*);
    ConvFn conv = (ConvFn)(g_base + 0xda310);
    for (int idx = 1; idx <= 2; idx++) {
        uint8_t src[0x400];
        if (!SafeMem((const void*)(base + 0x218810 + (uintptr_t)idx * 0x420), src, 0x400)) {
            Log("BIND %s idx%d: unreadable", tag, idx);
            continue;
        }
        int dst[64];
        for (int i = 0; i < 64; i++) dst[i] = -1;
        int n = conv(src, dst);
        Log("BIND %s idx%d: n=%d", tag, idx, n);
        for (int i = 0; i < 16; i++)
            Log("BIND %s idx%d slot[%d]=0x%x (%d)", tag, idx, i, (unsigned)dst[i], dst[i]);
        Log("BIND %s idx%d slot[44]=0x%x (%d)", tag, idx, (unsigned)dst[44], dst[44]);
    }
}

static void HookExi(void* self, void* movie, const char* name, const void* args, unsigned nargs) {
    char n[192];
    if (!SafeReadStr(name, n, sizeof(n))) n[0] = 0;
    lstrcpynA(g_lastExiName, n, 160);
    if (lstrcmpA(n, "GetGameParam") == 0 && args && nargs >= 1) {
        int id = -1;
        if (ReadGfxIntArg(args, 0, &id)) g_lastGameParamId = id;
    } else {
        g_lastGameParamId = -1;
    }
    {
        static char lastExiLog[128] = { 0 };
        static DWORD lastExiLogTick = 0;
        DWORD nowExi = GetTickCount();
        bool logExi = !(lstrcmpA(n, lastExiLog) == 0 && (nowExi - lastExiLogTick) < 1500);
        if (logExi) {
            lstrcpynA(lastExiLog, n, 128);
            lastExiLogTick = nowExi;
            Log("EXI name=\"%s\" nargs=%u", n, nargs);
            if (args && nargs) {
                const uint8_t* a = (const uint8_t*)args;
                for (unsigned i = 0; i < nargs && i < 8; i++) LogGfxValue("   arg", i, a + (size_t)i * 0x30);
            }
        }
    }
    if (lstrcmpA(n, "BattleCaharaNo") == 0 && args) {
        uint32_t t = 0; int32_t v = 0;
        if (SafeMem(args, &t, 4) && (t & 0x1F) == 3 && SafeMem((const uint8_t*)args + 0x20, &v, 4))
            g_lastBattleCaharaArg = v;
    }
    if (lstrcmpA(n, "SetKeyDataPrint") == 0 && args) {
        uint32_t t = 0; int32_t v = 0; bool okv = false;
        if (SafeMem(args, &t, 4) && (t & 0x1F) == 3 && SafeMem((const uint8_t*)args + 0x20, &v, 4)) okv = true;
        if (okv) {
            EnterCriticalSection(&g_speechCs);
            if (g_smOpen) {
                g_smIgnoreBlockUntil = GetTickCount() + 250;
                g_smEvtCount = 0; g_smEvtDirty = false;
                lstrcpynW(g_smFocusValue, v ? Tr(MSG_STATE_ON) : Tr(MSG_STATE_OFF), 96);
                lstrcpynW(g_msgPending, Tr(MSG_KEYDATA_PREFIX), 1600);
                lstrcatW(g_msgPending, g_smFocusValue);
                g_msgPendingValid = true; g_msgPendingTick = GetTickCount();
            }
            LeaveCriticalSection(&g_speechCs);
        }
    }
    if (lstrcmpA(n, "GetSerializedBindings") == 0) DumpBindings("GSB");
    if (lstrcmpA(n, "SetControllerSetting") == 0 && args && nargs >= 2) {
        int p1 = 0, p2 = 0;
        ReadGfxIntArg(args, 0, &p1);
        ReadGfxIntArg(args, 1, &p2);
        EnterCriticalSection(&g_speechCs);
        if (p1 && !p2) g_ctrlPos = 0;
        else if (!p1 && p2) g_ctrlPos = 2;
        else if (!p1 && !p2) g_ctrlPos = 1;
        g_ctrlSelActive = false;
        g_ctrlPending = false;
        LeaveCriticalSection(&g_speechCs);
    }
    if (lstrcmpA(n, "SetResultTransitionMenu") == 0) {
        EnterCriticalSection(&g_speechCs);
        ResMenuReset();
        LeaveCriticalSection(&g_speechCs);
    }
    if (lstrcmpA(n, "SetMyBustupCharacterNo") == 0 && g_curScreenId == 11) {
        // Entering the customization screen for a character. For the 2nd/3rd member the game
        // does not re-translate the static color/clothing labels, so restart the announcement
        // from the remembered titles/current values.
        EnterCriticalSection(&g_speechCs);
        g_customActive = true;
        g_customPending = true;
        g_customAnnounced = false;
        g_customTick = GetTickCount();
        LeaveCriticalSection(&g_speechCs);
    }
    if (lstrcmpA(n, "SetTeamOrder") == 0 && args && nargs >= 4 && g_curScreenId == 12) {
        int vals[4] = { -1, -1, -1, -1 };
        for (int i = 0; i < 4; i++) if (!ReadGfxIntArg(args, i, &vals[i])) vals[i] = -1;
        if (vals[0] == 0) { // Team 0 = player's team; team 1 is decided by the CPU.
            wchar_t confirm[512] = { 0 };
            EnterCriticalSection(&g_speechCs);
            int half = g_orderNameCount;
            if (g_orderNameCount >= 2 && (g_orderNameCount % 2) == 0) half = g_orderNameCount / 2;
            for (int slot = 0; slot < 3; slot++) {
                int idx = vals[slot + 1];
                if (idx < 0 || idx == g_orderChosen[slot]) continue;
                g_orderChosen[slot] = idx;
                if (idx < half && idx < g_orderNameCount) {
                    const wchar_t* label = (slot == 0) ? Tr(MSG_ORDER_FIRST)
                                         : (slot == 1) ? Tr(MSG_ORDER_SECOND) : Tr(MSG_ORDER_THIRD);
                    lstrcpynW(confirm, label, 512);
                    lstrcatW(confirm, g_orderNames[idx]);
                }
            }
            LeaveCriticalSection(&g_speechCs);
            if (confirm[0]) Speak(confirm, true, true);
        }
    }
    if (lstrcmpA(n, "PlaySoundSEByName") == 0 && args) {
        const uint8_t* p = (const uint8_t*)args;
        uint32_t type = 0; const void* s = nullptr; char snd[128] = { 0 };
        if (SafeMem(p + 0x18, &type, 4) && (type & 0x1F) == 6) {
            if (type & 0x40) { void* h = nullptr; if (SafeMem(p + 0x20, &h, 8) && h) SafeMem(h, &s, 8); }
            else SafeMem(p + 0x20, &s, 8);
            if (s) SafeReadStr((const char*)s, snd, sizeof(snd));
        }
        if (snd[0]) {
            if (strstr(snd, "\xE3\x82\xB3\xE3\x83\xB3\xE3\x83\x86\xE3\x82\xA3\xE3\x83\x8B\xE3\x83\xA5\xE3\x83\xBC\xE3\x82\xAB\xE3\x82\xA6\xE3\x83\xB3\xE3\x83\x88\xE9\x9F\xB3")) {
                EnterCriticalSection(&g_speechCs);
                if (g_continueActive) {
                    if (g_continueRemaining > 1) g_continueRemaining--;
                    // Countdown numbers are not spoken; only the prompt and timeout are.
                }
                LeaveCriticalSection(&g_speechCs);
            } else if (strstr(snd, "GAMEOVER")) {
                EnterCriticalSection(&g_speechCs);
                if (g_continueActive) {
                    g_continueActive = false;
                    g_continuePromptPending = false;
                    g_continueSay = -2; // timeout
                    g_continueSayTick = GetTickCount();
                }
                LeaveCriticalSection(&g_speechCs);
            }
            const char* alertNo = "\xE3\x82\xA2\xE3\x83\xA9\xE3\x83\xBC\xE3\x83\x88" "No";
            const char* alertCancel = "\xE3\x82\xA2\xE3\x83\xA9\xE3\x83\xBC\xE3\x83\x88" "Cancel";
            if (strstr(snd, alertNo) || strstr(snd, alertCancel)) {
                EnterCriticalSection(&g_speechCs);
                if (g_dialogActive) g_bcOverlayValid = false;
                LeaveCriticalSection(&g_speechCs);
            }
        }
    }
    if (g_exiOrig) g_exiOrig(self, movie, name, args, nargs);
}

// SetExternalInterfaceRetVal thunk: capture the Value returned to ActionScript
typedef void (*SetRetFn)(void* self, const void* val);
static SetRetFn g_setRetOrig = nullptr;
static void HookSetRet(void* self, const void* val) {
    if (val) {
        char h[6][20];
        for (int i = 0; i < 6; i++) { uintptr_t q = 0; if (SafeMem((const uint8_t*)val + i * 8, &q, 8)) Hex64(h[i], q); else h[i][0] = 0; }
        Log("RET (%s) q0=0x%s q1=0x%s q2=0x%s q3=0x%s q4=0x%s q5=0x%s", g_lastExiName,
            h[0], h[1], h[2], h[3], h[4], h[5]);
        LogGfxValue("RET", 0, (const uint8_t*)val);
        if (lstrcmpA(g_lastExiName, "GetGameParam") == 0) {
            char ls[64];
            if (ReadGfxStrValue(val, ls, sizeof(ls))) {
                if (g_lastGameParamId == 0x19 && ls[0]) {
                    EnterCriticalSection(&g_speechCs);
                    int wn = MultiByteToWideChar(CP_UTF8, 0, ls, -1, g_resultRank, 32);
                    if (wn <= 0) g_resultRank[0] = 0;
                    g_resultRank[31] = 0;
                    LeaveCriticalSection(&g_speechCs);
                }
                if (ls[0] && ls[1] && ls[2] == '_' && ls[3] && ls[4] && !ls[5]) {
                    lstrcpynA(g_gameLang, ls, 16);
                    UpdateLangFromGameLang();
                }
            }
        }
        if (lstrcmpA(g_lastExiName, "BattleCaharaNo") == 0) {
            uint32_t t = 0; int32_t v = 0;
            if (SafeMem((const uint8_t*)val + 0x18, &t, 4) && (t & 0x1F) == 3 &&
                SafeMem((const uint8_t*)val + 0x20, &v, 4)) {
                int idx = g_lastBattleCaharaArg;
                if (idx == 0 || idx == 1) g_battleCaharaNo[idx] = v;
                else g_battleCaharaNo[0] = v;
            }
        }
    }
    if (g_setRetOrig) g_setRetOrig(self, val);
}

// ---- Fsc callback hook (fscommand) ------------------------------------------
// Scaleform 4: Callback(Movie* pmovie, const char* pcommand, const char* parg)
typedef void (*FscFn)(void* self, void* movie, const char* command, const char* arg);
static FscFn g_fscOrig = nullptr;

static void HookFsc(void* self, void* movie, const char* command, const char* arg) {
    char s2[192], s3[192];
    if (!SafeReadStr(command, s2, sizeof(s2))) s2[0] = 0;
    if (!SafeReadStr(arg, s3, sizeof(s3))) s3[0] = 0;
    Log("FSC command=\"%s\" arg=\"%s\"", s2, s3);
    if (g_fscOrig) g_fscOrig(self, movie, command, arg);
}

// ---- Inline thunk hooks (Invoke / IsAvailable) ------------------------------
typedef void (*InvokeFn)(void* self, const char* name, void* result, const void* args, unsigned nargs);
static InvokeFn g_invokeOrig = nullptr;

static void HookInvoke(void* self, const char* name, void* result, const void* args, unsigned a5) {
    char n[192];
    if (!SafeReadStr(name, n, sizeof(n))) n[0] = 0;

    if (lstrcmpA(n, "_root.advancedKeyEvent") == 0) {
        uintptr_t raw = 0;
        if (args && a5 >= 4) {
            const uint8_t* a = (const uint8_t*)args + 3 * 0x30 + 0x20;
            if (!SafeMem(a, &raw, 8)) raw = 0;
        }
        char hx[20];
        Log("KEYEV arg3=0x%s", Hex64(hx, raw));
    } else {
        if (lstrcmpA(n, "_root.SetVictoryAnnounce") == 0) {
            int winnerField = 0, p1 = 0, p2 = 0;
            uintptr_t st = 0;
            if (SafeMem((const void*)(g_base + 0xa9b660), &st, sizeof(st)) && st)
                SafeMem((const void*)(st + 0x3c720), &winnerField, sizeof(winnerField));
            SafeMem((const void*)(g_base + 0xacb5b4), &p1, sizeof(p1));
            SafeMem((const void*)(g_base + 0xacb5b8), &p2, sizeof(p2));
            Log("VICTORY winnerField=%d p1=%d p2=%d", winnerField, p1, p2);
            wchar_t msg[128];
            if (winnerField == 1 || (winnerField != 2 && p1 == 1 && p2 != 1))
                lstrcpynW(msg, Tr(MSG_WINNER_P1), 128);
            else if (winnerField == 2 || (p2 == 1 && p1 != 1))
                lstrcpynW(msg, Tr(MSG_WINNER_P2), 128);
            else
                lstrcpynW(msg, Tr(MSG_DRAW), 128);
            Speak(msg, true, true);
        }
        if (lstrcmpA(n, "_root.SetContinueCount") == 0) {
            EnterCriticalSection(&g_speechCs);
            ContinueReset();
            g_continueActive = true;
            g_continuePromptPending = true;
            g_continueTick = GetTickCount();
            g_continueRemaining = 10;
            LeaveCriticalSection(&g_speechCs);
        }
        if (lstrcmpA(n, "_root.SetTransitionMenu") == 0) {
            EnterCriticalSection(&g_speechCs);
            ResMenuReset();
            g_resMenuActive = true;
            g_resEvtTick = GetTickCount();
            LeaveCriticalSection(&g_speechCs);
        }
        if (lstrcmpA(n, "_root.callScreenMenuInit") == 0) {
            EnterCriticalSection(&g_speechCs);
            g_smClosePending = false;
            g_smAvailable = true;
            if (!g_smOpen) {
                // Opening the menu does not always re-emit title/page/render (e.g. training pause
                // opened with Esc after the round started). If the movie was already rendered while
                // hidden, keep that state so opening can announce the focused row.
                bool keep = g_smPreloaded && (g_smTitle[0] || g_smPageText[0] || g_smFocusLabel[0]);
                g_smOpen = true;
                g_smEvtCount = 0; g_smEvtDirty = false;
                g_smAwaitOpen = false; g_smPageChange = false;
                g_smOpenAnnounce = false;
                if (!keep) {
                    g_smTitle[0] = 0; g_smPageText[0] = 0;
                    g_smFocusKey[0] = 0; g_smFocusLabel[0] = 0; g_smFocusValue[0] = 0;
                }
            } else {
                g_smPageChange = false;
            }
            LeaveCriticalSection(&g_speechCs);
        }
        DWORD now = GetTickCount();
        bool logIt = true;
        if (lstrcmpA(n, g_lastInvLog) == 0 && (now - g_lastInvLogTick) < 1200) {
            logIt = false;
        } else {
            lstrcpynA(g_lastInvLog, n, 128);
            g_lastInvLogTick = now;
        }
        if (logIt) {
            char h4[20];
            Log("INVOKE name=\"%s\" args=0x%s nargs=%u", n, Hex64(h4, (uintptr_t)args), a5);
            if (args && a5 > 0 && a5 < 16) {
                const uint8_t* a = (const uint8_t*)args;
                for (unsigned i = 0; i < a5 && i < 8; i++) LogGfxValue("   arg", i, a + (size_t)i * 0x30);
            }
        }
        // Speech for telop / mission command / system message texts (Ghidra-derived channels)
        if (args && a5 > 0) {
            wchar_t raw[1024];
            bool isTelop = (lstrcmpA(n, "_root.SetTelop") == 0 || lstrcmpA(n, "_root.UpdateTelopText") == 0);
            if (isTelop || lstrcmpA(n, "_root.SetSystemMessage") == 0) {
                wchar_t clean[1024];
                if (ReadGfxStrArg(args, 0, raw, 1024)) {
                    if (isTelop && raw[0] == L'$') {
                        // Translation key: wait for the telop_text TR with the localized text.
                    } else {
                        CleanText(raw, clean, 1024);
                        if (clean[0]) Speak(clean, true, true);
                    }
                }
                if (lstrcmpA(n, "_root.SetSystemMessage") == 0 && a5 >= 7) {
                    for (unsigned k = 5; k <= 7 && k < a5; k++) {
                        if (ReadGfxStrArg(args, (int)k, raw, 1024)) {
                            CleanText(raw, clean, 1024);
                            if (clean[0]) Speak(clean, true, true);
                        }
                    }
                }
            }
        }
    }
    if (g_invokeOrig) g_invokeOrig(self, name, result, args, a5);
    DWORD qnow = GetTickCount();
    if (self && g_hooksAllowed && (g_smOpen || lstrcmpA(n, "_root.callScreenMenuInit") == 0) &&
        (qnow - g_smLastVisQuery) >= 50) {
        g_smLastVisQuery = qnow;
        QueryScreenMenuOpen(self);
    }
}

typedef bool (*AvailFn)(void* self, const char* name);
static AvailFn g_availOrig = nullptr;
static char g_lastAvail[128] = { 0 };
static DWORD g_lastAvailTick = 0;

static bool QueryScreenMenuOpen(void* wrapper) {
    if (!wrapper || !g_invokeOrig) return false;
    if (!g_smVisAvailChecked) {
        g_smVisAvailChecked = true;
        g_smVisAvail = g_availOrig ? g_availOrig(wrapper, "_root.IsOpenScreenMenu") : false;
        Log("SMVIS avail=%d", g_smVisAvail ? 1 : 0);
    }
    if (!g_smVisAvail) return false;
    uint8_t res[0x30];
    memset(res, 0, sizeof(res));
    uint64_t ff = ~0ULL;
    memcpy(res, &ff, 8);
    memcpy(res + 8, &ff, 8);
    g_invokeOrig(wrapper, "_root.IsOpenScreenMenu", res, nullptr, 0);
    uint32_t type = 0;
    memcpy(&type, res + 0x18, 4);
    uint8_t b = 0;
    memcpy(&b, res + 0x20, 1);
    int t = (int)(type & 0x1F);
    bool open = (t == 2) && ((b & 1) != 0);
    int v = (t == 2) ? (int)(b & 1) : -1;
    if (v != g_smVisLastLogged) {
        g_smVisLastLogged = v;
        Log("SMVIS type=%u value=0x%x open=%d", type, b, open ? 1 : 0);
    }
    bool wasVisible = g_smVisible;
    g_smVisible = open;
    if (!wasVisible && open && g_smOpen && g_smPreloaded && !g_smEvtDirty) {
        // The menu movie was preloaded/rendered while hidden; it is now really on screen.
        g_smOpenAnnounce = true;
        g_smOpenAnnounceTick = GetTickCount();
    }
    return open;
}

static bool HookIsAvailable(void* self, const char* name) {
    char n[128];
    if (!SafeReadStr(name, n, sizeof(n))) n[0] = 0;
    DWORD now = GetTickCount();
    if (lstrcmpA(n, g_lastAvail) != 0 || now - g_lastAvailTick > 1500) {
        Log("ISA avail name=\"%s\"", n);
        lstrcpynA(g_lastAvail, n, 128);
        g_lastAvailTick = now;
    }
    return g_availOrig ? g_availOrig(self, name) : false;
}

// ---- Patching helpers -------------------------------------------------------
static void WriteAbsJmp(uint8_t* dst, void* target, int patchLen) {
    DWORD oldProt = 0;
    VirtualProtect(dst, patchLen, PAGE_EXECUTE_READWRITE, &oldProt);
    dst[0] = 0x48; dst[1] = 0xB8;
    uintptr_t t = (uintptr_t)target;
    memcpy(dst + 2, &t, 8);
    dst[10] = 0xFF; dst[11] = 0xE0;
    for (int i = 12; i < patchLen; i++) dst[i] = 0x90;
    VirtualProtect(dst, patchLen, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), dst, (SIZE_T)patchLen);
}

// Install a 14-byte (4+3+7) thunk hook. The stolen bytes end in a jmp, so the
// trampoline just replicates the original thunk verbatim.
static bool InstallThunkHook(uintptr_t rva, const uint8_t* sig, uint8_t* trampBuf, size_t trampSize, void* detour) {
    uint8_t* src = (uint8_t*)(g_base + rva);
    const int STOLEN = 14;
    if (!CheckSigAt(g_base + rva, sig, (size_t)STOLEN)) {
        Log("HOOK thunk 0x%08x: signature mismatch; skipped", (unsigned)rva);
        return false;
    }
    if (trampSize < (size_t)STOLEN + 16) return false;
    memcpy(trampBuf, src, STOLEN);
    memset(trampBuf + STOLEN, 0xCC, 4);
    WriteAbsJmp(src, detour, STOLEN);
    char h1[20], h2[20];
    Log("HOOK thunk 0x%08x -> detour 0x%s (tramp 0x%s)", (unsigned)rva, Hex64(h1, (uintptr_t)detour), Hex64(h2, (uintptr_t)trampBuf));
    return true;
}

// Generic function-entry hook: steals `stolen` bytes (must be whole instructions
// with no RIP-relative operands), replicates them in a trampoline and returns.
static bool InstallAbsHook(uintptr_t rva, const uint8_t* sig, size_t sigLen, int stolen,
                           uint8_t* trampBuf, size_t trampSize, void* detour) {
    uint8_t* src = (uint8_t*)(g_base + rva);
    if (stolen < 12) return false;
    if (!CheckSigAt(g_base + rva, sig, sigLen)) {
        Log("HOOK 0x%08x: signature mismatch; skipped", (unsigned)rva);
        return false;
    }
    if (trampSize < (size_t)stolen + 16) return false;
    memcpy(trampBuf, src, stolen);
    WriteAbsJmp(trampBuf + stolen, (void*)(g_base + rva + stolen), 12);
    WriteAbsJmp(src, detour, stolen);
    char h1[20], h2[20];
    Log("HOOK 0x%08x -> detour 0x%s (tramp 0x%s, %d bytes stolen)",
        (unsigned)rva, Hex64(h1, (uintptr_t)detour), Hex64(h2, (uintptr_t)trampBuf), stolen);
    return true;
}

// ---- Screen load hook (structured screen identity) ---------------------------
// kofxiv.exe v1.26: 0x157d70 takes (uiObj, screenId, param), maps screenId through
// the 42-entry table at 0x89e3b0 ("ui/00_StartUp.gfx", "ui/01_Menu.gfx", ...) and
// creates/loads the corresponding Scaleform movie. Hooking it gives the exact
// screen transition independent of translation bursts.
typedef void (*ScreenLoadFn)(void* self, int screenId, void* param);
static ScreenLoadFn g_screenLoadOrig = nullptr;
static char g_curScreenFile[64] = { 0 };
static DWORD g_lastScreenTick = 0;

static void ReadScreenFileName(int screenId, char* out, int cap) {
    out[0] = 0;
    if (screenId < 0 || screenId >= SCREEN_TABLE_COUNT) return;
    uintptr_t sp = 0;
    if (!SafeMem((const void*)(g_base + RVA_SCREEN_TABLE + (uintptr_t)screenId * 8), &sp, 8) || !sp) return;
    SafeReadStr((const char*)sp, out, cap);
    // Strip the leading "ui/" so logs/state carry just the movie name.
    if (out[0] == 'u' && out[1] == 'i' && out[2] == '/') {
        int i = 0;
        while (out[3 + i] && i < cap - 1) { out[i] = out[3 + i]; i++; }
        out[i] = 0;
    }
}

static void ResetGenericReaderState() {
    g_curLabel[0] = 0; g_curLabelKey[0] = 0;
    g_curValue[0] = 0; g_curDesc[0] = 0;
    g_curHasValue = false; g_curHasDesc = false;
    g_lastLabelKind = 0; g_lastLabelTick = 0;
    g_dirty = false; g_dirtyTick = 0;
    g_burstStart = 0; g_burstCount = 0;
    g_batchMode = false; g_suppressUntil = 0; g_lastBatchEventTick = 0;
    g_candValid = false; g_candLabel[0] = 0; g_candValue[0] = 0; g_candKey[0] = 0;
    g_pendingTitleKey[0] = 0; g_pendingTitleTick = 0;
}

// Overlay movies share the screen table but do not replace the current screen.
static bool ScreenIsOverlay(int id) {
    // 36 = 99_SystemMessage, 37 = 99_Notification, 39 = 99_bg_Flare, 40 = 99_common, 41 = test
    return id == 36 || id == 37 || id == 39 || id == 40 || id == 41;
}
static bool ScreenIsMainMenu(int id) { return id >= 2 && id <= 8; }

// Called from HookScreenLoad (with g_speechCs held) before the screen loads:
// drop any pending speech from the previous screen so it cannot leak into the
// new one, and clear per-screen modes.
static void OnScreenChanged(int screenId, DWORD now) {
    if (ScreenIsOverlay(screenId)) return;
    ResetGenericReaderState();
    SmClose();
    OrderReset();
    CustomReset();
    OptReset();
    CtrlSelReset();
    ResMenuReset();
    HandicapReset();
    ResultScoreReset();
    ContinueReset();
    MyRankReset();
    ServiceReset();
    // Dialogs belong to the screen that opened them.
    g_dialogActive = false; g_dialogCollect = false; g_dialogOpenPending = false;
    g_dialogOptCount = 0; g_dialogNavCount = 0;
    g_dialogFocusKey[0] = 0; g_dialogFocusLabel[0] = 0;
    g_dialogQuestion[0] = 0; g_dialogBody[0] = 0;
    // Options submodes belong to their screen.
    g_uiMode = UI_NONE;
    g_bcAssigning = false; g_bcAssignIdx = -1;
    if (ScreenIsMainMenu(screenId)) {
        g_bcOverlayValid = false;
        g_pendingBcPlayer = 1;
    }
    // Allow the same text to be announced again on the new screen.
    g_lastSpokenTick = 0;
    Log("SCREEN state reset (id=%d)", screenId);
}

static void HookScreenLoad(void* self, int screenId, void* param) {
    char fname[64];
    ReadScreenFileName(screenId, fname, sizeof(fname));
    g_curScreenId = screenId;
    lstrcpynA(g_curScreenFile, fname[0] ? fname : "?", 64);
    g_lastScreenTick = GetTickCount();
    Log("SCREEN id=%d file=\"%s\"", screenId, g_curScreenFile);
    EnterCriticalSection(&g_speechCs);
    OnScreenChanged(screenId, g_lastScreenTick);
    LeaveCriticalSection(&g_speechCs);
    if (g_screenLoadOrig) g_screenLoadOrig(self, screenId, param);
}

// ---- Vtable instance scanning + swapping -------------------------------------
static uintptr_t FindVtableInstance(uintptr_t vtableVa) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    // Never match our own stack (the argument itself is stored there!)
    volatile int stackLocal = 0;
    uintptr_t stackAddr = (uintptr_t)&stackLocal;
    const size_t CHUNK = 1024 * 1024;
    uint8_t* buf = (uint8_t*)VirtualAlloc(nullptr, CHUNK, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf) return 0;
    uintptr_t found = 0;
    uintptr_t addr = (uintptr_t)si.lpMinimumApplicationAddress;
    uintptr_t maxAddr = (uintptr_t)si.lpMaximumApplicationAddress;
    while (addr < maxAddr && !found) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi))) break;
        uintptr_t regBase = (uintptr_t)mbi.BaseAddress;
        uintptr_t regEnd = regBase + mbi.RegionSize;
        bool isOurStack = (stackAddr >= regBase && stackAddr < regEnd);
        if (!isOurStack &&
            mbi.State == MEM_COMMIT &&
            mbi.Type == MEM_PRIVATE &&
            (mbi.Protect & PAGE_READWRITE) &&
            !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
            for (size_t off = 0; off < mbi.RegionSize && !found; off += CHUNK) {
                SIZE_T want = (SIZE_T)((mbi.RegionSize - off < CHUNK) ? (mbi.RegionSize - off) : CHUNK);
                SIZE_T got = 0;
                if (!ReadProcessMemory(GetCurrentProcess(), (const void*)(regBase + off), buf, want, &got))
                    continue;
                size_t count = got / sizeof(uintptr_t);
                const uintptr_t* p = (const uintptr_t*)buf;
                for (size_t i = 0; i < count; i++) {
                    if (p[i] == vtableVa) { found = regBase + off + i * sizeof(uintptr_t); break; }
                }
            }
        }
        if (regEnd <= addr) break;
        addr = regEnd;
    }
    VirtualFree(buf, 0, MEM_RELEASE);
    return found;
}

static uintptr_t g_trVt[6];
static uintptr_t g_exiVt[4];
static uintptr_t g_fscVt[4];
static uintptr_t g_trObj = 0, g_exiObj = 0, g_fscObj = 0;

static bool SwapVtable(uintptr_t obj, const uintptr_t* ourVt) {
    DWORD oldProt = 0;
    if (!VirtualProtect((void*)obj, sizeof(uintptr_t), PAGE_READWRITE, &oldProt)) return false;
    *(uintptr_t*)obj = (uintptr_t)ourVt;
    VirtualProtect((void*)obj, sizeof(uintptr_t), oldProt, &oldProt);
    return true;
}

static bool ObjStillHooked(uintptr_t obj, const uintptr_t* ourVt) {
    if (!obj) return false;
    uintptr_t cur = 0;
    if (!SafeMem((const void*)obj, &cur, sizeof(cur))) return false;
    return cur == (uintptr_t)ourVt;
}

static void TryInstallVtableHooks() {
    if (!g_hooksAllowed) return;
    // TranslatorImpl
    if (!g_trObj) {
        if (!CheckVtable(RVA_TRANSLATOR_VTABLE, kTrVtSlots, 5) ||
            !CheckSigAt(g_base + RVA_TRANSLATE_IMPL, kSigTranslate, sizeof(kSigTranslate))) {
            if (!g_hookSigWarned) { Log("HOOK TranslatorImpl: vtable/signature mismatch; skipped"); g_hookSigWarned = true; }
        } else {
            uintptr_t obj = FindVtableInstance(g_base + RVA_TRANSLATOR_VTABLE);
            if (obj) {
                const uintptr_t* orig = (const uintptr_t*)(g_base + RVA_TRANSLATOR_VTABLE);
                for (int i = 0; i < 5; i++) g_trVt[i] = orig[i];
                g_trVt[5] = 0;
                g_translateOrig = (TranslateFn)(g_base + RVA_TRANSLATE_IMPL);
                g_trVt[2] = (uintptr_t)&HookTranslate;
                if (SwapVtable(obj, g_trVt)) {
                    g_trObj = obj;
                    char hx[20]; Log("HOOK TranslatorImpl instance @0x%s (vtable swapped)", Hex64(hx, obj));
                }
            }
        }
    }
    // Exi
    if (!g_exiObj) {
        if (!CheckVtable(RVA_EXI_VTABLE, kExiVtSlots, 2) ||
            !CheckSigAt(g_base + RVA_EXI_CALLBACK, kSigExiCb, sizeof(kSigExiCb))) {
            if (!g_hookSigWarned) { Log("HOOK Exi: vtable/signature mismatch; skipped"); g_hookSigWarned = true; }
        } else {
            uintptr_t obj = FindVtableInstance(g_base + RVA_EXI_VTABLE);
            if (obj) {
                const uintptr_t* orig = (const uintptr_t*)(g_base + RVA_EXI_VTABLE);
                for (int i = 0; i < 2; i++) g_exiVt[i] = orig[i];
                g_exiOrig = (ExiFn)(g_base + RVA_EXI_CALLBACK);
                g_exiVt[1] = (uintptr_t)&HookExi;
                if (SwapVtable(obj, g_exiVt)) {
                    g_exiObj = obj;
                    char hx[20]; Log("HOOK Exi instance @0x%s (vtable swapped)", Hex64(hx, obj));
                }
            }
        }
    }
    // Fsc
    if (!g_fscObj) {
        if (!CheckVtable(RVA_FSC_VTABLE, kFscVtSlots, 2) ||
            !CheckSigAt(g_base + RVA_FSC_CALLBACK, kSigFscCb, sizeof(kSigFscCb))) {
            if (!g_hookSigWarned) { Log("HOOK Fsc: vtable/signature mismatch; skipped"); g_hookSigWarned = true; }
        } else {
            uintptr_t obj = FindVtableInstance(g_base + RVA_FSC_VTABLE);
            if (obj) {
                const uintptr_t* orig = (const uintptr_t*)(g_base + RVA_FSC_VTABLE);
                for (int i = 0; i < 2; i++) g_fscVt[i] = orig[i];
                g_fscOrig = (FscFn)(g_base + RVA_FSC_CALLBACK);
                g_fscVt[1] = (uintptr_t)&HookFsc;
                if (SwapVtable(obj, g_fscVt)) {
                    g_fscObj = obj;
                    char hx[20]; Log("HOOK Fsc instance @0x%s (vtable swapped)", Hex64(hx, obj));
                }
            }
        }
    }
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
    lstrcpynW(g_bcDeviceName, Tr(MSG_KEYBOARD), 64);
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

    // Inline thunk hooks (trampolines must be executable)
    if (g_hooksAllowed) {
        uint8_t* trampInvoke = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        uint8_t* trampAvail  = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        uint8_t* trampSetRet = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (trampInvoke && InstallThunkHook(RVA_INVOKE_THUNK, kSigInvokeThunk, trampInvoke, 128, (void*)&HookInvoke))
            g_invokeOrig = (InvokeFn)trampInvoke;
        if (trampAvail && InstallThunkHook(RVA_ISAVAIL_THUNK, kSigAvailThunk, trampAvail, 128, (void*)&HookIsAvailable))
            g_availOrig = (AvailFn)trampAvail;
        if (trampSetRet && InstallThunkHook(RVA_SETRET_THUNK, kSigSetRetThunk, trampSetRet, 128, (void*)&HookSetRet))
            g_setRetOrig = (SetRetFn)trampSetRet;
        // Structured screen-load hook (prologue: push rbp/rsi/rdi; sub rsp,0x90; mov [rsp+0x50],-2 = 20 bytes)
        uint8_t* trampScreen = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (trampScreen && InstallAbsHook(RVA_SCREEN_LOAD, kSigScreenLoad, sizeof(kSigScreenLoad), 20,
                                          trampScreen, 128, (void*)&HookScreenLoad))
            g_screenLoadOrig = (ScreenLoadFn)trampScreen;
    }

    SpeechInit();

    Sleep(300);
    if (g_cfg.enabled) {
        if (g_hooksAllowed) Speak(Tr(MSG_STARTUP_BANNER), true);
        else Speak(Tr(MSG_STARTUP_UNSUPPORTED), true);
    }

    DWORD startTick = GetTickCount();
    DWORD nextScan = startTick + 1500;
    int scans = 0;
    DWORD nextRecheck = startTick + 3000;

    bool hkStatus = false, hkRepeat = false, hkRepeat11 = false, hkMute = false, ctrl = false;
    while (!g_stop) {
        Sleep(25);
        DWORD now = GetTickCount();

        // Menu reader flush (dialogs, batch load, generic rows, Button Config)
        {
            wchar_t out[2048];
            bool doSpeak = false;
            bool speakNonInterrupt = false;
            out[0] = 0;
            EnterCriticalSection(&g_speechCs);
            if (g_smClosePending && (now - g_smCloseTick) >= 150) SmClose();
            // Telop / story subtitles
            if (g_telopPendingValid && (now - g_telopPendingTick) >= 20) {
                lstrcpynW(out, g_telopPendingMsg, 1900);
                g_telopPendingValid = false;
                doSpeak = out[0] != 0;
            }
            // Tutorial / story messages (message_text, optionally prefixed with name_text)
            if (!doSpeak && g_msgPendingValid && (now - g_msgPendingTick) >= 130) {
                lstrcpynW(out, g_msgPending, 1900);
                doSpeak = true;
                g_msgPendingValid = false;
            } else if (!doSpeak && !g_msgPendingValid && g_speakerName[0] && (now - g_speakerTick) > 450) {
                lstrcpynW(out, g_speakerName, 1900);
                g_speakerName[0] = 0;
                doSpeak = true;
            }
            // Character customization: color + clothing selectors
            if (!doSpeak && g_customActive && g_customPending &&
                (now - g_customTick) >= (DWORD)g_cfg.debounceMs) {
                wchar_t sOut[1024];
                sOut[0] = 0;
                bool colorChanged = g_colorValue[0] && lstrcmpW(g_colorValue, g_colorLast) != 0;
                bool clothesChanged = g_clothesValue[0] && lstrcmpW(g_clothesValue, g_clothesLast) != 0;
                if (!g_customAnnounced) {
                    if (g_colorTitle[0] || g_colorValue[0]) {
                        if (g_colorTitle[0]) lstrcatW(sOut, g_colorTitle);
                        if (g_colorValue[0]) {
                            if (sOut[0]) lstrcatW(sOut, L". ");
                            lstrcatW(sOut, Tr(MSG_COLOR_LABEL));
                            lstrcatW(sOut, g_colorValue);
                        }
                    }
                    if (g_clothesTitle[0] || g_clothesValue[0]) {
                        if (sOut[0]) lstrcatW(sOut, L". ");
                        if (g_clothesTitle[0]) lstrcatW(sOut, g_clothesTitle);
                        if (g_clothesValue[0]) {
                            if (g_clothesTitle[0]) lstrcatW(sOut, L". ");
                            lstrcatW(sOut, g_clothesValue);
                        }
                    }
                } else {
                    if (colorChanged) {
                        lstrcatW(sOut, Tr(MSG_COLOR_LABEL));
                        lstrcatW(sOut, g_colorValue);
                    }
                    if (clothesChanged) {
                        if (sOut[0]) lstrcatW(sOut, L". ");
                        if (g_clothesTitle[0]) {
                            lstrcatW(sOut, g_clothesTitle);
                            lstrcatW(sOut, L". ");
                        }
                        lstrcatW(sOut, g_clothesValue);
                    }
                }
                if (sOut[0]) {
                    lstrcpynW(out, sOut, 1900);
                    doSpeak = true;
                    lstrcpynW(g_colorLast, g_colorValue, 64);
                    lstrcpynW(g_clothesLast, g_clothesValue, 128);
                    g_customAnnounced = true;
                }
                g_customPending = false;
            }
            // Order select: title + message + both team rosters in one utterance
            if (!doSpeak && g_orderPending && !g_orderAnnounced && g_orderNameCount > 0 &&
                (now - g_orderTick) >= (DWORD)g_cfg.debounceMs) {
                wchar_t sOut[2048];
                BuildOrderSpeech(sOut, 1900);
                if (sOut[0]) { lstrcpynW(out, sOut, 1900); doSpeak = true; }
                g_orderPending = false;
                g_orderAnnounced = true;
            }
            // Command list: character selector speech
            if (!doSpeak && g_cmdOpen && g_cmdCharEvtDirty && (now - g_cmdCharEvtTick) >= (DWORD)g_cfg.dialogMs) {
                g_cmdCharEvtDirty = false;
                int cnt = g_cmdCharEvtCount, seen = g_cmdCharEvtSeen;
                g_cmdCharEvtCount = 0; g_cmdCharEvtSeen = 0;
                if (seen >= 8) {
                    if (g_cmdOpenSpeechPending) {
                        CmdBuildOpenSpeech(out, 1900);
                        g_cmdOpenSpeechPending = false;
                        doSpeak = out[0] != 0;
                    }
                } else if (cnt > 0) {
                    lstrcpynW(out, g_cmdCharEvts[cnt - 1], 1900);
                    g_cmdOpenSpeechPending = false;
                    doSpeak = true;
                }
            }
            // Command list: page entries (title/headings/move names/commands)
            if (!doSpeak && g_cmdOpen && g_cmdPagePending && (now - g_cmdPageTick) >= (DWORD)g_cfg.debounceMs) {
                g_cmdPagePending = false;
                if (g_cmdLevel == 1 && g_cmdMoveCount > 0) {
                    out[0] = 0;
                    if (g_cmdCharName[0]) { lstrcatW(out, g_cmdCharName); lstrcatW(out, L". "); }
                    if (g_cmdPageTitle[0]) {
                        lstrcatW(out, g_cmdPageTitle); lstrcatW(out, L". ");
                        g_cmdLastSpokenSection[0] = 0;
                    } else if (g_cmdMoves[0].section[0]) {
                        lstrcatW(out, g_cmdMoves[0].section); lstrcatW(out, L". ");
                        lstrcpynW(g_cmdLastSpokenSection, g_cmdMoves[0].section, 128);
                    }
                    wchar_t cntbuf[64];
                    if (g_cmdMoveCount == 1) lstrcpynW(cntbuf, Tr(MSG_CMD_ONE_MOVE), 64);
                    else wsprintfW(cntbuf, Tr(MSG_CMD_N_MOVES), g_cmdMoveCount);
                    lstrcatW(out, cntbuf);
                    g_cmdCursor = 0;
                    wchar_t ent[1400];
                    CmdBuildMoveText(0, true, ent, 1400);
                    lstrcatW(out, ent);
                    doSpeak = true;
                } else if (g_cmdLevel == 1) {
                    out[0] = 0;
                    if (g_cmdCharName[0]) { lstrcatW(out, g_cmdCharName); lstrcatW(out, L". "); }
                    if (g_cmdPageTitle[0]) lstrcatW(out, g_cmdPageTitle);
                    else lstrcpynW(out, Tr(MSG_CMD_LIST_FALLBACK), 1900);
                    doSpeak = true;
                }
            }
            // Dialog: initial question + options
            if (!doSpeak && g_dialogActive && g_dialogCollect && g_dialogOpenPending && (now - g_dialogCollectTick) >= (DWORD)g_cfg.dialogMs) {
                g_dialogFocusKey[0] = 0; g_dialogFocusLabel[0] = 0;
                int pick = -1;
                // Default focus/preferred order: explicit cancel > NO > last option
                for (int i = 0; i < g_dialogOptCount && pick < 0; i++)
                    if (KeyIs(g_dialogOptKey[i], L"$PAUSE_CANCEL") || KeyIs(g_dialogOptKey[i], L"$OPTION_HUD_CANCEL")) pick = i;
                for (int i = 0; i < g_dialogOptCount && pick < 0; i++)
                    if (KeyIs(g_dialogOptKey[i], L"$COMMON_NO")) pick = i;
                if (pick < 0 && g_dialogOptCount > 0) pick = g_dialogOptCount - 1;
                if (pick >= 0) {
                    lstrcpynW(g_dialogFocusKey, g_dialogOptKey[pick], 64);
                    lstrcpynW(g_dialogFocusLabel, g_dialogOptLabel[pick], 64);
                }
                out[0] = 0;
                lstrcpynW(out, g_dialogQuestion, 1900);
                if (g_dialogBody[0]) { lstrcatW(out, L". "); lstrcatW(out, g_dialogBody); }
                if (g_dialogOptCount > 0) {
                    lstrcatW(out, Tr(MSG_DIALOG_OPTIONS));
                    for (int i = 0; i < g_dialogOptCount; i++) { if (i) lstrcatW(out, L", "); lstrcatW(out, g_dialogOptLabel[i]); }
                    if (g_dialogFocusLabel[0]) { lstrcatW(out, Tr(MSG_DIALOG_FOCUS)); lstrcatW(out, g_dialogFocusLabel); }
                }
                doSpeak = true;
                g_dialogCollect = false;
                g_dialogOpenPending = false;
            } else if (!doSpeak && g_dialogActive && g_dialogNavCount > 0 && (now - g_dialogNavTick) >= 100) {
                wchar_t newKey[64] = { 0 };
                for (int i = 0; i < g_dialogNavCount; i++)
                    if (lstrcmpW(g_dialogNavKeys[i], g_dialogFocusKey) != 0) lstrcpynW(newKey, g_dialogNavKeys[i], 64);
                g_dialogNavCount = 0;
                if (newKey[0] && lstrcmpW(newKey, g_dialogFocusKey) != 0) {
                    lstrcpynW(g_dialogFocusKey, newKey, 64);
                    for (int i = 0; i < g_dialogOptCount; i++)
                        if (KeyIs(g_dialogOptKey[i], newKey)) { lstrcpynW(g_dialogFocusLabel, g_dialogOptLabel[i], 64); break; }
                    lstrcpynW(out, g_dialogFocusLabel[0] ? g_dialogFocusLabel : newKey, 1900);
                    doSpeak = true;
                }
            }
            // Player Data: My Ranking table
            if (!doSpeak && g_curScreenId == 27 && g_myRankActive && g_myRankPending &&
                (now - g_myRankTick) >= (DWORD)g_cfg.debounceMs) {
                uintptr_t bb = 0;
                bool haveBase = SafeMem((const void*)(g_base + 0xa97480), &bb, sizeof(bb)) && bb;
                wchar_t sOut[2048];
                sOut[0] = 0;
                if (g_myRankTitle[0]) lstrcpynW(sOut, g_myRankTitle, 1900);
                if (g_myRankTabName[0]) { OrderAppendSep(sOut); lstrcatW(sOut, g_myRankTabName); }
                int rowsAdded = 0;
                if (haveBase && KeyIs(g_myRankTabKey, L"$PLAYERDATA_PLAYERRECORD_STORY")) {
                    uint8_t raw[8 * 16];
                    if (SafeMem((const void*)(bb + 0x21a48c), raw, sizeof(raw))) {
                        for (int i = 0; i < 5; i++) {
                            const uint8_t* e = raw + i * 16;
                            uint32_t w0, w1, w2, w3;
                            memcpy(&w0, e + 0, 4); memcpy(&w1, e + 4, 4);
                            memcpy(&w2, e + 8, 4); memcpy(&w3, e + 12, 4);
                            int score = (int)DecodeRankDword(w3);
                            if (score <= 0) continue;
                            int c1 = (int)w0, c2 = (int)w1, c3 = (int)w2;
                            wchar_t ent[512];
                            wsprintfW(ent, Tr(MSG_RANK_ENTRY), i + 1, RankLetter(score),
                                      CharaIdName(c1), CharaIdName(c2), CharaIdName(c3), score);
                            OrderAppendSep(sOut);
                            lstrcatW(sOut, ent);
                            rowsAdded++;
                        }
                    }
                } else if (haveBase && KeyIs(g_myRankTabKey, L"$PLAYERDATA_CHARACTERRECORD_TIMEATTACK_S")) {
                    uint8_t raw[8 * 8];
                    if (SafeMem((const void*)(bb + 0x21a54c), raw, sizeof(raw))) {
                        for (int i = 0; i < 8; i++) {
                            uint32_t w0, w1;
                            memcpy(&w0, raw + i * 8, 4); memcpy(&w1, raw + i * 8 + 4, 4);
                            uint32_t t = DecodeRankDword(w1);
                            if (t > 0 && t < 3599999u) { rowsAdded = -100; break; } // records exist but not formatted yet
                        }
                    }
                } else if (haveBase && KeyIs(g_myRankTabKey, L"$PLAYERDATA_CHARACTERRECORD_SURVIVAL_S")) {
                    uint8_t raw[8 * 8];
                    if (SafeMem((const void*)(bb + 0x21a50c), raw, sizeof(raw))) {
                        for (int i = 0; i < 8; i++) {
                            uint32_t w1;
                            memcpy(&w1, raw + i * 8 + 4, 4);
                            uint32_t sc = DecodeRankDword(w1);
                            if (sc > 0) { rowsAdded = -100; break; }
                        }
                    }
                }
                if (rowsAdded == 0) {
                    OrderAppendSep(sOut);
                    lstrcatW(sOut, Tr(MSG_RANK_NONE));
                } else if (rowsAdded < 0) {
                    // Other tabs currently have no saved records in observed flow; if future records appear,
                    // at least announce the tab so the screen is not silent.
                }
                if (sOut[0]) { lstrcpynW(out, sOut, 1900); doSpeak = true; }
                g_myRankPending = false;
            }
            // Story continue prompt (wait for the translated instruction; no countdown numbers)
            if (!doSpeak && g_continuePromptPending && g_continueActive &&
                (g_continueInstr[0] || (now - g_continueTick) >= 1000)) {
                wchar_t sOut[512];
                sOut[0] = 0;
                lstrcpynW(sOut, Tr(MSG_CONTINUE_ASK), 512);
                if (g_continueInstr[0]) lstrcatW(sOut, g_continueInstr);
                lstrcpynW(out, sOut, 1900);
                doSpeak = true;
                g_continuePromptPending = false;
                g_continuePromptSpoken = true;
            }
            if (!doSpeak && g_continueSay == -2 && (now - g_continueSayTick) >= 80) {
                lstrcpynW(out, Tr(MSG_CONTINUE_TIMEOUT), 1900);
                g_continueSay = -1;
                doSpeak = true;
            }
            // Story Continue Service menu: title + focused option
            if (!doSpeak && g_serviceActive && g_serviceEvtDirty &&
                (now - g_serviceEvtTick) >= (DWORD)g_cfg.debounceMs) {
                int n = g_serviceEvtCount;
                const wchar_t* newLabel = nullptr;
                wchar_t newKey[64] = { 0 };
                bool first = !g_serviceFocused;
                if (first) {
                    int pick = -1;
                    for (int i = 0; i < n; i++)
                        if (KeyIs(g_serviceEvt[i].key, L"$STORY_CONTINUESERVICE_01")) { pick = i; break; }
                    if (pick < 0 && n > 0) pick = 0;
                    if (pick >= 0) {
                        newLabel = g_serviceEvt[pick].text;
                        lstrcpynW(newKey, g_serviceEvt[pick].key, 64);
                    }
                    g_serviceFocused = true;
                } else if (n > 0) {
                    for (int i = 0; i < n; i++) {
                        if (!KeyIs(g_serviceEvt[i].key, g_serviceFocusKey)) {
                            newLabel = g_serviceEvt[i].text;
                            lstrcpynW(newKey, g_serviceEvt[i].key, 64);
                        }
                    }
                }
                if (newLabel && newLabel[0]) {
                    lstrcpynW(g_serviceFocusKey, newKey, 64);
                    if (first) {
                        wchar_t sOut[512];
                        lstrcpynW(sOut, Tr(MSG_SERVICE_MENU_NAME), 512);
                        lstrcatW(sOut, L". ");
                        lstrcatW(sOut, newLabel);
                        lstrcpynW(out, sOut, 1900);
                    } else {
                        lstrcpynW(out, newLabel, 1900);
                    }
                    doSpeak = true;
                }
                g_serviceEvtCount = 0;
                g_serviceEvtDirty = false;
            }
            // Story result score summary: labels + values from result struct / rank
            if (!doSpeak && g_curScreenId == 14 && g_resScoreDirty && !g_resScoreAnnounced &&
                (now - g_resScoreTick) >= (DWORD)g_cfg.debounceMs) {
                uintptr_t st = 0;
                int battle = 0, life = 0, timeA = 0, perfect = 0, beat = 0, noCont = 0, cpuB = 0;
                if (SafeMem((const void*)(g_base + 0xa9b660), &st, sizeof(st)) && st) {
                    SafeMem((const void*)(st + 0x3c7a0), &battle, 4);
                    SafeMem((const void*)(st + 0x3c788), &life, 4);
                    SafeMem((const void*)(st + 0x3c78c), &timeA, 4);
                    SafeMem((const void*)(st + 0x3c790), &perfect, 4);
                    SafeMem((const void*)(st + 0x3c794), &beat, 4);
                    SafeMem((const void*)(st + 0x3c79c), &noCont, 4);
                    SafeMem((const void*)(st + 0x3c798), &cpuB, 4);
                }
                int total = life + timeA + perfect + beat + noCont + battle + cpuB;
                wchar_t sOut[2048];
                sOut[0] = 0;
                for (int i = 0; i < g_resScoreCount; i++) {
                    const wchar_t* key = g_resScoreRows[i].key;
                    const wchar_t* label = g_resScoreRows[i].text;
                    wchar_t val[96];
                    val[0] = 0;
                    if (KeyIs(key, L"$RESULT_STORY_SCORE_BATTLE")) wsprintfW(val, L"%d", battle);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_LIFE")) wsprintfW(val, L"%d", life);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_TIME")) wsprintfW(val, L"%d", timeA);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_PERFECT")) wsprintfW(val, L"%d", perfect);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_BEAT")) wsprintfW(val, L"%d", beat);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_CONTINUE")) wsprintfW(val, L"%d", noCont);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_CPULEVEL")) wsprintfW(val, L"%d", cpuB);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_TOTAL")) wsprintfW(val, L"%d", total);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_RANK")) lstrcpynW(val, g_resultRank, 96);
                    OrderAppendSep(sOut);
                    lstrcatW(sOut, label);
                    if (val[0]) {
                        if (!KeyIs(key, L"$RESULT_STORY_SCORE_RANK")) {
                            lstrcatW(sOut, L": ");
                            lstrcatW(sOut, val);
                            if (g_resultUnit[0]) { lstrcatW(sOut, L" "); lstrcatW(sOut, g_resultUnit); }
                        } else {
                            lstrcatW(sOut, L": ");
                            lstrcatW(sOut, val);
                        }
                    }
                }
                if (sOut[0]) {
                    lstrcpynW(out, sOut, 1900);
                    doSpeak = true;
                    speakNonInterrupt = true;
                }
                g_resScoreDirty = false;
                g_resScoreAnnounced = true;
            }
            // Versus controller select: title + current player/CPU assignment
            if (!doSpeak && g_ctrlSelActive && g_ctrlPending &&
                (now - g_ctrlTick) >= (DWORD)g_cfg.debounceMs) {
                const wchar_t* mode = g_ctrlPos == 0 ? Tr(MSG_CTRL_P1_CPU)
                                    : g_ctrlPos == 1 ? Tr(MSG_CTRL_CPU_CPU) : Tr(MSG_CTRL_CPU_P2);
                wchar_t sOut[512];
                sOut[0] = 0;
                if (!g_ctrlAnnounced && g_ctrlTitle[0]) {
                    lstrcpynW(sOut, g_ctrlTitle, 512);
                    lstrcatW(sOut, L". ");
                }
                lstrcatW(sOut, mode);
                lstrcpynW(out, sOut, 1900);
                doSpeak = true;
                g_ctrlPending = false;
                g_ctrlAnnounced = true;
            }
            // Result transition menu: announce focused item and changes
            if (!doSpeak && g_resMenuActive && g_resEvtDirty &&
                (now - g_resEvtTick) >= (DWORD)g_cfg.debounceMs) {
                int n = g_resEvtCount;
                bool wasFocused = g_resMenuFocused;
                const wchar_t* newLabel = nullptr;
                wchar_t newKey[64] = { 0 };
                if (!g_resMenuFocused) {
                    if (n > 0) {
                        newLabel = g_resEvt[0].text;
                        lstrcpynW(newKey, g_resEvt[0].key, 64);
                    }
                    g_resMenuFocused = true;
                } else if (n > 0) {
                    for (int i = 0; i < n; i++) {
                        if (!KeyIs(g_resEvt[i].key, g_resFocusKey)) {
                            newLabel = g_resEvt[i].text;
                            lstrcpynW(newKey, g_resEvt[i].key, 64);
                        }
                    }
                }
                if (newLabel && newLabel[0]) {
                    lstrcpynW(g_resFocusLabel, newLabel, 128);
                    lstrcpynW(g_resFocusKey, newKey, 64);
                    if (!wasFocused) {
                        wchar_t sOut[512];
                        lstrcpynW(sOut, Tr(MSG_RESULT_MENU_NAME), 512);
                        lstrcatW(sOut, L". ");
                        lstrcatW(sOut, newLabel);
                        lstrcpynW(out, sOut, 1900);
                    } else {
                        lstrcpynW(out, newLabel, 1900);
                    }
                    doSpeak = true;
                }
                g_resEvtCount = 0;
                g_resEvtDirty = false;
            }
            // Versus Handicap selection: title + initial/default option, then focused option changes
            if (!doSpeak && g_handicapActive && g_handicapEvtDirty &&
                (now - g_handicapEvtTick) >= (DWORD)g_cfg.debounceMs) {
                int n = g_handicapEvtCount;
                const wchar_t* newLabel = nullptr;
                wchar_t newKey[64] = { 0 };
                bool first = !g_handicapFocused;
                if (first) {
                    int pick = -1;
                    for (int i = 0; i < n; i++)
                        if (KeyIs(g_handicapEvt[i].key, L"$MEMBER_HANDICAP_03")) { pick = i; break; }
                    if (pick < 0 && n > 0) pick = n / 2;
                    if (pick >= 0) {
                        newLabel = g_handicapEvt[pick].text;
                        lstrcpynW(newKey, g_handicapEvt[pick].key, 64);
                    }
                    g_handicapFocused = true;
                } else if (n > 0) {
                    for (int i = 0; i < n; i++) {
                        if (!KeyIs(g_handicapEvt[i].key, g_handicapFocusKey)) {
                            newLabel = g_handicapEvt[i].text;
                            lstrcpynW(newKey, g_handicapEvt[i].key, 64);
                        }
                    }
                }
                if (newLabel && newLabel[0]) {
                    lstrcpynW(g_handicapFocusKey, newKey, 64);
                    if (first && g_handicapTitle[0]) {
                        wchar_t sOut[512];
                        lstrcpynW(sOut, g_handicapTitle, 512);
                        lstrcatW(sOut, L". ");
                        lstrcatW(sOut, newLabel);
                        lstrcpynW(out, sOut, 1900);
                    } else {
                        lstrcpynW(out, newLabel, 1900);
                    }
                    doSpeak = true;
                }
                g_handicapEvtCount = 0;
                g_handicapEvtDirty = false;
            }
            // ScreenMenu preloaded hidden (e.g. at battle start): keep parsed state, stop watching.
            if (g_smOpen && !g_smVisible && !g_smEvtDirty && g_smPreloaded &&
                (now - g_smEvtTick) > 350) {
                g_smOpen = false;
            }
            // ScreenMenu (pause) block processing
            if (!doSpeak && g_smOpen && g_smEvtDirty && (now - g_smEvtTick) >= (DWORD)g_cfg.debounceMs) {
                bool visible = g_smVisible;
                int n = g_smEvtCount;
                wchar_t sOut[2048]; sOut[0] = 0;
                bool smallMov = (n >= 2 && n <= 4 && g_smFocusKey[0] && lstrcmpW(g_smEvt[0].key, g_smFocusKey) == 0);
                if ((g_smAwaitOpen || g_smPageChange) && !smallMov) {
                    // Full page render.
                    if (g_smAwaitOpen && n > 0) {
                        // On open the first rendered row is focused: label, label, (value)
                        lstrcpynW(g_smFocusKey, g_smEvt[0].key, 96);
                        lstrcpynW(g_smFocusLabel, g_smEvt[0].text, 128);
                        g_smFocusValue[0] = 0;
                        if (n >= 3 && lstrcmpW(g_smEvt[0].key, g_smEvt[1].key) == 0) {
                            bool nextIsLabel = (n >= 4 && lstrcmpW(g_smEvt[2].key, g_smEvt[3].key) == 0);
                            if (!nextIsLabel) lstrcpynW(g_smFocusValue, g_smEvt[2].text, 96);
                        }
                    } else {
                        // Page switch: trailing focus.
                        SmFocusFromTail(n);
                    }
                    if (g_smAwaitOpen && g_smTitle[0]) lstrcpynW(sOut, g_smTitle, 1900);
                    if (g_smPageText[0]) { if (sOut[0]) lstrcatW(sOut, L". "); lstrcatW(sOut, g_smPageText); }
                    if (g_smFocusLabel[0]) { if (sOut[0]) lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusLabel); }
                    if (g_smFocusValue[0]) { lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusValue); }
                    if (g_smAwaitOpen && !sOut[0]) lstrcpynW(sOut, Tr(MSG_MENU_FALLBACK), 1900);
                    g_smAwaitOpen = false; g_smPageChange = false;
                } else if (n > 0) {
                    if (n == 1) {
                        // Value change: a single textField event is the new value of the focused row.
                        lstrcpynW(g_smFocusValue, g_smEvt[0].text, 96);
                        if (g_smFocusLabel[0]) {
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusValue);
                            }
                        }
                    } else if (g_smFocusKey[0] && lstrcmpW(g_smEvt[0].key, g_smFocusKey) == 0) {
                        // Focus movement: [oldLabel, (oldValue), newLabel, (newValue)]
                        int idx = 1 + (g_smFocusValue[0] ? 1 : 0);
                        if (idx >= n) idx = 1;
                        if (idx < n) {
                            lstrcpynW(g_smFocusKey, g_smEvt[idx].key, 96);
                            lstrcpynW(g_smFocusLabel, g_smEvt[idx].text, 128);
                            if (idx + 1 < n) lstrcpynW(g_smFocusValue, g_smEvt[idx + 1].text, 96);
                            else g_smFocusValue[0] = 0;
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusValue);
                            }
                        }
                    } else if (n <= 4) {
                        // Focus movement with unknown previous focus (menu opened without render).
                        SmFocusFromTail(n);
                        if (g_smFocusLabel[0]) {
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusValue);
                            }
                        }
                    } else {
                        // Value change with dependent rows re-rendered: first event is the new value.
                        lstrcpynW(g_smFocusValue, g_smEvt[0].text, 96);
                        if (g_smFocusLabel[0]) {
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusValue);
                            }
                        }
                    }
                }
                g_smEvtCount = 0; g_smEvtDirty = false;
                g_smOpenAnnounce = false;
                if (visible) {
                    g_smPreloaded = false;
                    if (sOut[0]) { lstrcpynW(out, sOut, 1900); doSpeak = true; }
                } else {
                    // Render of a hidden ScreenMenu (preloaded at match start): absorb silently.
                    g_smPreloaded = true;
                }
            }
            // ScreenMenu opened for real without re-emitting its render.
            if (!doSpeak && g_smOpen && g_smVisible && g_smPreloaded && g_smOpenAnnounce &&
                (now - g_smOpenAnnounceTick) >= (DWORD)g_cfg.debounceMs) {
                g_smOpenAnnounce = false;
                g_smPreloaded = false;
                wchar_t sOut[2048]; sOut[0] = 0;
                if (g_smTitle[0]) lstrcpynW(sOut, g_smTitle, 1900);
                if (g_smPageText[0]) { if (sOut[0]) lstrcatW(sOut, L". "); lstrcatW(sOut, g_smPageText); }
                if (g_smFocusLabel[0]) { if (sOut[0]) lstrcatW(sOut, L". "); lstrcatW(sOut, g_smFocusLabel); }
                if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                    if (sOut[0]) lstrcatW(sOut, L". ");
                    lstrcatW(sOut, g_smFocusValue);
                }
                if (sOut[0]) { lstrcpynW(out, sOut, 1900); doSpeak = true; }
            }
            if (!doSpeak && g_batchMode) {
                if (now >= g_suppressUntil) {
                    if (g_candValid && g_candLabel[0]) {
                        out[0] = 0;
                        lstrcpynW(out, g_candLabel, 1900);
                        if (g_candValue[0]) { lstrcatW(out, L". "); lstrcatW(out, g_candValue); }
                        const wchar_t* d = DescGet(g_candKey);
                        if (d && d[0]) { lstrcatW(out, L". "); lstrcatW(out, d); }
                        doSpeak = true;
                        OptPrependTab(out, 1900, now);
                        // candidate becomes the current row for later value changes
                        lstrcpynW(g_curLabel, g_candLabel, 512);
                        lstrcpynW(g_curLabelKey, g_candKey, 128);
                        if (g_candValue[0]) { lstrcpynW(g_curValue, g_candValue, 256); g_curHasValue = true; }
                        else { g_curValue[0] = 0; g_curHasValue = false; }
                        if (d && d[0]) { lstrcpynW(g_curDesc, d, 1024); g_curHasDesc = true; }
                        else { g_curDesc[0] = 0; g_curHasDesc = false; }
                    }
                    g_batchMode = false;
                    g_candValid = false;
                    g_dirty = false;
                }
            } else if (!doSpeak && g_dirty && (now - g_dirtyTick) >= (DWORD)g_cfg.debounceMs) {
                if (g_curLabel[0]) {
                    out[0] = 0;
                    lstrcpynW(out, g_curLabel, 1900);
                    if (g_curHasValue && g_curValue[0]) { lstrcatW(out, L". "); lstrcatW(out, g_curValue); }
                    if (g_curHasDesc && g_curDesc[0]) { lstrcatW(out, L". "); lstrcatW(out, g_curDesc); }
                    doSpeak = true;
                    OptPrependTab(out, 1900, now);
                }
                g_dirty = false;
            }
            // Button Config announcements
            if (!doSpeak && g_uiMode == UI_BUTTONCFG && g_bcOpenPending && g_bcActionEvents >= 5 && (now - g_bcOpenTick) >= 160) {
                int idx = g_bcFocusIdx;
                wchar_t kn[64]; int b[16]; int vk = -1;
                if (idx >= 0 && idx < 16 && ReadBindings(g_bcPlayer, b)) vk = b[idx];
                out[0] = 0;
                lstrcpynW(out, g_bcDeviceName, 1900);
                lstrcatW(out, L". ");
                lstrcatW(out, g_bcActionLabelValid[idx] && g_bcActionLabel[idx][0] ? g_bcActionLabel[idx] : Tr(MSG_BC_ACTION));
                if (idx >= 0 && idx < 16) {
                    VkName(vk, kn, 64);
                    lstrcatW(out, Tr(MSG_BC_KEY));
                    lstrcatW(out, kn);
                }
                doSpeak = true;
                g_bcOpenPending = false;
                g_bcNavDirty = false;
            } else if (!doSpeak && g_uiMode == UI_BUTTONCFG && g_bcNavDirty && !g_bcFrameFull && g_bcNavIdx >= 0 && (now - g_bcNavTick) >= (DWORD)g_cfg.debounceMs) {
                g_bcFocusIdx = g_bcNavIdx;
                lstrcpynW(g_bcFocusLabel, g_bcNavLabel, 128);
                g_bcNavDirty = false;
                g_bcOpenPending = false;
                out[0] = 0;
                lstrcpynW(out, g_bcFocusLabel, 1900);
                if (g_bcFocusIdx >= 0 && g_bcFocusIdx < 16) {
                    wchar_t kn[64]; int b[16]; int vk = -1;
                    if (ReadBindings(g_bcPlayer, b)) vk = b[g_bcFocusIdx];
                    VkName(vk, kn, 64);
                    lstrcatW(out, Tr(MSG_BC_KEY));
                    lstrcatW(out, kn);
                }
                doSpeak = true;
            }
            LeaveCriticalSection(&g_speechCs);
            if (doSpeak) Speak(out, !speakNonInterrupt, true);
        }

        if (now >= nextScan && scans < 20) {
            scans++;
            TryInstallVtableHooks();
            Log("SCAN #%d: tr=%d exi=%d fsc=%d", scans, g_trObj ? 1 : 0, g_exiObj ? 1 : 0, g_fscObj ? 1 : 0);
            nextScan = now + (scans < 6 ? 1000 : 4000);
        }
        if (now >= nextRecheck) {
            nextRecheck = now + 3000;
            if (g_trObj && !ObjStillHooked(g_trObj, g_trVt)) { Log("recheck: TranslatorImpl unhooked"); g_trObj = 0; }
            if (g_exiObj && !ObjStillHooked(g_exiObj, g_exiVt)) { Log("recheck: Exi unhooked"); g_exiObj = 0; }
            if (g_fscObj && !ObjStillHooked(g_fscObj, g_fscVt)) { Log("recheck: Fsc unhooked"); g_fscObj = 0; }
            if (!g_trObj || !g_exiObj || !g_fscObj) nextScan = now; // rescan soon
        }

        bool c = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        if (c && !ctrl) {
            SpeechSilence();
            Log("hotkey Ctrl: silence");
        }
        ctrl = c;

        bool kStatus = (g_cfg.statusVk && (GetAsyncKeyState(g_cfg.statusVk) & 0x8000) != 0);
        if (kStatus && !hkStatus) {
            wchar_t msg[320];
            if (g_muted) wsprintfW(msg, Tr(MSG_STATUS_MUTED), g_reader);
            else         wsprintfW(msg, Tr(MSG_STATUS_BASE), g_reader);
            if (!g_versionOk) lstrcatW(msg, Tr(MSG_STATUS_UNSUPPORTED));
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
