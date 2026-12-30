#include "readers.h"
#include "config.h"
#include "text.h"
#include "speech.h"
#include "gallery_data.h"

// ---- Menu reader state (Phase 3) -------------------------------------------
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
    WCat(tmp, L". ");
    WCat(tmp, out);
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
static int     g_orderTeamId[2][3] = { { -1, -1, -1 }, { -1, -1, -1 } };
static bool    g_orderMsgSeen = false;
static DWORD   g_orderTick = 0;
static bool    g_orderPending = false;
static bool    g_orderAnnounced = false;
static int     g_orderChosen[3] = { -1, -1, -1 };

static void OrderReset() {
    g_orderTitle[0] = 0;
    g_orderMsg[0] = 0;
    g_orderNameCount = 0;
    g_orderTeamId[0][0] = g_orderTeamId[0][1] = g_orderTeamId[0][2] = -1;
    g_orderTeamId[1][0] = g_orderTeamId[1][1] = g_orderTeamId[1][2] = -1;
    g_orderMsgSeen = false;
    g_orderTick = 0;
    g_orderPending = false;
    g_orderAnnounced = false;
    g_orderChosen[0] = g_orderChosen[1] = g_orderChosen[2] = -1;
}

static void OrderAppendSep(wchar_t* out, int cap) {
    if (!out || !out[0]) return;
    wchar_t last = out[lstrlenW(out) - 1];
    if (last == L'.' || last == L'!' || last == L'?' || last == L':') WCatN(out, cap, L" ");
    else WCatN(out, cap, L". ");
}

