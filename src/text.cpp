#include "text.h"
#include "config.h"

// ---- i18n for the mod's own messages ---------------------------------------
// Text that comes from the game (menus, descriptions, titles) is already
// localized by the game itself; these are the strings the mod adds on top.
volatile LONG g_lang = LANG_EN;
char g_gameLang[16] = { 0 };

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
    L"Bloqueado",
    L"P\u00e1gina %s de %s",
    L"Imagen a pantalla completa",
    L"Reproduciendo pel\u00edcula",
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
    L"Locked",
    L"Page %s of %s",
    L"Full-screen image",
    L"Playing movie",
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

