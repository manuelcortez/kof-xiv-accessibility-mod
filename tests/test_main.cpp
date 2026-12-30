// Unit tests for pure reader/text/core helpers.
#include "../src/core.h"
#include "../src/text.h"
#include <stdio.h>
#include <string.h>

static int g_failures = 0;
static int g_checks = 0;

static void Check(bool ok, const char* what) {
    g_checks++;
    if (!ok) {
        g_failures++;
        printf("FAIL: %s\n", what);
    }
}

static void CheckW(const wchar_t* got, const wchar_t* expected, const char* what) {
    g_checks++;
    if (!got || !expected || lstrcmpW(got, expected) != 0) {
        g_failures++;
        printf("FAIL: %s", what);
        printf(" (got: \"%ls\", expected: \"%ls\")\n", got ? got : L"(null)", expected ? expected : L"(null)");
    }
}

static void TestKeyHelpers() {
    Check(KeyIs(L"$PAUSE_TITLE", L"$PAUSE_TITLE"), "KeyIs equal");
    Check(!KeyIs(L"$PAUSE_TITLE", L"$PAUSE_RESTART_L"), "KeyIs different");
    Check(!KeyIs(nullptr, L"x"), "KeyIs null");
    Check(KeyStarts(L"$PLAYERDATA_MYRANKING", L"$PLAYERDATA_"), "KeyStarts prefix");
    Check(!KeyStarts(L"MyRanking", L"$PLAYERDATA_"), "KeyStarts no prefix");
    Check(KeyContains(L"<font>$COMMON_2</font>", L"$COMMON_"), "KeyContains middle");
    Check(!KeyContains(L"NAME_KYO_E", L"$COMMON_"), "KeyContains missing");
}

static void TestSanitize() {
    char s[] = "a\r\nb\tc";
    Sanitize(s);
    Check(strcmp(s, "a  b c") == 0, "Sanitize control chars");
}

static void TestSafeReaders() {
    int value = 42;
    int out = 0;
    Check(SafeMem(&value, &out, sizeof(out)) && out == 42, "SafeMem valid");
    Check(!SafeMem(nullptr, &out, sizeof(out)), "SafeMem null");

    char buf[8];
    Check(SafeReadStr("abcdef", buf, sizeof(buf)) && strcmp(buf, "abcdef") == 0, "SafeReadStr valid");
    Check(SafeReadStr("0123456789", buf, 5) && strcmp(buf, "0123") == 0, "SafeReadStr truncates");
    Check(!SafeReadStr(nullptr, buf, sizeof(buf)), "SafeReadStr null");

    wchar_t wb[4];
    Check(SafeReadWStr(L"abc", wb, 4) && lstrcmpW(wb, L"abc") == 0, "SafeReadWStr valid");
    Check(SafeReadWStr(L"abcdef", wb, 4) && lstrcmpW(wb, L"abc") == 0, "SafeReadWStr truncates");
}

static void TestTranslationKeyDetection() {
    Check(LooksLikeTranslationKey(L"$PROLOGUE_C01"), "key with $");
    Check(LooksLikeTranslationKey(L"MOVIE_BOSS_AFTER_JAPAN_C05_1"), "key without $");
    Check(!LooksLikeTranslationKey(L"K.O."), "literal punctuation");
    Check(!LooksLikeTranslationKey(L"ROUND 1"), "literal with space");
    Check(!LooksLikeTranslationKey(L"FIGHT"), "literal word");
    Check(!LooksLikeTranslationKey(L""), "empty");
}

static void TestMenuEvtHelpers() {
    MenuEvt evts[3] = { { L"A", L"Alpha" }, { L"B", L"Beta" }, { L"C", L"Gamma" } };
    const MenuEvt* init = MenuEvtPickInitial(evts, 3, L"B");
    Check(init == &evts[1], "MenuEvtPickInitial preferred");
    init = MenuEvtPickInitial(evts, 3, L"Z");
    Check(init == &evts[0], "MenuEvtPickInitial fallback first");
    Check(MenuEvtPickInitial(evts, 0, L"A") == nullptr, "MenuEvtPickInitial empty");

    MenuEvt pair1[2] = { { L"A", L"Alpha" }, { L"B", L"Beta" } };
    const MenuEvt* n1 = MenuEvtPickNew(pair1, 2, L"A");
    Check(n1 == &pair1[1], "MenuEvtPickNew old,new");
    MenuEvt pair2[2] = { { L"B", L"Beta" }, { L"A", L"Alpha" } };
    const MenuEvt* n2 = MenuEvtPickNew(pair2, 2, L"A");
    Check(n2 == &pair2[0], "MenuEvtPickNew reversed pair");
    Check(MenuEvtPickNew(pair1, 0, L"A") == nullptr, "MenuEvtPickNew empty");
}