static void BuildOrderSpeech(wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (g_orderTitle[0]) lstrcpynW(out, g_orderTitle, cap);
    if (g_orderMsg[0]) {
        OrderAppendSep(out, cap);
        WCatN(out, cap, g_orderMsg);
    }
    // Prefer actual team member IDs captured from GetGameParam(4, team, slot).
    // This handles solo opponents (e.g. story bosses) where the remaining slots are -1
    // and avoids announcing placeholder names (duplicated Kyo entries).
    int ownCount = 0, rivalCount = 0;
    for (int i = 0; i < 3; i++) {
        if (g_orderTeamId[0][i] >= 0) ownCount++;
        if (g_orderTeamId[1][i] >= 0) rivalCount++;
    }
    bool useIds = (ownCount > 0 || rivalCount > 0);
    wchar_t ownNames[3][128];
    wchar_t rivalNames[3][128];
    ownNames[0][0] = rivalNames[0][0] = 0;
    if (useIds) {
        int oi = 0, ri = 0;
        for (int i = 0; i < 3; i++) {
            if (g_orderTeamId[0][i] >= 0 && oi < 3) lstrcpynW(ownNames[oi++], CharaIdName(g_orderTeamId[0][i]), 128);
            if (g_orderTeamId[1][i] >= 0 && ri < 3) lstrcpynW(rivalNames[ri++], CharaIdName(g_orderTeamId[1][i]), 128);
        }
        ownCount = oi; rivalCount = ri;
    }
    int half = g_orderNameCount;
    if (!useIds && g_orderNameCount >= 2 && (g_orderNameCount % 2) == 0) half = g_orderNameCount / 2;
    if (useIds || half > 0) {
        OrderAppendSep(out, cap);
        if ((useIds ? ownCount : half) == 3) {
            wchar_t p[1024];
            p[0] = 0;
            const wchar_t* a = useIds ? ownNames[2] : g_orderNames[2];
            const wchar_t* b = useIds ? ownNames[1] : g_orderNames[1];
            const wchar_t* c = useIds ? ownNames[0] : g_orderNames[0];
            WFormat(p, Tr(MSG_ORDER_PROMPT), a, b, c);
            WCatN(out, cap, p);
        } else {
            int cnt = useIds ? ownCount : half;
            WCatN(out, cap, Tr(MSG_ORDER_MYTEAM));
            WCatN(out, cap, L": ");
            for (int i = 0; i < cnt; i++) {
                if (i) WCatN(out, cap, L", ");
                WCatN(out, cap, useIds ? ownNames[i] : g_orderNames[i]);
            }
        }
    }
    int rCount = useIds ? rivalCount : (g_orderNameCount - half);
    if (rCount > 0) {
        OrderAppendSep(out, cap);
        WCatN(out, cap, Tr(MSG_ORDER_RIVALS));
        WCatN(out, cap, L": ");
        for (int i = 0; i < rCount; i++) {
            if (i) WCatN(out, cap, L", ");
            WCatN(out, cap, useIds ? rivalNames[i] : g_orderNames[half + i]);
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

// Credits screen (09_Credits.gfx, screen 16): all 344 rows are populated at load
// in row order, but most strings are literal text that Translate() returns
// unchanged. Capture every category/job/name field and rebuild the visual lines
// (job + name on the same row is announced as "Job: Name").
static wchar_t g_creditPendingJob[256] = { 0 };
static int     g_readerScreenId = -1;
static bool    g_creditCancelSpeech = false;
struct CreditLine { wchar_t text[512]; };
#define CREDIT_MAX_LINES 512
static CreditLine g_creditLines[CREDIT_MAX_LINES];
static int     g_creditCount = 0;
static int     g_creditRead = 0;
static bool    g_creditActive = false;
static bool    g_creditStarted = false;
static bool    g_creditCancelled = false;
static DWORD   g_creditLastTick = 0;
static DWORD   g_creditNextTick = 0;

static void CreditsReset() {
    g_creditPendingJob[0] = 0;
    g_creditCount = 0;
    g_creditRead = 0;
    g_creditActive = false;
    g_creditStarted = false;
    g_creditCancelled = false;
    g_creditLastTick = 0;
    g_creditNextTick = 0;
}

static void CreditsAddLine(const wchar_t* text) {
    if (!text || !text[0]) return;
    if (g_creditCount >= CREDIT_MAX_LINES) return;
    lstrcpynW(g_creditLines[g_creditCount].text, text, 512);
    g_creditCount++;
}

static void CreditsFlushPendingJob() {
    if (!g_creditPendingJob[0]) return;
    CreditsAddLine(g_creditPendingJob);
    g_creditPendingJob[0] = 0;
}

static void CreditsFeed(const char* inst, const wchar_t* text, DWORD now) {
    if (!text || !text[0]) return;
    if (!g_creditActive) {
        CreditsReset();
        g_creditActive = true;
    }
    g_creditLastTick = now;
    bool isCategory = (lstrcmpA(inst, "category_text") == 0);
    bool isJob = (lstrcmpA(inst, "job_text") == 0);
    bool isName = (lstrcmpA(inst, "name_text") == 0);
    if (isCategory) {
        CreditsFlushPendingJob();
        CreditsAddLine(text);
    } else if (isJob) {
        CreditsFlushPendingJob();
        lstrcpynW(g_creditPendingJob, text, 256);
    } else if (isName) {
        if (g_creditPendingJob[0]) {
            wchar_t line[512];
            line[0] = 0;
            lstrcpynW(line, g_creditPendingJob, 512);
            WCatN(line, 512, L": ");
            WCatN(line, 512, text);
            g_creditPendingJob[0] = 0;
            CreditsAddLine(line);
        } else {
            CreditsAddLine(text);
        }
    }
}

// ---- Gallery (11_Gallery.gfx, screen 18) ----------------------------------
// The movie populates all visible thumbnails at once and re-translates hidden
// fields when frames change, so raw title_text event order is noisy. We mirror
// the grid state from keyboard input + ClearGalleryNew arguments, capture lock
// states from GetGalleryLock and cache translated item strings by key.
static const int kGalItemNum[4][4] = {
    { 88, 19, 257, 71 }, { 29, 0, 0, 0 }, { 58, 3, 42, 0 }, { 10, 0, 0, 0 }
};
static const int kGalCatePageNum[4][4] = {
    { 5, 1, 13, 3 }, { 2, 0, 0, 0 }, { 3, 1, 3, 0 }, { 1, 0, 0, 0 }
};
static const int kGalPageNum[4] = { 22, 2, 7, 1 };
#define GAL_LOCK_MAX 700
static uint8_t g_galLocked[GAL_LOCK_MAX];

struct GalleryText { wchar_t key[256]; wchar_t text[512]; };
static GalleryText g_galTexts[192];
static int g_galTextCount = 0;

static bool g_galActive = false;
static bool g_galSystemModal = false;
static bool g_galSoundActive = false;
static bool g_galFullscreen = false;
static bool g_galMovieActive = false;
static bool g_galPageBusy = false;
static DWORD g_galPageBusyUntil = 0;
static int g_galTabId = 0, g_galCateId = 0, g_galPageIdx = 0, g_galPos = 0, g_galNextPos = 0;
static int g_galMinPos = 0, g_galMaxPos = 19;
static int g_galPosHist[4] = { 0, 0, 0, 0 };
static int g_galCateHist[4] = { 0, 0, 0, 0 };
static int g_galPageHist[4] = { 0, 0, 0, 0 };
static wchar_t g_galTab[128] = { 0 };
static wchar_t g_galCategory[128] = { 0 };
static wchar_t g_galPage[32] = { 0 };
static wchar_t g_galPages[32] = { 0 };
static wchar_t g_galModeMsg[512] = { 0 };
static bool g_galModeDirty = false;
static wchar_t g_galSoundBanner[256] = { 0 };
static wchar_t g_galSoundName[128] = { 0 };
static wchar_t g_galSoundLastBanner[256] = { 0 };
static bool g_galSoundDirty = false;
static bool g_galFocusDirty = false;
static bool g_galPageAnnounce = false;
static DWORD g_galEvtTick = 0;

// Pending translated system message (OpenSystemMessage / SetSystemMessage with a $KEY)
static wchar_t g_sysMsgKey[1024] = { 0 };
static wchar_t g_sysMsgText[1600] = { 0 };
static wchar_t g_sysMsgOpts[256] = { 0 };
static bool g_sysMsgTextPending = false;
static DWORD g_sysMsgTextTick = 0;
static bool g_sysMsgOpen = false;
static bool g_sysOptSeen[3] = { false, false, false };

static void GalleryNormalize(wchar_t* s) {
    if (!s) return;
    for (wchar_t* p = s; *p; p++) {
        if (*p == 0x3000 || *p == 0x00A0) *p = L' ';
    }
    wchar_t* start = s;
    while (*start == L' ') start++;
    if (start != s) {
        wchar_t* d = s;
        while (*start) *d++ = *start++;
        *d = 0;
    }
    int n = lstrlenW(s);
    while (n > 0 && s[n - 1] == L' ') s[--n] = 0;
}

static void GalleryCopyNormalized(wchar_t* dst, int cap, const wchar_t* src) {
    if (!dst || cap <= 0) return;
    dst[0] = 0;
    if (!src) return;
    lstrcpynW(dst, src, cap);
    GalleryNormalize(dst);
}

static bool GalleryTabKey(const wchar_t* key) {
    return KeyIs(key, L"$GALLERY_TAB_ITEM") || KeyIs(key, L"$GALLERY_TAB_MOVIE") ||
           KeyIs(key, L"$GALLERY_TAB_SOUND") || KeyIs(key, L"$GALLERY_TAB_ARTWORK");
}

static bool GalleryCategoryKey(const wchar_t* key) {
    return KeyStarts(key, L"$GALLERY_CATEGORY_") || KeyStarts(key, L"$GALLERY_TAB_MOVIE");
}

static int GalleryPrevCatePages(int tab, int cate) {
    int p = 0;
    for (int i = 0; i < cate && i < 4; i++) p += kGalCatePageNum[tab][i];
    return p;
}

static int GalleryPageLen(int tab, int cate) {
    return ((tab == 2 && (cate == 0 || cate == 1)) || (tab == 0 && cate == 3)) ? 24 : 20;
}

static int GalleryLineNum(int tab, int cate) {
    return GalleryPageLen(tab, cate) == 24 ? 6 : 4;
}

static int GalleryCateCount(int tab) {
    int n = 0;
    while (n < 4 && kGalItemNum[tab][n] > 0) n++;
    return n;
}

static void GalleryBounds(int tab, int cate, int pageIdx, int* minp, int* maxp) {
    int local = pageIdx - GalleryPrevCatePages(tab, cate);
    if (local < 0) local = 0;
    int len = GalleryPageLen(tab, cate);
    int total = kGalItemNum[tab][cate];
    int mn = local * len;
    if (mn < 0) mn = 0;
    if (mn > total - 1) mn = total > 0 ? total - 1 : 0;
    int mx = mn + len - 1;
    if (mx >= total) mx = total - 1;
    if (mx < mn) mx = mn;
    if (minp) *minp = mn;
    if (maxp) *maxp = mx;
}

static int GalleryMemberSelectNo(int i) {
    switch (i) {
        case 9: return 10;
        case 10: return 11;
        case 11: return 9;
        case 42: return 44;
        case 43: return 42;
        case 44: return 43;
        default: return i;
    }
}

static int GalleryItemId(int tab, int cate, int index) {
    if (index < 0) return -1;
    if (tab == 0) {
        static const int base[4] = { 0, 88, 107, 364 };
        if (cate < 0 || cate > 3) return -1;
        return base[cate] + index;
    }
    if (tab == 1) return 450 + index;
    if (tab == 2) {
        if (cate == 0) {
            if (index >= 50 && index <= 57) {
                static const int ex[8] = { 587, 588, 589, 590, 618, 619, 620, 621 };
                return ex[index - 50];
            }
            return 500 + GalleryMemberSelectNo(index);
        }
        if (cate == 1) return 550 + index;
        if (cate == 2) {
            if (index < 26) return 553 + index;
            if (index < 34) return 579 + (index - 26);
            return 610 + (index - 34);
        }
        return -1;
    }
    if (tab == 3) return 600 + index;
    return -1;
}

static bool GalleryIndexLocked(int tab, int cate, int index) {
    int id = GalleryItemId(tab, cate, index);
    if (id < 0 || id >= GAL_LOCK_MAX) return false;
    return g_galLocked[id] != 0;
}

static void GalleryItemKey(int tab, int cate, int index, wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    if (index < 0) return;
    if (tab == 0) {
        const wchar_t* p = L"$GALLERY_MESSAGE_ICON";
        if (cate == 0 || cate == 2) p = L"$GALLERY_MESSAGE_ILLUSTRATION";
        else if (cate == 1) p = L"$GALLERY_MESSAGE_POSTER";
        WFormatN(out, cap, L"%s|\u3000%03d", p, index + 1);
    } else if (tab == 1) {
        if (index < (int)(sizeof(kGalleryMovieKeys) / sizeof(kGalleryMovieKeys[0])))
            lstrcpynW(out, kGalleryMovieKeys[index], cap);
    } else if (tab == 2) {
        if (cate == 0 && index < (int)(sizeof(kGalleryCharaKeys) / sizeof(kGalleryCharaKeys[0])))
            lstrcpynW(out, kGalleryCharaKeys[index], cap);
        else if (cate == 1 && index < (int)(sizeof(kGallerySystemVoiceKeys) / sizeof(kGallerySystemVoiceKeys[0])))
            lstrcpynW(out, kGallerySystemVoiceKeys[index], cap);
        else if (cate == 2 && index < (int)(sizeof(kGalleryBgmKeys) / sizeof(kGalleryBgmKeys[0])))
            lstrcpynW(out, kGalleryBgmKeys[index], cap);
    } else if (tab == 3) {
        WFormatN(out, cap, L"$GALLERY_ARTWORK_MESSAGE|\u3000%03d", index + 1);
    }
}

static void GalleryCacheClear() { g_galTextCount = 0; }

static void GalleryCachePut(const wchar_t* key, const wchar_t* text) {
    if (!key || !key[0] || !text || !text[0]) return;
    for (int i = 0; i < g_galTextCount; i++) {
        if (lstrcmpW(g_galTexts[i].key, key) == 0) {
            GalleryCopyNormalized(g_galTexts[i].text, 512, text);
            return;
        }
    }
    if (g_galTextCount < (int)(sizeof(g_galTexts) / sizeof(g_galTexts[0]))) {
        GalleryText& e = g_galTexts[g_galTextCount++];
        lstrcpynW(e.key, key, 256);
        GalleryCopyNormalized(e.text, 512, text);
    }
}

static const wchar_t* GalleryCacheGet(const wchar_t* key) {
    if (!key || !key[0]) return nullptr;
    for (int i = 0; i < g_galTextCount; i++)
        if (lstrcmpW(g_galTexts[i].key, key) == 0) return g_galTexts[i].text;
    return nullptr;
}

static void GalleryReset() {
    memset(g_galLocked, 0, sizeof(g_galLocked));
    g_galTextCount = 0;
    g_galActive = false;
    g_galSystemModal = false;
    g_galSoundActive = false;
    g_galFullscreen = false;
    g_galMovieActive = false;
    g_galPageBusy = false;
    g_galPageBusyUntil = 0;
    g_galTabId = g_galCateId = g_galPageIdx = g_galPos = 0;
    g_galNextPos = 0;
    g_galMinPos = 0; g_galMaxPos = 19;
    for (int i = 0; i < 4; i++) { g_galPosHist[i] = 0; g_galCateHist[i] = 0; g_galPageHist[i] = 0; }
    g_galTab[0] = g_galCategory[0] = g_galPage[0] = g_galPages[0] = 0;
    g_galModeMsg[0] = 0; g_galModeDirty = false;
    g_galSoundBanner[0] = g_galSoundName[0] = g_galSoundLastBanner[0] = 0;
    g_galSoundDirty = false;
    g_galFocusDirty = false;
    g_galPageAnnounce = false;
    g_galEvtTick = 0;
}

static void GalleryShowPageCore() {
    if (g_galTabId < 0 || g_galTabId > 3) g_galTabId = 0;
    int cateCount = GalleryCateCount(g_galTabId);
    if (g_galCateId < 0) g_galCateId = 0;
    if (g_galCateId >= cateCount) g_galCateId = cateCount - 1;
    if (g_galPageIdx < 0) g_galPageIdx = 0;
    if (g_galPageIdx >= kGalPageNum[g_galTabId]) g_galPageIdx = kGalPageNum[g_galTabId] - 1;
    int minp = 0, maxp = 0;
    GalleryBounds(g_galTabId, g_galCateId, g_galPageIdx, &minp, &maxp);
    g_galMinPos = minp; g_galMaxPos = maxp;
    if (g_galNextPos >= 0) {
        if (g_galNextPos > maxp - minp) g_galNextPos = maxp - minp;
        g_galPos = g_galNextPos;
        g_galNextPos = -1;
    }
    if (g_galPos < 0) g_galPos = 0;
    if (g_galPos > maxp - minp) g_galPos = maxp - minp;
}

static void GalleryBuildFocusText(wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    int index = g_galMinPos + g_galPos;
    if (index < 0) index = 0;
    if (GalleryIndexLocked(g_galTabId, g_galCateId, index)) {
        lstrcpynW(out, Tr(MSG_GALLERY_LOCKED), cap);
        return;
    }
    wchar_t key[256];
    GalleryItemKey(g_galTabId, g_galCateId, index, key, 256);
    const wchar_t* txt = GalleryCacheGet(key);
    if (txt && txt[0]) {
        lstrcpynW(out, txt, cap);
        return;
    }
    if (key[0]) {
        const wchar_t* p = key;
        if (*p == L'$') p++;
        lstrcpynW(out, p, cap);
    }
}

static void GalleryCurposUpdateMirror(int newpos, int line, int minp, int maxp, int total) {
    int old = g_galPos;
    g_galPos = newpos;
    if (newpos < 0) {
        g_galNextPos = old % line;
        if (minp == 0) g_galCateId--;
        g_galPageIdx--;
        GalleryShowPageCore();
        g_galPageAnnounce = true;
    } else if (newpos > maxp - minp) {
        g_galNextPos = old % line;
        if (maxp == total - 1) g_galCateId++;
        g_galPageIdx++;
        GalleryShowPageCore();
        g_galPageAnnounce = true;
    }
    g_galFocusDirty = true;
}

static void GalleryMoveUnlocked(int dir) {
    int tab = g_galTabId, cate = g_galCateId;
    int total = kGalItemNum[tab][cate];
    if (total <= 0) return;
    int cur = g_galMinPos + g_galPos;
    if (cur < 0) cur = 0;
    if (cur >= total) cur = total - 1;
    int idx = cur;
    for (int guard = 0; guard < total; guard++) {
        if (dir < 0) idx = (idx == 0) ? total - 1 : idx - 1;
        else idx = (idx == total - 1) ? 0 : idx + 1;
        if (!GalleryIndexLocked(tab, cate, idx)) break;
    }
    int len = GalleryPageLen(tab, cate);
    int local = idx / len;
    g_galPageIdx = GalleryPrevCatePages(tab, cate) + local;
    g_galMinPos = local * len;
    g_galMaxPos = g_galMinPos + len - 1;
    if (g_galMaxPos >= total) g_galMaxPos = total - 1;
    g_galPos = idx - g_galMinPos;
    g_galNextPos = -1;
    g_galFocusDirty = true;
}

static bool GalleryHandleKey(int vk) {
    bool handled = false;
    EnterCriticalSection(&g_speechCs);
    if (g_galActive && g_curScreenId == 18) {
        DWORD now = GetTickCount();
        if (g_galSystemModal) {
            handled = true;
        } else if (now < g_galPageBusyUntil) {
            handled = true;
        } else if (g_galSoundActive || g_galFullscreen) {
            if (!g_galMovieActive && (vk == 0x21 || vk == 0x22)) {
                GalleryMoveUnlocked(vk == 0x21 ? -1 : 1);
                g_galEvtTick = now;
            }
            handled = true;
        } else if (g_galMovieActive) {
            handled = true;
        } else if (vk >= 0x25 && vk <= 0x28) {
            int line = GalleryLineNum(g_galTabId, g_galCateId);
            int total = kGalItemNum[g_galTabId][g_galCateId];
            int minp = g_galMinPos, maxp = g_galMaxPos;
            int newpos = g_galPos;
            if (vk == 0x25) {
                int local = g_galPageIdx - GalleryPrevCatePages(g_galTabId, g_galCateId);
                if (g_galPos < line && g_galCateId == 0 && local == 0) {
                    handled = true;
                } else {
                    newpos = g_galPos - line;
                }
            } else if (vk == 0x27) {
                newpos = g_galPos + line;
                if (newpos > maxp - minp && ((maxp - minp) / line) == (newpos / line))
                    newpos = maxp - minp;
                if (newpos > maxp - minp && g_galPageIdx >= kGalPageNum[g_galTabId] - 1) {
                    handled = true;
                }
            } else if (vk == 0x26) {
                if (g_galPos % line == 0) newpos = g_galPos + line - 1;
                else newpos = g_galPos - 1;
                while (minp + newpos > maxp) --newpos;
            } else {
                if (g_galPos % line == line - 1) newpos = g_galPos - (line - 1);
                else newpos = g_galPos + 1;
                if (minp + newpos > maxp) newpos = line * (newpos / line);
            }
            if (!handled) {
                GalleryCurposUpdateMirror(newpos, line, minp, maxp, total);
                g_galEvtTick = now;
                handled = true;
            }
        } else if (vk == 0x21 || vk == 0x22) {
            int oldtab = g_galTabId;
            g_galPosHist[oldtab] = g_galPos;
            g_galCateHist[oldtab] = g_galCateId;
            g_galPageHist[oldtab] = g_galPageIdx;
            int nt = (oldtab + (vk == 0x21 ? 3 : 1)) % 4;
            g_galTabId = nt;
            g_galPos = g_galPosHist[nt];
            g_galCateId = g_galCateHist[nt];
            g_galPageIdx = g_galPageHist[nt];
            g_galNextPos = -1;
            GalleryShowPageCore();
            g_galPageAnnounce = true;
            g_galFocusDirty = true;
            g_galEvtTick = now;
            handled = true;
        } else if (vk == 0x24 || vk == 0x23) {
            if (g_galTabId == 1 || g_galTabId == 3) {
                handled = true;
            } else if (vk == 0x24) {
                int first = GalleryPrevCatePages(g_galTabId, g_galCateId);
                if (g_galPageIdx == first && g_galCateId == 0) {
                    handled = true;
                } else {
                    if (g_galPageIdx == first) {
                        g_galCateId--;
                        g_galNextPos = 0;
                        g_galPageIdx = GalleryPrevCatePages(g_galTabId, g_galCateId);
                    } else {
                        g_galNextPos = 0;
                        g_galPageIdx = first;
                    }
                    GalleryShowPageCore();
                    g_galPageAnnounce = true;
                    g_galFocusDirty = true;
                    g_galEvtTick = now;
                    handled = true;
                }
            } else {
                if (g_galCateId < GalleryCateCount(g_galTabId) - 1) {
                    g_galCateId++;
                    g_galNextPos = 0;
                    g_galPageIdx = GalleryPrevCatePages(g_galTabId, g_galCateId);
                    GalleryShowPageCore();
                    g_galPageAnnounce = true;
                    g_galFocusDirty = true;
                    g_galEvtTick = now;
                }
                handled = true;
            }
        }
    }
    LeaveCriticalSection(&g_speechCs);
    return handled;
}

void ReaderOnGalleryPage(int tab, int cate, int minpos, int maxpos) {
    if (tab < 0 || tab > 3 || cate < 0 || cate > 3) return;
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_speechCs);
    if (!g_galActive) {
        GalleryReset();
        g_galActive = true;
    }
    g_galTabId = tab;
    g_galCateId = cate;
    int len = GalleryPageLen(tab, cate);
    int local = (len > 0) ? (minpos / len) : 0;
    g_galPageIdx = GalleryPrevCatePages(tab, cate) + local;
    g_galMinPos = minpos;
    g_galMaxPos = maxpos;
    GalleryCacheClear();
    int cnt = maxpos - minpos + 1;
    if (cnt < 1) cnt = 1;
    if (g_galPos < 0) g_galPos = 0;
    if (g_galPos >= cnt) g_galPos = cnt - 1;
    g_galPageBusy = true;
    g_galPageBusyUntil = now + 260;
    g_galPageAnnounce = true;
    g_galFocusDirty = true;
    g_galEvtTick = now;
    LeaveCriticalSection(&g_speechCs);
}

void ReaderSetGalleryLock(int id, int locked) {
    if (id < 0 || id >= GAL_LOCK_MAX) return;
    EnterCriticalSection(&g_speechCs);
    g_galLocked[id] = locked ? 1 : 0;
    LeaveCriticalSection(&g_speechCs);
}

void ReaderSetSystemMessageKey(const wchar_t* key, bool open) {
    EnterCriticalSection(&g_speechCs);
    g_sysMsgOpen = open;
    if (open) {
        g_sysMsgOpts[0] = 0;
        g_sysOptSeen[0] = g_sysOptSeen[1] = g_sysOptSeen[2] = false;
    }
    if (key && key[0] == L'$') lstrcpynW(g_sysMsgKey, key, 1024);
    else g_sysMsgKey[0] = 0;
    if (open && g_galActive) g_galSystemModal = true;
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSystemMessageClose() {
    DWORD now = GetTickCount();
    EnterCriticalSection(&g_speechCs);
    g_sysMsgOpen = false;
    g_sysMsgKey[0] = 0;
    if (g_galActive) {
        g_galSystemModal = false;
        g_galPageAnnounce = true;
        g_galFocusDirty = true;
        g_galEvtTick = now;
    }
    LeaveCriticalSection(&g_speechCs);
}

static bool GalleryFeed(const char* inst, const wchar_t* keyW, const wchar_t* clean, DWORD now) {
    if (!inst || !clean) return false;
    wchar_t key[160] = { 0 };
    if (keyW) lstrcpynW(key, keyW, 160);
    bool isTitle = (lstrcmpA(inst, "title_text") == 0);
    bool isField = (lstrcmpA(inst, "textField") == 0);
    bool isFieldLine = (lstrcmpA(inst, "textField_line") == 0);
    bool isPage = (lstrcmpA(inst, "page_text") == 0 || lstrcmpA(inst, "pages_text") == 0);
    bool isBanner = (lstrcmpA(inst, "banner_text") == 0);
    bool isDataName = (lstrcmpA(inst, "data_name_text") == 0);
    if (!isTitle && !isField && !isFieldLine && !isPage && !isBanner && !isDataName) return false;

    if (!g_galActive) {
        GalleryReset();
        g_galActive = true;
    }
    if (isPage) {
        wchar_t v[32];
        GalleryCopyNormalized(v, 32, clean);
        if (lstrcmpA(inst, "page_text") == 0) lstrcpynW(g_galPage, v, 32);
        else lstrcpynW(g_galPages, v, 32);
        g_galEvtTick = now;
        return true;
    }
    if (isBanner) {
        wchar_t v[256];
        GalleryCopyNormalized(v, 256, clean);
        if (!g_galSoundActive) g_galSoundLastBanner[0] = 0;
        g_galSoundActive = true;
        g_galFullscreen = false;
        lstrcpynW(g_galSoundBanner, v, 256);
        g_galSoundDirty = true;
        g_galEvtTick = now;
        return true;
    }
    if (isDataName) {
        if (!g_galSoundActive) g_galSoundLastBanner[0] = 0;
        g_galSoundActive = true;
        g_galFullscreen = false;
        GalleryCopyNormalized(g_galSoundName, 128, clean);
        g_galSoundDirty = true;
        g_galEvtTick = now;
        return true;
    }
    if (isTitle) {
        if (keyW && keyW[0]) GalleryCachePut(keyW, clean);
        g_galEvtTick = now;
        return true;
    }
    if (GalleryTabKey(key)) {
        if (isFieldLine) {
            GalleryCopyNormalized(g_galTab, 128, clean);
            g_galPageAnnounce = true;
            g_galSoundActive = false;
            g_galFullscreen = false;
            g_galMovieActive = false;
            g_galEvtTick = now;
        }
        return true;
    }
    if (GalleryCategoryKey(key) && isField) {
        GalleryCopyNormalized(g_galCategory, 128, clean);
        g_galPageAnnounce = true;
        g_galEvtTick = now;
        return true;
    }
    if (KeyStarts(key, L"$GUIDE_S_")) {
        if (KeyStarts(key, L"$GUIDE_S_UDLR_BTN_SELECT")) {
            bool wasModal = g_galSoundActive || g_galFullscreen || g_galMovieActive;
            g_galSoundActive = false;
            g_galFullscreen = false;
            g_galMovieActive = false;
            if (wasModal) {
                g_galFocusDirty = true;
                g_galEvtTick = now;
            }
        } else if (KeyStarts(key, L"$GUIDE_S_LR_BTN_SELECT")) {
            if (!g_galSoundActive) g_galSoundLastBanner[0] = 0;
            g_galSoundActive = true;
            g_galFullscreen = false;
        } else if (KeyStarts(key, L"$GUIDE_S_CANCEL_BACK|")) {
            g_galFullscreen = true;
            g_galSoundActive = false;
            wchar_t m[512];
            m[0] = 0;
            WCatN(m, 512, Tr(MSG_GALLERY_FULLSCREEN));
            if (clean[0]) { WCatN(m, 512, L". "); WCatN(m, 512, clean); }
            lstrcpynW(g_galModeMsg, m, 512);
            g_galModeDirty = true;
        } else if (KeyIs(key, L"$GUIDE_S_CANCEL_BACK")) {
            g_galMovieActive = true;
            g_galSoundActive = false;
            g_galFullscreen = false;
            wchar_t m[512];
            m[0] = 0;
            WCatN(m, 512, Tr(MSG_GALLERY_MOVIE));
            if (clean[0]) { WCatN(m, 512, L". "); WCatN(m, 512, clean); }
            lstrcpynW(g_galModeMsg, m, 512);
            g_galModeDirty = true;
        }
        g_galEvtTick = now;
        return true;
    }
    g_galEvtTick = now;
    return true;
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
typedef MenuEvt ResEvt;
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
typedef MenuEvt HandicapEvt;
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

static void ResultScoreReset() {
    g_resScoreCount = 0;
    g_resScoreTick = 0;
    g_resScoreDirty = false;
    g_resScoreAnnounced = false;
    g_resultUnit[0] = 0;
    g_resultRank[0] = 0;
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
typedef MenuEvt ServiceEvt;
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
typedef MenuEvt SmEvt;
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
        WCatN(out, cap, L". ");
        lstrcpynW(g_cmdLastSpokenSection, m.section, 128);
    }
    int n = lstrlenW(out);
    lstrcpynW(out + n, m.name, cap - n);
    if (m.cmd[0]) {
        WCatN(out, cap, L". ");
        WCatN(out, cap, m.cmd);
    }
    wchar_t pos[64];
    WFormat(pos, Tr(MSG_CMD_POS), idx + 1, g_cmdMoveCount);
    WCatN(out, cap, pos);
}

static void CmdBuildOpenSpeech(wchar_t* out, int cap) {
    if (!out || cap <= 0) return;
    out[0] = 0;
    lstrcpynW(out, Tr(MSG_CMD_OPEN), cap);
    int idx = (g_lastBattleCaharaArg == 1) ? g_battleCaharaNo[1] : g_battleCaharaNo[0];
    if (idx >= 0 && idx < g_cmdRosterCount && g_cmdRosterName[idx][0]) {
        WCatN(out, cap, L". ");
        WCatN(out, cap, g_cmdRosterName[idx]);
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
            if (m.cmd[0]) { WCat(m.cmd, L" "); WCat(m.cmd, clean); }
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
            if (name[0]) { WCat(msg, L". "); WCat(msg, name); }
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


// Feed translated UI text from TranslatorImpl::Translate
void FeedReader(const char* inst, const wchar_t* keyW, const wchar_t* rawResult) {
    if (!rawResult || !rawResult[0]) return;
    wchar_t clean[1024];
    CleanText(rawResult, clean, 1024);
    if (!clean[0]) return;
    DWORD now = GetTickCount();
    bool sysMsgMatch = false;
    if (lstrcmpA(inst, "title_text") == 0 && keyW && keyW[0]) {
        EnterCriticalSection(&g_speechCs);
        if (g_sysMsgKey[0] && lstrcmpW(keyW, g_sysMsgKey) == 0) {
            lstrcpynW(g_sysMsgText, clean, 1600);
            g_sysMsgTextPending = true;
            g_sysMsgTextTick = now;
            g_sysMsgKey[0] = 0;
            sysMsgMatch = true;
        }
        LeaveCriticalSection(&g_speechCs);
    }
    if (sysMsgMatch) return;
    {
        bool sysOpt = false;
        EnterCriticalSection(&g_speechCs);
        if (g_sysMsgOpen && lstrcmpA(inst, "textField") == 0) {
            int oi = -1;
            if (KeyIs(keyW, L"$COMMON_YES")) oi = 0;
            else if (KeyIs(keyW, L"$COMMON_NO")) oi = 1;
            else if (KeyIs(keyW, L"$COMMON_OK")) oi = 2;
            if (oi >= 0 && !g_sysOptSeen[oi] && clean[0]) {
                g_sysOptSeen[oi] = true;
                if (g_sysMsgOpts[0]) WCatN(g_sysMsgOpts, 256, L", ");
                WCatN(g_sysMsgOpts, 256, clean);
            }
            if (oi >= 0) sysOpt = true;
        }
        LeaveCriticalSection(&g_speechCs);
        if (sysOpt) return;
    }
    if (g_curScreenId == 16) {
        // Credits fields are literal text from the movie; never treat them as a
        // dialogue speaker or menu description.
        if (lstrcmpA(inst, "category_text") == 0 || lstrcmpA(inst, "job_text") == 0 ||
            lstrcmpA(inst, "name_text") == 0) {
            EnterCriticalSection(&g_speechCs);
            CreditsFeed(inst, clean, now);
            LeaveCriticalSection(&g_speechCs);
            return;
        }
    }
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

    if (g_curScreenId == 18) {
        EnterCriticalSection(&g_speechCs);
        bool handled = GalleryFeed(inst, keyW, clean, now);
        LeaveCriticalSection(&g_speechCs);
        if (handled) return;
    }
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
            g_orderMsgSeen = false;
            g_orderChosen[0] = g_orderChosen[1] = g_orderChosen[2] = -1;
            lstrcpynW(g_orderTitle, clean, 128);
            g_orderPending = true; g_orderAnnounced = false; g_orderTick = now;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (isDescField && KeyIs(keyCopy, L"$ORDER_MESSAGE")) {
            lstrcpynW(g_orderMsg, clean, 512);
            g_orderMsgSeen = true;
            g_orderPending = true; g_orderTick = now;
            LeaveCriticalSection(&g_speechCs);
            return;
        }
        if (isNameText && (KeyStarts(keyCopy, L"NAME_") || KeyStarts(keyCopy, L"FULLNAME_"))) {
            // Before $ORDER_MESSAGE the boss screen may emit a boss-name label; ignore it.
            if (g_orderMsgSeen) {
                // Both teams can share characters (e.g. mirror teams), so duplicates are valid.
                if (g_orderNameCount < 8) lstrcpynW(g_orderNames[g_orderNameCount++], clean, 128);
                g_orderPending = true; g_orderTick = now;
            }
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
                    WCat(g_msgPending, L". ");
                    int pos2 = lstrlenW(g_msgPending);
                    lstrcpynW(g_msgPending + pos2, clean, 1600 - pos2);
                }
            } else {
                g_msgPending[0] = 0;
                if (g_speakerName[0] && (now - g_speakerTick) < 700) {
                    lstrcpynW(g_msgPending, g_speakerName, 1600);
                    WCat(g_msgPending, L". ");
                    WCat(g_msgPending, clean);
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
            WCat(msg, g_bcFocusLabel[0] ? g_bcFocusLabel : Tr(MSG_BC_ACTION));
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

void OnPhysicalKeyDown(int vk) {
    if (vk <= 0) return;
    if (g_curScreenId == 18 && g_galActive) {
        if (GalleryHandleKey(vk)) return;
    }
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
        WCat(msg, Tr(MSG_BC_ASSIGNED));
        WCat(msg, label);
        Speak(msg, true, true);
        Log("BC assign vk=0x%x -> %ls", vk, label);
    } else if (cleared) {
        wchar_t msg[400];
        msg[0] = 0;
        lstrcpynW(msg, Tr(MSG_BC_CLEAR), 400);
        WCat(msg, label);
        Speak(msg, true, true);
        Log("BC clear -> %ls", label);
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
void OnScreenChanged(int screenId, DWORD now) {
    if (ScreenIsOverlay(screenId)) return;
    if (g_readerScreenId == 16 && screenId != 16) {
        // Leaving credits: drop the remaining queued credit lines and silence TTS.
        g_creditCancelSpeech = true;
    }
    g_readerScreenId = screenId;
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
    CreditsReset();
    GalleryReset();
    if (screenId == 18) g_galActive = true;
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



// ---- Unified speech assembly for the worker loop --------------------------
bool ReaderFlush(wchar_t* out, int outCap, bool* nonInterrupt, DWORD now) {
    bool doSpeak = false;
    bool speakNonInterrupt = false;
    if (out && outCap > 0) out[0] = 0;
    EnterCriticalSection(&g_speechCs);
            if (g_creditCancelSpeech) {
                g_creditCancelSpeech = false;
                SpeechSilence();
            }
            if (g_smClosePending && (now - g_smCloseTick) >= 150) SmClose();
            // Telop / story subtitles
            if (g_telopPendingValid && (now - g_telopPendingTick) >= 20) {
                lstrcpynW(out, g_telopPendingMsg, 1900);
                g_telopPendingValid = false;
                doSpeak = out[0] != 0;
            }
            if (!doSpeak && g_sysMsgTextPending && (now - g_sysMsgTextTick) >= 20) {
                lstrcpynW(out, g_sysMsgText, 1900);
                if (g_sysMsgOpts[0]) {
                    WCatN(out, 1900, Tr(MSG_DIALOG_OPTIONS));
                    WCatN(out, 1900, g_sysMsgOpts);
                }
                g_sysMsgTextPending = false;
                doSpeak = out[0] != 0;
            }
            // Credits roll: emit reconstructed lines in visual order, without
            // interrupting the previous line (nonInterrupt=true queues them).
            if (!doSpeak && g_creditActive && !g_creditCancelled &&
                (now - g_creditLastTick) >= 250) {
                if (g_creditPendingJob[0]) CreditsFlushPendingJob();
                if (g_creditRead < g_creditCount && now >= g_creditNextTick) {
                    if (!g_creditStarted) {
                        g_creditStarted = true;
                        Log("CREDITS lines=%d", g_creditCount);
                    }
                    lstrcpynW(out, g_creditLines[g_creditRead].text, 1900);
                    g_creditRead++;
                    if (out[0]) {
                        doSpeak = true;
                        speakNonInterrupt = true;
                        g_lastSpokenTick = 0; // credits lines may legitimately repeat
                        g_creditNextTick = now + 80;
                    }
                }
            }
            // Gallery: announce after a quiet period; page_load waits for the
            // 0.2s page_change_flg window and for the title translations.
            if (!doSpeak && g_curScreenId == 18 && g_galActive && !g_galSystemModal &&
                (!g_galPageBusy || now >= g_galPageBusyUntil) &&
                (now - g_galEvtTick) >= 120) {
                if (g_galModeDirty && g_galModeMsg[0]) {
                    lstrcpynW(out, g_galModeMsg, 1900);
                    g_galModeDirty = false;
                    doSpeak = out[0] != 0;
                } else if (g_galSoundDirty && (g_galSoundActive || g_galSoundName[0])) {
                    out[0] = 0;
                    bool bannerChanged = g_galSoundBanner[0] &&
                        lstrcmpW(g_galSoundBanner, g_galSoundLastBanner) != 0;
                    if (bannerChanged && g_galSoundBanner[0]) {
                        WCatN(out, outCap, g_galSoundBanner);
                        if (g_galSoundName[0]) WCatN(out, outCap, L". ");
                        lstrcpynW(g_galSoundLastBanner, g_galSoundBanner, 256);
                    }
                    if (g_galSoundName[0]) WCatN(out, outCap, g_galSoundName);
                    g_galSoundDirty = false;
                    doSpeak = out[0] != 0;
                } else if (g_galFocusDirty || g_galPageAnnounce) {
                    out[0] = 0;
                    if (g_galPageAnnounce) {
                        if (g_galTab[0]) { WCatN(out, outCap, g_galTab); WCatN(out, outCap, L". "); }
                        if (g_galCategory[0] && lstrcmpW(g_galCategory, g_galTab) != 0) {
                            WCatN(out, outCap, g_galCategory); WCatN(out, outCap, L". ");
                        }
                        if (g_galPage[0] && g_galPages[0]) {
                            wchar_t pg[128];
                            WFormat(pg, Tr(MSG_GALLERY_PAGE), g_galPage, g_galPages);
                            WCatN(out, outCap, pg);
                            WCatN(out, outCap, L". ");
                        }
                    }
                    wchar_t focus[512];
                    GalleryBuildFocusText(focus, 512);
                    if (focus[0]) WCatN(out, outCap, focus);
                    g_galFocusDirty = false;
                    g_galPageAnnounce = false;
                    doSpeak = out[0] != 0;
                    if (doSpeak) g_lastSpokenTick = 0; // always announce every focus move
                }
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
                        if (g_colorTitle[0]) WCat(sOut, g_colorTitle);
                        if (g_colorValue[0]) {
                            if (sOut[0]) WCat(sOut, L". ");
                            WCat(sOut, Tr(MSG_COLOR_LABEL));
                            WCat(sOut, g_colorValue);
                        }
                    }
                    if (g_clothesTitle[0] || g_clothesValue[0]) {
                        if (sOut[0]) WCat(sOut, L". ");
                        if (g_clothesTitle[0]) WCat(sOut, g_clothesTitle);
                        if (g_clothesValue[0]) {
                            if (g_clothesTitle[0]) WCat(sOut, L". ");
                            WCat(sOut, g_clothesValue);
                        }
                    }
                } else {
                    if (colorChanged) {
                        WCat(sOut, Tr(MSG_COLOR_LABEL));
                        WCat(sOut, g_colorValue);
                    }
                    if (clothesChanged) {
                        if (sOut[0]) WCat(sOut, L". ");
                        if (g_clothesTitle[0]) {
                            WCat(sOut, g_clothesTitle);
                            WCat(sOut, L". ");
                        }
                        WCat(sOut, g_clothesValue);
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
                    if (g_cmdCharName[0]) { WCatN(out, outCap, g_cmdCharName); WCatN(out, outCap, L". "); }
                    if (g_cmdPageTitle[0]) {
                        WCatN(out, outCap, g_cmdPageTitle); WCatN(out, outCap, L". ");
                        g_cmdLastSpokenSection[0] = 0;
                    } else if (g_cmdMoves[0].section[0]) {
                        WCatN(out, outCap, g_cmdMoves[0].section); WCatN(out, outCap, L". ");
                        lstrcpynW(g_cmdLastSpokenSection, g_cmdMoves[0].section, 128);
                    }
                    wchar_t cntbuf[64];
                    if (g_cmdMoveCount == 1) lstrcpynW(cntbuf, Tr(MSG_CMD_ONE_MOVE), 64);
                    else WFormat(cntbuf, Tr(MSG_CMD_N_MOVES), g_cmdMoveCount);
                    WCatN(out, outCap, cntbuf);
                    g_cmdCursor = 0;
                    wchar_t ent[1400];
                    CmdBuildMoveText(0, true, ent, 1400);
                    WCatN(out, outCap, ent);
                    doSpeak = true;
                } else if (g_cmdLevel == 1) {
                    out[0] = 0;
                    if (g_cmdCharName[0]) { WCatN(out, outCap, g_cmdCharName); WCatN(out, outCap, L". "); }
                    if (g_cmdPageTitle[0]) WCatN(out, outCap, g_cmdPageTitle);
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
                if (g_dialogBody[0]) { WCatN(out, outCap, L". "); WCatN(out, outCap, g_dialogBody); }
                if (g_dialogOptCount > 0) {
                    WCatN(out, outCap, Tr(MSG_DIALOG_OPTIONS));
                    for (int i = 0; i < g_dialogOptCount; i++) { if (i) WCatN(out, outCap, L", "); WCatN(out, outCap, g_dialogOptLabel[i]); }
                    if (g_dialogFocusLabel[0]) { WCatN(out, outCap, Tr(MSG_DIALOG_FOCUS)); WCatN(out, outCap, g_dialogFocusLabel); }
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
                if (g_myRankTabName[0]) { OrderAppendSep(sOut, 1900); WCat(sOut, g_myRankTabName); }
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
                            WFormat(ent, Tr(MSG_RANK_ENTRY), i + 1, RankLetter(score),
                                      CharaIdName(c1), CharaIdName(c2), CharaIdName(c3), score);
                            OrderAppendSep(sOut, 1900);
                            WCat(sOut, ent);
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
                    OrderAppendSep(sOut, 1900);
                    WCat(sOut, Tr(MSG_RANK_NONE));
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
                if (g_continueInstr[0]) WCat(sOut, g_continueInstr);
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
                const MenuEvt* picked = first
                    ? MenuEvtPickInitial(g_serviceEvt, n, L"$STORY_CONTINUESERVICE_01")
                    : MenuEvtPickNew(g_serviceEvt, n, g_serviceFocusKey);
                if (first) g_serviceFocused = true;
                if (picked) {
                    newLabel = picked->text;
                    lstrcpynW(newKey, picked->key, 64);
                }
                if (newLabel && newLabel[0]) {
                    lstrcpynW(g_serviceFocusKey, newKey, 64);
                    if (first) {
                        wchar_t sOut[512];
                        lstrcpynW(sOut, Tr(MSG_SERVICE_MENU_NAME), 512);
                        WCat(sOut, L". ");
                        WCat(sOut, newLabel);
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
                    if (KeyIs(key, L"$RESULT_STORY_SCORE_BATTLE")) WFormat(val, L"%d", battle);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_LIFE")) WFormat(val, L"%d", life);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_TIME")) WFormat(val, L"%d", timeA);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_PERFECT")) WFormat(val, L"%d", perfect);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_BEAT")) WFormat(val, L"%d", beat);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_CONTINUE")) WFormat(val, L"%d", noCont);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_CPULEVEL")) WFormat(val, L"%d", cpuB);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_TOTAL")) WFormat(val, L"%d", total);
                    else if (KeyIs(key, L"$RESULT_STORY_SCORE_RANK")) lstrcpynW(val, g_resultRank, 96);
                    OrderAppendSep(sOut, 1900);
                    WCat(sOut, label);
                    if (val[0]) {
                        if (!KeyIs(key, L"$RESULT_STORY_SCORE_RANK")) {
                            WCat(sOut, L": ");
                            WCat(sOut, val);
                            if (g_resultUnit[0]) { WCat(sOut, L" "); WCat(sOut, g_resultUnit); }
                        } else {
                            WCat(sOut, L": ");
                            WCat(sOut, val);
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
                    WCat(sOut, L". ");
                }
                WCat(sOut, mode);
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
                const MenuEvt* picked = !g_resMenuFocused
                    ? MenuEvtPickInitial(g_resEvt, n, nullptr)
                    : MenuEvtPickNew(g_resEvt, n, g_resFocusKey);
                if (!g_resMenuFocused) g_resMenuFocused = true;
                if (picked) {
                    newLabel = picked->text;
                    lstrcpynW(newKey, picked->key, 64);
                }
                if (newLabel && newLabel[0]) {
                    lstrcpynW(g_resFocusLabel, newLabel, 128);
                    lstrcpynW(g_resFocusKey, newKey, 64);
                    if (!wasFocused) {
                        wchar_t sOut[512];
                        lstrcpynW(sOut, Tr(MSG_RESULT_MENU_NAME), 512);
                        WCat(sOut, L". ");
                        WCat(sOut, newLabel);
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
                const MenuEvt* picked = first
                    ? MenuEvtPickInitial(g_handicapEvt, n, L"$MEMBER_HANDICAP_03")
                    : MenuEvtPickNew(g_handicapEvt, n, g_handicapFocusKey);
                if (first) g_handicapFocused = true;
                if (picked) {
                    newLabel = picked->text;
                    lstrcpynW(newKey, picked->key, 64);
                }
                if (newLabel && newLabel[0]) {
                    lstrcpynW(g_handicapFocusKey, newKey, 64);
                    if (first && g_handicapTitle[0]) {
                        wchar_t sOut[512];
                        lstrcpynW(sOut, g_handicapTitle, 512);
                        WCat(sOut, L". ");
                        WCat(sOut, newLabel);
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
                    if (g_smPageText[0]) { if (sOut[0]) WCat(sOut, L". "); WCat(sOut, g_smPageText); }
                    if (g_smFocusLabel[0]) { if (sOut[0]) WCat(sOut, L". "); WCat(sOut, g_smFocusLabel); }
                    if (g_smFocusValue[0]) { WCat(sOut, L". "); WCat(sOut, g_smFocusValue); }
                    if (g_smAwaitOpen && !sOut[0]) lstrcpynW(sOut, Tr(MSG_MENU_FALLBACK), 1900);
                    g_smAwaitOpen = false; g_smPageChange = false;
                } else if (n > 0) {
                    if (n == 1) {
                        // Value change: a single textField event is the new value of the focused row.
                        lstrcpynW(g_smFocusValue, g_smEvt[0].text, 96);
                        if (g_smFocusLabel[0]) {
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                WCat(sOut, L". "); WCat(sOut, g_smFocusValue);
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
                                WCat(sOut, L". "); WCat(sOut, g_smFocusValue);
                            }
                        }
                    } else if (n <= 4) {
                        // Focus movement with unknown previous focus (menu opened without render).
                        SmFocusFromTail(n);
                        if (g_smFocusLabel[0]) {
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                WCat(sOut, L". "); WCat(sOut, g_smFocusValue);
                            }
                        }
                    } else {
                        // Value change with dependent rows re-rendered: first event is the new value.
                        lstrcpynW(g_smFocusValue, g_smEvt[0].text, 96);
                        if (g_smFocusLabel[0]) {
                            lstrcpynW(sOut, g_smFocusLabel, 1900);
                            if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                                WCat(sOut, L". "); WCat(sOut, g_smFocusValue);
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
                if (g_smPageText[0]) { if (sOut[0]) WCat(sOut, L". "); WCat(sOut, g_smPageText); }
                if (g_smFocusLabel[0]) { if (sOut[0]) WCat(sOut, L". "); WCat(sOut, g_smFocusLabel); }
                if (g_smFocusValue[0] && lstrcmpW(g_smFocusValue, g_smFocusLabel) != 0) {
                    if (sOut[0]) WCat(sOut, L". ");
                    WCat(sOut, g_smFocusValue);
                }
                if (sOut[0]) { lstrcpynW(out, sOut, 1900); doSpeak = true; }
            }
            if (!doSpeak && g_batchMode) {
                if (now >= g_suppressUntil) {
                    if (g_candValid && g_candLabel[0]) {
                        out[0] = 0;
                        lstrcpynW(out, g_candLabel, 1900);
                        if (g_candValue[0]) { WCatN(out, outCap, L". "); WCatN(out, outCap, g_candValue); }
                        const wchar_t* d = DescGet(g_candKey);
                        if (d && d[0]) { WCatN(out, outCap, L". "); WCatN(out, outCap, d); }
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
                    if (g_curHasValue && g_curValue[0]) { WCatN(out, outCap, L". "); WCatN(out, outCap, g_curValue); }
                    if (g_curHasDesc && g_curDesc[0]) { WCatN(out, outCap, L". "); WCatN(out, outCap, g_curDesc); }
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
                WCatN(out, outCap, L". ");
                WCatN(out, outCap, g_bcActionLabelValid[idx] && g_bcActionLabel[idx][0] ? g_bcActionLabel[idx] : Tr(MSG_BC_ACTION));
                if (idx >= 0 && idx < 16) {
                    VkName(vk, kn, 64);
                    WCatN(out, outCap, Tr(MSG_BC_KEY));
                    WCatN(out, outCap, kn);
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
                    WCatN(out, outCap, Tr(MSG_BC_KEY));
                    WCatN(out, outCap, kn);
                }
                doSpeak = true;
            }
    LeaveCriticalSection(&g_speechCs);
    if (nonInterrupt) *nonInterrupt = speakNonInterrupt;
    return doSpeak;
}

// ---- Hooks -> reader callbacks --------------------------------------------
void ReaderInitDefaults() {
    lstrcpynW(g_bcDeviceName, Tr(MSG_KEYBOARD), 64);
}

void ReaderOnCallScreenMenuInit() {
    EnterCriticalSection(&g_speechCs);
    g_smClosePending = false;
    g_smAvailable = true;
    if (!g_smOpen) {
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

void ReaderOnSetTransitionMenu() {
    EnterCriticalSection(&g_speechCs);
    ResMenuReset();
    g_resMenuActive = true;
    g_resEvtTick = GetTickCount();
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSetContinueCount() {
    EnterCriticalSection(&g_speechCs);
    ContinueReset();
    g_continueActive = true;
    g_continuePromptPending = true;
    g_continueTick = GetTickCount();
    g_continueRemaining = 10;
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSetControllerSetting(int p1, int p2) {
    EnterCriticalSection(&g_speechCs);
    if (p1 && !p2) g_ctrlPos = 0;
    else if (!p1 && p2) g_ctrlPos = 2;
    else if (!p1 && !p2) g_ctrlPos = 1;
    g_ctrlSelActive = false;
    g_ctrlPending = false;
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSetResultTransitionMenu() {
    EnterCriticalSection(&g_speechCs);
    ResMenuReset();
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSetMyBustupCharacterNo() {
    EnterCriticalSection(&g_speechCs);
    g_customActive = true;
    g_customPending = true;
    g_customAnnounced = false;
    g_customTick = GetTickCount();
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSetKeyDataPrint(int v) {
    EnterCriticalSection(&g_speechCs);
    if (g_smOpen) {
        g_smIgnoreBlockUntil = GetTickCount() + 250;
        g_smEvtCount = 0; g_smEvtDirty = false;
        lstrcpynW(g_smFocusValue, v ? Tr(MSG_STATE_ON) : Tr(MSG_STATE_OFF), 96);
        lstrcpynW(g_msgPending, Tr(MSG_KEYDATA_PREFIX), 1600);
        WCat(g_msgPending, g_smFocusValue);
        g_msgPendingValid = true; g_msgPendingTick = GetTickCount();
    }
    LeaveCriticalSection(&g_speechCs);
}

void ReaderOnSetTeamOrder(const int vals[4]) {
    if (!vals || vals[0] != 0) return;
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
            WCat(confirm, g_orderNames[idx]);
        }
    }
    LeaveCriticalSection(&g_speechCs);
    if (confirm[0]) Speak(confirm, true, true);
}

void ReaderOnSetSoundSE(const char* snd) {
    if (!snd || !snd[0]) return;
    if (strstr(snd, "\xE3\x82\xB3\xE3\x83\xB3\xE3\x83\x86\xE3\x82\xA3\xE3\x83\x8B\xE3\x83\xA5\xE3\x83\xBC\xE3\x82\xAB\xE3\x82\xA6\xE3\x83\xB3\xE3\x83\x88\xE9\x9F\xB3")) {
        EnterCriticalSection(&g_speechCs);
        if (g_continueActive && g_continueRemaining > 1) g_continueRemaining--;
        LeaveCriticalSection(&g_speechCs);
    } else if (strstr(snd, "GAMEOVER")) {
        EnterCriticalSection(&g_speechCs);
        if (g_continueActive) {
            g_continueActive = false;
            g_continuePromptPending = false;
            g_continueSay = -2;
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

void ReaderSetResultRank(const char* utf8) {
    EnterCriticalSection(&g_speechCs);
    int wn = MultiByteToWideChar(CP_UTF8, 0, utf8 ? utf8 : "", -1, g_resultRank, 32);
    if (wn <= 0) g_resultRank[0] = 0;
    g_resultRank[31] = 0;
    LeaveCriticalSection(&g_speechCs);
}

void ReaderSetOrderTeamId(int team, int slot, int id) {
    if (team < 0 || team > 1 || slot < 0 || slot > 2) return;
    g_orderTeamId[team][slot] = id;
}

void ReaderSetBattleCaharaArg(int v) { g_lastBattleCaharaArg = v; }
void ReaderSetBattleCaharaResult(int v) {
    int idx = g_lastBattleCaharaArg;
    if (idx == 0 || idx == 1) g_battleCaharaNo[idx] = v;
    else g_battleCaharaNo[0] = v;
}

bool ReaderScreenMenuQueryWanted() { return g_smOpen; }
void ReaderSetScreenMenuVisible(bool open) {
    bool wasVisible = g_smVisible;
    g_smVisible = open;
    if (!wasVisible && open && g_smOpen && g_smPreloaded && !g_smEvtDirty) {
        g_smOpenAnnounce = true;
        g_smOpenAnnounceTick = GetTickCount();
    }
}

void ReaderCancelSpeech() {
    EnterCriticalSection(&g_speechCs);
    g_creditCancelled = true;
    g_creditPendingJob[0] = 0;
    g_galFocusDirty = false;
    g_galPageAnnounce = false;
    g_galSoundDirty = false;
    g_galModeDirty = false;
    g_sysMsgTextPending = false;
    LeaveCriticalSection(&g_speechCs);
}
