#pragma once
#include <stddef.h>

typedef struct {
    const char *label;
    const char *arg; /* NULL = Main Menu (empty sc2_args.txt) */
} Sc2MapEntry;

static const Sc2MapEntry g_sc2_builtin_maps[] = {
    {"00 MAIN MENU (NORMAL START)", NULL},
    {"01 LIBERATION DAY", "Campaign/TRaynor01.SC2Map"},
    {"02 THE OUTLAWS", "Campaign/TRaynor02.SC2Map"},
    {"03 ZERO HOUR", "Campaign/TRaynor03.SC2Map"},
    {"04A THE EVACUATION", "Campaign/THanson01.SC2Map"},
    {"04B SMASH AND GRAB", "Campaign/TTychus01.SC2Map"},
    {"05 OUTBREAK", "Campaign/THanson02.SC2Map"},
    {"06 DEVILS PLAYGROUND", "Campaign/TTosh01.SC2Map"},
    {"07 THE GREAT TRAIN ROBBERY", "Campaign/THorner01.SC2Map"},
    {"08 WELCOME TO THE JUNGLE", "Campaign/TTosh02.SC2Map"},
    {"09 CUTTHROAT", "Campaign/THorner02.SC2Map"},
    {"10 THE DIG", "Campaign/TTychus02.SC2Map"},
    {"11A SAFE HAVEN", "Campaign/THanson03A.SC2Map"},
    {"11B HAVENS FALL", "Campaign/THanson03B.SC2Map"},
    {"12A GHOST OF A CHANCE", "Campaign/TTosh03A.SC2Map"},
    {"12B BREAKOUT", "Campaign/TTosh03B.SC2Map"},
    {"13 ENGINE OF DESTRUCTION", "Campaign/THorner03.SC2Map"},
    {"14 MEDIA BLITZ", "Campaign/THorner04.SC2Map"},
    {"15 PIERCING THE SHROUD", "Campaign/THorner05S.SC2Map"},
    {"16 THE MOEBIUS FACTOR", "Campaign/TTychus03.SC2Map"},
    {"17 SUPERNOVA", "Campaign/TTychus04.SC2Map"},
    {"18 MAW OF THE VOID", "Campaign/TTychus05.SC2Map"},
    {"19 WHISPERS OF DOOM", "Campaign/TZeratul01.SC2Map"},
    {"20 A SINISTER TURN", "Campaign/TZeratul02.SC2Map"},
    {"21 ECHOES OF THE FUTURE", "Campaign/TZeratul03.SC2Map"},
    {"22 IN UTTER DARKNESS", "Campaign/TZeratul04.SC2Map"},
    {"23 THE GATES OF HELL", "Campaign/TValerian01.SC2Map"},
    {"24A BELLY OF THE BEAST", "Campaign/TValerian02A.SC2Map"},
    {"24B SHATTER THE SKY", "Campaign/TValerian02B.SC2Map"},
    {"25 ALL IN", "Campaign/TValerian03.SC2Map"},
};
#define SC2_BUILTIN_MAP_COUNT ((int)(sizeof(g_sc2_builtin_maps) / sizeof(g_sc2_builtin_maps[0])))