static void TestWCat() {
    wchar_t buf[8] = L"abc";
    WCat(buf, L"def");
    CheckW(buf, L"abcdef", "WCat array fits");
    WCat(buf, L"ghijklmnop");
    CheckW(buf, L"abcdefg", "WCat array truncates safely");
    wchar_t ptrbuf[4] = L"";
    WCatN(ptrbuf, 4, L"abcdef");
    CheckW(ptrbuf, L"abc", "WCatN pointer truncates safely");
}

static void TestWFormat() {
    wchar_t buf[64];
    WFormat(buf, L"%s %d %02x %u %c %%", L"x", -5, 0x1a, 7, L'Z');
    CheckW(buf, L"x -5 1a 7 Z %", "WFormat supported specifiers");
    WFormat(buf, L"%s", L"abcdefghij");
    CheckW(buf, L"abcdefghij", "WFormat fits");
    wchar_t tiny[5];
    WFormat(tiny, L"%s", L"abcdefghij");
    CheckW(tiny, L"abcd", "WFormat bounds");
}

static void TestFormatting() {
    char buf[128];
    FormatString(buf, sizeof(buf), "%s %d %02x %u %c %X %%", "x", -5, 0x1a, 7, 'Z', 0xAB);
    Check(strcmp(buf, "x -5 1a 7 Z AB %") == 0, "FormatString supported specifiers");
    FormatString(buf, 4, "abcdef");
    Check(strcmp(buf, "abc") == 0, "FormatString bounds");
}

static void TestRankingDecode() {
    Check(DecodeRankDword(1239061476u) == 2357370u, "DecodeRankDword score 2357370");
    Check(DecodeRankDword(1263112550u) == 186980u, "DecodeRankDword score 186980");
    Check(DecodeRankDword(2068357982u) == 0u, "DecodeRankDword empty slot");
    Check(DecodeRankDword(1081838052u) == 3599999u, "DecodeRankDword time sentinel");
    CheckW(RankLetter(300000), L"SS", "RankLetter 300000");
    CheckW(RankLetter(299999), L"S", "RankLetter 299999");
    CheckW(RankLetter(200000), L"S", "RankLetter 200000");
    CheckW(RankLetter(199999), L"A", "RankLetter 199999");
    CheckW(RankLetter(100000), L"A", "RankLetter 100000");
    CheckW(RankLetter(99999), L"B", "RankLetter 99999");
    CheckW(RankLetter(50000), L"B", "RankLetter 50000");
    CheckW(RankLetter(49999), L"C", "RankLetter 49999");
}

static void TestCharacterNames() {
    g_lang = LANG_ES;
    CheckW(CharaIdName(0), L"KYO KUSANAGI", "CharaIdName 0 ES");
    CheckW(CharaIdName(24), L"KIM", "CharaIdName 24 ES");
    CheckW(CharaIdName(26), L"LUONG", "CharaIdName 26 ES");
    CheckW(CharaIdName(999), L"?", "CharaIdName out of range");
    g_lang = LANG_EN;
    CheckW(CharaIdName(0), L"KYO KUSANAGI", "CharaIdName 0 EN");
}

static void TestCleanText() {
    wchar_t buf[128];
    g_lang = LANG_ES;
    CleanText(L"Hola mundo", buf, 128);
    CheckW(buf, L"Hola mundo", "CleanText plain");
    CleanText(L"<font color='#fff'>1</font>", buf, 128);
    CheckW(buf, L"1", "CleanText strips font tags");
    CleanText(L"Pulsa <img src='cmd_10_s'/> y <img src='btn_key_enter'/>", buf, 128);
    CheckW(buf, L"Pulsa arriba y Enter", "CleanText command icons");
    CleanText(L"A &amp; B &quot;C&quot;", buf, 128);
    CheckW(buf, L"A & B \"C\"", "CleanText HTML entities");
    CleanText(L"Pulsa [8_CMD] y [LP]", buf, 128);
    CheckW(buf, L"Pulsa arriba y LP", "CleanText bracket tokens");
    g_lang = LANG_EN;
    CleanText(L"<img src='cmd_12_s'/>", buf, 128);
    CheckW(buf, L"right", "CleanText command icons EN");
    wchar_t smallbuf[6];
    CleanText(L"abcdefghij", smallbuf, 6);
    CheckW(smallbuf, L"abcde", "CleanText respects cap");
}

static void TestMessages() {
    g_lang = LANG_ES;
    CheckW(Tr(MSG_COLOR_LABEL), L"Color ", "Tr ES color label");
    CheckW(Tr(MSG_ORDER_FIRST), L"Primer miembro: ", "Tr ES first member");
    g_lang = LANG_EN;
    CheckW(Tr(MSG_COLOR_LABEL), L"Color ", "Tr EN color label");
    CheckW(Tr(MSG_ORDER_FIRST), L"First member: ", "Tr EN first member");
}

int main() {
    TestKeyHelpers();
    TestTranslationKeyDetection();
    TestSanitize();
    TestSafeReaders();
    TestMenuEvtHelpers();
    TestWCat();
    TestFormatting();
    TestWFormat();
    TestRankingDecode();
    TestCharacterNames();
    TestCleanText();
    TestMessages();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
