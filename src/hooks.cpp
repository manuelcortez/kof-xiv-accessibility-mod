#include "hooks.h"
#include "config.h"
#include "text.h"
#include "speech.h"
#include "readers.h"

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
    wchar_t wr[1024];
    wr[0] = 0;
    bool haveRes = false;
    if (info && SafeMem((const char*)info + 0x18, &flags, 1) &&
        SafeMem((const char*)info + 0x08, &resBuf, sizeof(resBuf)) && resBuf) {
        const wchar_t* wdata = nullptr;
        if (SafeMem(resBuf, &wdata, sizeof(wdata)) && wdata) {
            haveRes = SafeReadWStr(wdata, wr, 1024);
        }
    }
    // Credits (09_Credits.gfx, screen 16): the movie fills its rows with literal
    // English text, so Translate() usually returns the key unchanged (and may
    // leave the result buffer untouched). Capture the three credit field types
    // regardless of the Translated flag and fall back to the key when needed.
    bool creditsField = (g_curScreenId == 16) &&
        (lstrcmpA(n8, "category_text") == 0 || lstrcmpA(n8, "job_text") == 0 ||
         lstrcmpA(n8, "name_text") == 0);
    // Gallery page numbers are plain digits (Translate returns them unchanged).
    bool galleryField = (g_curScreenId == 18) &&
        (lstrcmpA(n8, "page_text") == 0 || lstrcmpA(n8, "pages_text") == 0);
    if ((creditsField || galleryField) && (!haveRes || !wr[0]) && wk[0]) {
        lstrcpynW(wr, wk, 1024);
        haveRes = true;
    }
    if (haveRes && wr[0]) {
        char r8[3072];
        WideToUtf8(wr, r8, sizeof(r8));
        Sanitize(r8);
        // Real localised translation: flag Translated set and result differs from key
        // (works both for "$KEY" static fields and plain dynamic keys like NAME_KYO)
        bool real = (flags & 1) && wk[0] && r8[0] && lstrcmpW(wk, wr) != 0;
        if (real) Log("TR inst=\"%s\" key=\"%s\" -> \"%s\"", n8, k8, r8);
        if (real || creditsField || galleryField) FeedReader(n8, wk, wr);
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
static int g_lastGameParamId = -1;
static int g_lastGameParamArg1 = -1;
static int g_lastGameParamArg2 = -1;
static int g_lastGalleryId = -1;
static DWORD g_smLastVisQuery = 0;
static bool QueryScreenMenuOpen(void* wrapper);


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
        int id = -1, a1 = -1, a2 = -1;
        if (ReadGfxIntArg(args, 0, &id)) g_lastGameParamId = id;
        if (nargs >= 2) ReadGfxIntArg(args, 1, &a1);
        if (nargs >= 3) ReadGfxIntArg(args, 2, &a2);
        g_lastGameParamArg1 = a1;
        g_lastGameParamArg2 = a2;
    } else {
        g_lastGameParamId = -1;
        g_lastGameParamArg1 = -1;
        g_lastGameParamArg2 = -1;
    }
    if ((lstrcmpA(n, "GetGalleryLock") == 0 || lstrcmpA(n, "GetGalleryNew") == 0) && args && nargs >= 1) {
        int id = -1;
        if (ReadGfxIntArg(args, 0, &id)) g_lastGalleryId = id;
    } else {
        g_lastGalleryId = -1;
    }
    if (lstrcmpA(n, "ClearGalleryNew") == 0 && args && nargs >= 4) {
        int v[4] = { 0, 0, 0, 0 };
        bool ok = true;
        for (int i = 0; i < 4; i++) if (!ReadGfxIntArg(args, i, &v[i])) ok = false;
        if (ok) ReaderOnGalleryPage(v[0], v[1], v[2], v[3]);
    }
    if (lstrcmpA(n, "CallbackSystemMessage") == 0) {
        ReaderOnSystemMessageClose();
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
            ReaderSetBattleCaharaArg(v);
    }
    if (lstrcmpA(n, "SetKeyDataPrint") == 0 && args) {
        uint32_t t = 0; int32_t v = 0; bool okv = false;
        if (SafeMem(args, &t, 4) && (t & 0x1F) == 3 && SafeMem((const uint8_t*)args + 0x20, &v, 4)) okv = true;
        if (okv) ReaderOnSetKeyDataPrint((int)v);
    }
    if (lstrcmpA(n, "GetSerializedBindings") == 0) DumpBindings("GSB");
    if (lstrcmpA(n, "SetControllerSetting") == 0 && args && nargs >= 2) {
        int p1 = 0, p2 = 0;
        ReadGfxIntArg(args, 0, &p1);
        ReadGfxIntArg(args, 1, &p2);
        ReaderOnSetControllerSetting(p1, p2);
    }
    if (lstrcmpA(n, "SetResultTransitionMenu") == 0) ReaderOnSetResultTransitionMenu();
    if (lstrcmpA(n, "SetMyBustupCharacterNo") == 0 && g_curScreenId == 11) ReaderOnSetMyBustupCharacterNo();
    if (lstrcmpA(n, "SetTeamOrder") == 0 && args && nargs >= 4 && g_curScreenId == 12) {
        int vals[4] = { -1, -1, -1, -1 };
        for (int i = 0; i < 4; i++) if (!ReadGfxIntArg(args, i, &vals[i])) vals[i] = -1;
        ReaderOnSetTeamOrder(vals);
    }
    if (lstrcmpA(n, "PlaySoundSEByName") == 0 && args) {
        const uint8_t* p = (const uint8_t*)args;
        uint32_t type = 0; const void* sp = nullptr; char snd[128] = { 0 };
        if (SafeMem(p + 0x18, &type, 4) && (type & 0x1F) == 6) {
            if (type & 0x40) { void* h = nullptr; if (SafeMem(p + 0x20, &h, 8) && h) SafeMem(h, &sp, 8); }
            else SafeMem(p + 0x20, &sp, 8);
            if (sp) SafeReadStr((const char*)sp, snd, sizeof(snd));
        }
        if (snd[0]) ReaderOnSetSoundSE(snd);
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
            if (g_lastGameParamId == 4 && g_lastGameParamArg1 >= 0 && g_lastGameParamArg1 <= 1 &&
                g_lastGameParamArg2 >= 0 && g_lastGameParamArg2 <= 2) {
                uint32_t tv = 0; int32_t iv = 0;
                if (SafeMem((const uint8_t*)val + 0x18, &tv, 4) &&
                    ((tv & 0x1F) == 3 || (tv & 0x1F) == 4) &&
                    SafeMem((const uint8_t*)val + 0x20, &iv, 4)) {
                    ReaderSetOrderTeamId(g_lastGameParamArg1, g_lastGameParamArg2, (int)iv);
                }
            }
            char ls[64];
            if (ReadGfxStrValue(val, ls, sizeof(ls))) {
                if (g_lastGameParamId == 0x19 && ls[0]) ReaderSetResultRank(ls);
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
                ReaderSetBattleCaharaResult(v);
            }
        }
        if (lstrcmpA(g_lastExiName, "GetGalleryLock") == 0 && g_lastGalleryId >= 0) {
            uint32_t t = 0; uint8_t b = 0;
            if (SafeMem((const uint8_t*)val + 0x18, &t, 4) && (t & 0x1F) == 2 &&
                SafeMem((const uint8_t*)val + 0x20, &b, 1)) {
                ReaderSetGalleryLock(g_lastGalleryId, b & 1);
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
        if (lstrcmpA(n, "_root.SetContinueCount") == 0) ReaderOnSetContinueCount();
        if (lstrcmpA(n, "_root.SetTransitionMenu") == 0) ReaderOnSetTransitionMenu();
        if (lstrcmpA(n, "_root.callScreenMenuInit") == 0) ReaderOnCallScreenMenuInit();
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
            bool isSysMsg = (lstrcmpA(n, "_root.SetSystemMessage") == 0);
            if (isTelop || isSysMsg) {
                wchar_t clean[1024];
                if (ReadGfxStrArg(args, 0, raw, 1024)) {
                    bool rawKey = (raw[0] == L'$') || LooksLikeTranslationKey(raw);
                    if (isSysMsg) ReaderSetSystemMessageKey(raw, true);
                    bool waitKey = (isTelop && LooksLikeTranslationKey(raw)) || (isSysMsg && rawKey);
                    if (waitKey) {
                        // Translation key: the translated title_text arrives via TR.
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
    if (self && g_hooksAllowed && (ReaderScreenMenuQueryWanted() || lstrcmpA(n, "_root.callScreenMenuInit") == 0) &&
        (qnow - g_smLastVisQuery) >= 50) {
        g_smLastVisQuery = qnow;
        QueryScreenMenuOpen(self);
    }
}

typedef bool (*AvailFn)(void* self, const char* name);
static AvailFn g_availOrig = nullptr;
static char g_lastAvail[128] = { 0 };
static DWORD g_lastAvailTick = 0;
static int g_smVisLastLogged = -1;
static bool g_smVisAvailChecked = false;
static bool g_smVisAvail = false;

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
    ReaderSetScreenMenuVisible(open);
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


void InstallHooks() {
    if (!g_hooksAllowed) return;
    uint8_t* trampInvoke = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t* trampAvail  = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t* trampSetRet = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (trampInvoke && InstallThunkHook(RVA_INVOKE_THUNK, kSigInvokeThunk, trampInvoke, 128, (void*)&HookInvoke))
        g_invokeOrig = (InvokeFn)trampInvoke;
    if (trampAvail && InstallThunkHook(RVA_ISAVAIL_THUNK, kSigAvailThunk, trampAvail, 128, (void*)&HookIsAvailable))
        g_availOrig = (AvailFn)trampAvail;
    if (trampSetRet && InstallThunkHook(RVA_SETRET_THUNK, kSigSetRetThunk, trampSetRet, 128, (void*)&HookSetRet))
        g_setRetOrig = (SetRetFn)trampSetRet;
    uint8_t* trampScreen = (uint8_t*)VirtualAlloc(nullptr, 128, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (trampScreen && InstallAbsHook(RVA_SCREEN_LOAD, kSigScreenLoad, sizeof(kSigScreenLoad), 20,
                                      trampScreen, 128, (void*)&HookScreenLoad))
        g_screenLoadOrig = (ScreenLoadFn)trampScreen;
}

static DWORD s_nextScan = 0;
static DWORD s_nextRecheck = 0;
static int s_scans = 0;

void HooksTick(DWORD now) {
    if (!s_nextScan) { s_nextScan = now + 1500; s_nextRecheck = now + 3000; }
    if (now >= s_nextScan && s_scans < 20) {
        s_scans++;
        TryInstallVtableHooks();
        Log("SCAN #%d: tr=%d exi=%d fsc=%d", s_scans, g_trObj ? 1 : 0, g_exiObj ? 1 : 0, g_fscObj ? 1 : 0);
        s_nextScan = now + (s_scans < 6 ? 1000 : 4000);
    }
    if (now >= s_nextRecheck) {
        s_nextRecheck = now + 3000;
        if (g_trObj && !ObjStillHooked(g_trObj, g_trVt)) { Log("recheck: TranslatorImpl unhooked"); g_trObj = 0; }
        if (g_exiObj && !ObjStillHooked(g_exiObj, g_exiVt)) { Log("recheck: Exi unhooked"); g_exiObj = 0; }
        if (g_fscObj && !ObjStillHooked(g_fscObj, g_fscVt)) { Log("recheck: Fsc unhooked"); g_fscObj = 0; }
        if (!g_trObj || !g_exiObj || !g_fscObj) s_nextScan = now;
    }
}
