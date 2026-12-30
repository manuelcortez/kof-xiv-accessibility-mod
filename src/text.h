// Mod i18n, character names and text cleanup helpers.
#pragma once
#include "core.h"

enum Lang { LANG_ES = 0, LANG_EN = 1 };
extern volatile LONG g_lang;
extern char g_gameLang[16];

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
    MSG_GALLERY_LOCKED,
    MSG_GALLERY_PAGE,
    MSG_GALLERY_FULLSCREEN,
    MSG_GALLERY_MOVIE,
    MSG_COUNT
};

const wchar_t* Tr(MsgId id);
void UpdateLangFromGameLang();
void InitLanguage();
uint32_t DecodeRankDword(uint32_t u);
const wchar_t* CharaIdName(int id);
const wchar_t* RankLetter(int score);
const wchar_t* CmdImgName(const wchar_t* name);
const wchar_t* BracketTokenName(const wchar_t* nm);
void CleanText(const wchar_t* src, wchar_t* dst, int cap);
