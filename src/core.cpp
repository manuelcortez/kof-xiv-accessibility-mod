// Core helpers and process state.
#include "core.h"

HMODULE g_self = nullptr;
wchar_t g_dir[MAX_PATH] = { 0 };
wchar_t g_logPath[MAX_PATH] = { 0 };
HANDLE g_logHandle = INVALID_HANDLE_VALUE;
CRITICAL_SECTION g_logCs;
volatile LONG g_stop = 0;
volatile LONG g_muted = 0;
volatile LONG g_logDisabled = 0;
uintptr_t g_base = 0;
volatile LONG g_curScreenId = -1;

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
        char pad = ' '; int width = 0;
        if (*fmt == '0') { pad = '0'; fmt++; }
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

int FormatString(char* out, int cap, const char* fmt, ...) {
    if (!out || cap <= 0) return 0;
    char* p = out;
    char* end = out + cap - 1;
    va_list ap;
    va_start(ap, fmt);
    AppendFmt(p, end, fmt, ap);
    va_end(ap);
    if (p <= end) *p = 0;
    return (int)(p - out);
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


static void Sanitize(char* s) {
    if (!s) return;
    for (; *s; s++) if (*s == '\r' || *s == '\n' || *s == '\t') *s = ' ';
}

bool KeyIs(const wchar_t* a, const wchar_t* b) { return a && b && lstrcmpW(a, b) == 0; }
bool KeyStarts(const wchar_t* s, const wchar_t* pref) {
    if (!s || !pref) return false;
    while (*pref) { if (*s != *pref) return false; s++; pref++; }
    return true;
}
bool KeyContains(const wchar_t* s, const wchar_t* sub) {
    if (!s || !sub) return false;
    int n = lstrlenW(sub);
    if (n == 0) return true;
    for (; *s; s++) {
        int i = 0; while (i < n && s[i] == sub[i]) i++;
        if (i == n) return true;
    }
    return false;
}

void WCatN(wchar_t* dst, int cap, const wchar_t* src) {
    if (!dst || cap <= 0 || !src) return;
    int len = lstrlenW(dst);
    if (len >= cap - 1) return;
    lstrcpynW(dst + len, src, cap - len);
}

static void AppendWChar(wchar_t*& p, wchar_t* end, wchar_t c) { if (p < end) *p++ = c; }
static void AppendWStr(wchar_t*& p, wchar_t* end, const wchar_t* s) {
    if (!s) s = L"(null)";
    while (*s && p < end) *p++ = *s++;
}
static void AppendWNum(wchar_t*& p, wchar_t* end, unsigned long long v, int width, wchar_t pad, int base, int upper) {
    wchar_t tmp[32]; int n = 0;
    if (v == 0) tmp[n++] = L'0';
    while (v && n < 30) {
        int d = (int)(v % (unsigned)base);
        tmp[n++] = (wchar_t)(d < 10 ? (L'0' + d) : ((upper ? L'A' : L'a') + d - 10));
        v /= (unsigned)base;
    }
    while (n < width && n < 30) tmp[n++] = pad;
    while (n > 0) AppendWChar(p, end, tmp[--n]);
}

void WFormatN(wchar_t* out, int cap, const wchar_t* fmt, ...) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (!fmt) return;
    wchar_t* p = out;
    wchar_t* end = out + cap - 1;
    va_list ap;
    va_start(ap, fmt);
    while (*fmt && p < end) {
        if (*fmt != L'%') { *p++ = *fmt++; continue; }
        fmt++;
        if (*fmt == L'%') { AppendWChar(p, end, L'%'); fmt++; continue; }
        wchar_t pad = L' '; int width = 0;
        if (*fmt == L'0') { pad = L'0'; fmt++; }
        while (*fmt >= L'0' && *fmt <= L'9') { width = width * 10 + (int)(*fmt - L'0'); fmt++; if (width > 30) width = 30; }
        while (*fmt == L'l' || *fmt == L'h' || *fmt == L'I' || *fmt == L'6' || *fmt == L'4') fmt++;
        wchar_t spec = *fmt ? *fmt++ : 0;
        switch (spec) {
            case L's': AppendWStr(p, end, va_arg(ap, const wchar_t*)); break;
            case L'd': case L'i': {
                int v = va_arg(ap, int);
                if (v < 0) { AppendWChar(p, end, L'-'); AppendWNum(p, end, (unsigned long long)(-(long long)v), width ? width - 1 : 0, pad, 10, 0); }
                else AppendWNum(p, end, (unsigned long long)v, width, pad, 10, 0);
                break;
            }
            case L'u': AppendWNum(p, end, va_arg(ap, unsigned int), width, pad, 10, 0); break;
            case L'x': AppendWNum(p, end, va_arg(ap, unsigned int), width, pad, 16, 0); break;
            case L'X': AppendWNum(p, end, va_arg(ap, unsigned int), width, pad, 16, 1); break;
            case L'c': AppendWChar(p, end, (wchar_t)va_arg(ap, int)); break;
            default:
                AppendWChar(p, end, L'%');
                if (spec) AppendWChar(p, end, spec);
                break;
        }
    }
    va_end(ap);
    *p = 0;
}

const MenuEvt* MenuEvtPickInitial(const MenuEvt* evts, int count, const wchar_t* preferredKey) {
    if (!evts || count <= 0) return nullptr;
    if (preferredKey && preferredKey[0]) {
        for (int i = 0; i < count; i++) if (KeyIs(evts[i].key, preferredKey)) return &evts[i];
    }
    return &evts[0];
}

const MenuEvt* MenuEvtPickNew(const MenuEvt* evts, int count, const wchar_t* currentKey) {
    if (!evts || count <= 0) return nullptr;
    const MenuEvt* found = nullptr;
    for (int i = 0; i < count; i++) {
        if (!KeyIs(evts[i].key, currentKey)) found = &evts[i];
    }
    return found;
}

bool LooksLikeTranslationKey(const wchar_t* s) {
    if (!s || !s[0]) return false;
    if (*s == L'$') s++;
    bool hasAlpha = false, hasUnderscore = false;
    int len = 0;
    for (; *s; s++) {
        wchar_t c = *s;
        if (c == L'_') { hasUnderscore = true; }
        else if (c >= L'A' && c <= L'Z') { hasAlpha = true; }
        else if (c >= L'0' && c <= L'9') { }
        else return false;
        if (++len > 96) return false;
    }
    return hasAlpha && hasUnderscore;
}
