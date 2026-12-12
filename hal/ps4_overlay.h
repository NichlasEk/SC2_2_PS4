#ifndef RECOMP_PS4_OVERLAY_H
#define RECOMP_PS4_OVERLAY_H

#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../runtime/net/sc2_euthersphere.h"

static int      g_ovl_open = 0;
static int      g_ovl_kbd_open = 0;
static int      g_ovl_es_open = 0;      /* EutherSphere Multiplayer Lobby sub-screen */
static int      g_ovl_es_cursor = 0;    /* 0..6 inside EutherSphere Lobby */
static int      g_ovl_cursor = 0;
static int      g_ovl_aspect_43 = 0;    /* kept for hal_ps4_vk.c compat */
static int      g_ovl_cursor_speed = 1; /* 0 = Slow, 1 = Normal, 2 = Fast */
static int      g_ovl_fps_hud = 1;      /* 0 = Off, 1 = On (live FPS/ms in top-left) */
static int      g_ovl_map_idx = 0;      /* default: 00 Main Menu (Normal Start) */
static int      g_ovl_gfx_preset = 1;   /* 0 = LOW, 1 = MEDIUM, 2 = HIGH */
static int      g_ovl_dirty = 1;        /* 1 = redraw RGBA buffer */
static char     g_ovl_status[64] = "";  /* feedback line (e.g. "SAVED! RESTART TO APPLY") */
static int      g_ovl_status_ttl = 0;

typedef struct {
    const char *label;
    const char *arg; /* NULL = Main Menu (empty sc2_args.txt) */
} Sc2MapEntry;

static const Sc2MapEntry g_sc2_builtin_maps[] = {
    { "00 MAIN MENU (NORMAL START)",   NULL                          },
    { "01 LIBERATION DAY (TRAYNOR01)", "Campaign/TRaynor01.SC2Map"   },
    { "02 THE OUTLAWS (TRAYNOR02)",    "Campaign/TRaynor02.SC2Map"   },
    { "03 ZERO HOUR (TRAYNOR03)",      "Campaign/TRaynor03.SC2Map"   },
    { "04A EVACUATION (THANSON01)",    "Campaign/THanson01.SC2Map"   },
    { "04B SMASH N GRAB (TTYCHUS01)",  "Campaign/TTychus01.SC2Map"   },
    { "05 OUTBREAK (THANSON02)",       "Campaign/THanson02.SC2Map"   },
    { "06 DEVILS PLAYGRND (TTOSH01)",  "Campaign/TTosh01.SC2Map"     },
    { "07 TRAIN ROBBERY (THORNER01)",  "Campaign/THorner01.SC2Map"   },
    { "08 WELCOME JUNGLE (TTOSH02)",   "Campaign/TTosh02.SC2Map"     },
    { "09 CUTTHROAT (THORNER02)",      "Campaign/THorner02.SC2Map"   },
    { "10 THE DIG (TTYCHUS02)",        "Campaign/TTychus02.SC2Map"   },
    { "11A SAFE HAVEN (THANSON03A)",   "Campaign/THanson03A.SC2Map"  },
    { "11B HAVENS FALL (THANSON03B)",  "Campaign/THanson03B.SC2Map"  },
    { "12A GHOST CHANCE (TTOSH03A)",   "Campaign/TTosh03A.SC2Map"    },
    { "12B BREAKOUT (TTOSH03B)",       "Campaign/TTosh03B.SC2Map"    },
    { "13 ENGINE DESTR (THORNER03)",   "Campaign/THorner03.SC2Map"   },
    { "14 MEDIA BLITZ (THORNER04)",    "Campaign/THorner04.SC2Map"   },
    { "15 SECRET SHROUD (THORNER05S)", "Campaign/THorner05S.SC2Map"  },
    { "16 MOEBIUS FACTR (TTYCHUS03)",  "Campaign/TTychus03.SC2Map"   },
    { "17 SUPERNOVA (TTYCHUS04)",      "Campaign/TTychus04.SC2Map"   },
    { "18 MAW OF VOID (TTYCHUS05)",    "Campaign/TTychus05.SC2Map"   },
    { "19 WHISPERS DOOM (TZERATUL01)", "Campaign/TZeratul01.SC2Map"  },
    { "20 SINISTER TURN (TZERATUL02)", "Campaign/TZeratul02.SC2Map"  },
    { "21 ECHOES FUTURE (TZERATUL03)", "Campaign/TZeratul03.SC2Map"  },
    { "22 UTTER DARKNSS (TZERATUL04)", "Campaign/TZeratul04.SC2Map"  },
    { "23 GATES OF HELL (TVALERIAN1)", "Campaign/TValerian01.SC2Map" },
    { "24A BELLY BEAST (TVALERIAN2A)", "Campaign/TValerian02A.SC2Map"},
    { "24B SHATTER SKY (TVALERIAN2B)", "Campaign/TValerian02B.SC2Map"},
    { "25 ALL IN FINAL (TVALERIAN03)", "Campaign/TValerian03.SC2Map" },
};
#define SC2_BUILTIN_MAP_COUNT ((int)(sizeof(g_sc2_builtin_maps) / sizeof(g_sc2_builtin_maps[0])))
#define SC2_MAX_MAPS 96
#define SC2_MAX_MELEE_SCAN 48

static Sc2MapEntry g_sc2_maps[SC2_MAX_MAPS];
static int         g_sc2_map_count = 0;
static char        g_sc2_melee_labels[SC2_MAX_MELEE_SCAN][48];
static char        g_sc2_melee_args[SC2_MAX_MELEE_SCAN][96];
#define SC2_MAP_COUNT (g_sc2_map_count > 0 ? g_sc2_map_count : 1)

static int ovl_cmp_melee_name(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void ovl_scan_melee_maps(void) {
    g_sc2_map_count = 0;
    /* Slot 0: always Main Menu */
    g_sc2_maps[g_sc2_map_count++] = g_sc2_builtin_maps[0];

    /* Auto-scan Melee for .SC2Map folders & files so users can drop in any custom map! */
    char found[SC2_MAX_MELEE_SCAN][80];
    int n_found = 0;
#ifdef __PS4__
    const char *melee_dir = "/data/sc2/Maps/Melee";
#else
    const char *melee_dir = "extracted/game/Maps/Melee";
#endif
    DIR *dp = opendir(melee_dir);
    if (dp) {
        struct dirent *de;
        while ((de = readdir(dp)) != NULL && n_found < SC2_MAX_MELEE_SCAN) {
            const char *nm = de->d_name;
            size_t len = strlen(nm);
            if (len > 7 && strcasecmp(nm + len - 7, ".SC2Map") == 0) {
                snprintf(found[n_found], sizeof(found[n_found]), "%s", nm);
                n_found++;
            }
        }
        closedir(dp);
    }
    if (n_found > 1) {
        qsort(found, (size_t)n_found, sizeof(found[0]), ovl_cmp_melee_name);
    }

    if (n_found == 0) {
        /* Fallback defaults if Melee/ has not been populated yet */
        static const char *const kDefaultMelee[3] = {
            "Simple64_WoL.SC2Map", "Simple96_WoL.SC2Map", "Simple128_WoL.SC2Map"
        };
        for (int i = 0; i < 3; ++i) {
            snprintf(found[n_found++], sizeof(found[0]), "%s", kDefaultMelee[i]);
        }
    }

    for (int i = 0; i < n_found && g_sc2_map_count < SC2_MAX_MAPS - SC2_BUILTIN_MAP_COUNT; ++i) {
        char stem[32];
        size_t slen = strlen(found[i]);
        if (slen > 7) slen -= 7; /* strip .SC2Map */
        if (slen >= sizeof(stem)) slen = sizeof(stem) - 1;
        for (size_t j = 0; j < slen; ++j) {
            char c = found[i][j];
            stem[j] = (c == '_') ? ' ' : (char)toupper((unsigned char)c);
        }
        stem[slen] = '\0';
        snprintf(g_sc2_melee_labels[i], sizeof(g_sc2_melee_labels[i]), "1V1 %s (MELEE)", stem);
        snprintf(g_sc2_melee_args[i], sizeof(g_sc2_melee_args[i]), "Melee/%s", found[i]);
        g_sc2_maps[g_sc2_map_count].label = g_sc2_melee_labels[i];
        g_sc2_maps[g_sc2_map_count].arg   = g_sc2_melee_args[i];
        g_sc2_map_count++;
    }

    /* Append all built-in Wings of Liberty campaign missions */
    for (int i = 1; i < SC2_BUILTIN_MAP_COUNT && g_sc2_map_count < SC2_MAX_MAPS; ++i) {
        g_sc2_maps[g_sc2_map_count++] = g_sc2_builtin_maps[i];
    }
}

/* On-screen keyboard state */
static const char *g_kbd_rows[4] = {
    "1234567890",
    "QWERTYUIOP",
    "ASDFGHJKL ",
    "ZXCVBNM.-_"
};
static int      g_kbd_row = 1;
static int      g_kbd_col = 0;
static char     g_kbd_preview[32];
static int      g_kbd_preview_len = 0;

/* Queued text/cheat injection buffer ('\n' = VK_RETURN, '\b' = VK_BACK) */
static char     g_ovl_type_buf[128];
static size_t   g_ovl_type_pos = 0;
static size_t   g_ovl_type_len = 0;
static int      g_ovl_type_delay = 0;

static void ovl_set_status(const char *msg) {
    snprintf(g_ovl_status, sizeof(g_ovl_status), "%s", msg ? msg : "");
    g_ovl_status_ttl = 180;
    g_ovl_dirty = 1;
}

static void ovl_sync_from_disk(void) {
    ovl_scan_melee_maps();
#ifdef __PS4__
    FILE *f = fopen("/data/sc2/sc2_args.txt", "r");
    if (f) {
        char buf[256] = {0};
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        buf[n] = '\0';
        fclose(f);
        int found = 0; /* default: 00 Main Menu (Normal Start) */
        for (int i = 1; i < SC2_MAP_COUNT; ++i) {
            if (g_sc2_maps[i].arg && strstr(buf, g_sc2_maps[i].arg)) {
                found = i;
                break;
            }
        }
        g_ovl_map_idx = found;
    }
    FILE *vf = fopen("/data/sc2/Users/Player/Documents/StarCraft II/Variables.txt", "r");
    if (vf) {
        char line[256];
        while (fgets(line, sizeof(line), vf)) {
            if (strncmp(line, "GraphicsOptionOverallQualityVer7[5]=", 36) == 0) {
                int q = atoi(line + 36);
                if (q >= 0 && q <= 2) g_ovl_gfx_preset = q;
                break;
            }
        }
        fclose(vf);
    }
#endif
}

static void ovl_save_map_arg(int idx) {
    if (idx < 0 || idx >= SC2_MAP_COUNT) return;
#ifdef __PS4__
    FILE *f = fopen("/data/sc2/sc2_args.txt", "wb");
    if (f) {
        if (g_sc2_maps[idx].arg) {
            fprintf(f, "-run %s\n", g_sc2_maps[idx].arg);
        }
        fclose(f);
        ovl_set_status("MAP SAVED! EXIT GAME TO LAUNCH IT");
    } else {
        ovl_set_status("ERR: COULD NOT WRITE SC2_ARGS.TXT");
    }
#else
    (void)idx;
    ovl_set_status("MAP SAVED (HOST)");
#endif
}

static void ovl_save_gfx_preset(int preset) {
    if (preset < 0) preset = 0;
    if (preset > 2) preset = 2;
#ifdef __PS4__
    const char *path = "/data/sc2/Users/Player/Documents/StarCraft II/Variables.txt";
    FILE *in = fopen(path, "rb");
    if (!in) {
        ovl_set_status("ERR: VARIABLES.TXT NOT FOUND");
        return;
    }
    char *buf = (char *)malloc(65536);
    if (!buf) { fclose(in); return; }
    size_t n = fread(buf, 1, 65535, in);
    buf[n] = '\0';
    fclose(in);

    /* Preset values for LOW (0), MEDIUM (1), HIGH (2) */
    static const int p_eff[3]    = { 0, 1, 2 };
    static const int p_light[3]  = { 0, 0, 2 };
    static const int p_model[3]  = { 0, 2, 2 };
    static const int p_phys[3]   = { 0, 1, 2 };
    static const int p_post[3]   = { 0, 1, 2 };
    static const int p_shad[3]   = { 0, 1, 2 };
    static const int p_shdw[3]   = { 0, 1, 2 };
    static const int p_terr[3]   = { 0, 1, 2 };
    static const int p_smap[3]   = { 1024, 2048, 2048 };
    static const char *p_fol[3]  = { "0.000000", "0.250000", "0.500000" };

    FILE *out = fopen(path, "wb");
    if (!out) {
        free(buf);
        ovl_set_status("ERR: COULD NOT WRITE VARIABLES.TXT");
        return;
    }
    char *p = buf;
    while (*p) {
        char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        while (len > 0 && p[len - 1] == '\r') len--;
        char line[256];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';

        if (strncmp(line, "GraphicsOptionOverallQualityVer7[5]=", 36) == 0)
            fprintf(out, "GraphicsOptionOverallQualityVer7[5]=%d\r\n", preset);
        else if (strncmp(line, "GraphicsOptionEffectsDetail=", 28) == 0)
            fprintf(out, "GraphicsOptionEffectsDetail=%d\r\n", p_eff[preset]);
        else if (strncmp(line, "GraphicsOptionLightingQuality=", 30) == 0)
            fprintf(out, "GraphicsOptionLightingQuality=%d\r\n", p_light[preset]);
        else if (strncmp(line, "GraphicsOptionModelQuality=", 27) == 0)
            fprintf(out, "GraphicsOptionModelQuality=%d\r\n", p_model[preset]);
        else if (strncmp(line, "GraphicsOptionPhysicsQuality=", 29) == 0)
            fprintf(out, "GraphicsOptionPhysicsQuality=%d\r\n", p_phys[preset]);
        else if (strncmp(line, "GraphicsOptionPostProcessing=", 29) == 0)
            fprintf(out, "GraphicsOptionPostProcessing=%d\r\n", p_post[preset]);
        else if (strncmp(line, "GraphicsOptionShaderDetail=", 27) == 0)
            fprintf(out, "GraphicsOptionShaderDetail=%d\r\n", p_shad[preset]);
        else if (strncmp(line, "GraphicsOptionShadowQuality=", 28) == 0)
            fprintf(out, "GraphicsOptionShadowQuality=%d\r\n", p_shdw[preset]);
        else if (strncmp(line, "GraphicsOptionTerrainQuality=", 29) == 0)
            fprintf(out, "GraphicsOptionTerrainQuality=%d\r\n", p_terr[preset]);
        else if (strncmp(line, "shadowmapsize=", 14) == 0)
            fprintf(out, "shadowmapsize=%d\r\n", p_smap[preset]);
        else if (strncmp(line, "foliagedensity=", 15) == 0)
            fprintf(out, "foliagedensity=%s\r\n", p_fol[preset]);
        else
            fprintf(out, "%s\r\n", line);

        if (!eol) break;
        p = eol + 1;
    }
    fclose(out);
    free(buf);
    ovl_set_status("GRAPHICS SAVED! RESTART TO APPLY");
#else
    (void)preset;
    ovl_set_status("GRAPHICS SAVED (HOST)");
#endif
}

static void ovl_queue_text(const char *s) {
    if (!s) return;
    size_t n = strlen(s);
    if (n >= sizeof(g_ovl_type_buf)) n = sizeof(g_ovl_type_buf) - 1;
    memcpy(g_ovl_type_buf, s, n);
    g_ovl_type_buf[n] = '\0';
    g_ovl_type_pos = 0;
    g_ovl_type_len = n;
    g_ovl_type_delay = 2;
}

static void ovl_queue_char(char c) {
    if (g_ovl_type_pos >= g_ovl_type_len) {
        g_ovl_type_pos = 0;
        g_ovl_type_len = 0;
    }
    if (g_ovl_type_len + 1 < sizeof(g_ovl_type_buf)) {
        g_ovl_type_buf[g_ovl_type_len++] = c;
        g_ovl_type_buf[g_ovl_type_len] = '\0';
    }
}

/* Minimal 5x7 bitmap font (rows 0..6, bit 4 = left .. bit 0 = right) */
static void ovl_glyph(char ch, uint8_t rows[7]) {
    memset(rows, 0, 7);
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    static const struct { char c; uint8_t r[7]; } tbl[] = {
        {'A',{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B',{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
        {'C',{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D',{0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
        {'E',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
        {'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}}, {'H',{0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
        {'I',{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J',{0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
        {'K',{0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
        {'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N',{0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
        {'O',{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'Q',{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
        {'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T',{0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
        {'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V',{0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
        {'W',{0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X',{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
        {'Y',{0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z',{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
        {'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
        {'2',{0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}}, {'3',{0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
        {'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
        {'6',{0x0E,0x10,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
        {'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E}},
        {':',{0x00,0x04,0x04,0x00,0x04,0x04,0x00}}, {'-',{0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
        {'/',{0x01,0x02,0x02,0x04,0x08,0x08,0x10}}, {'+',{0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
        {'(',{0x02,0x04,0x08,0x08,0x08,0x04,0x02}}, {')',{0x08,0x04,0x02,0x02,0x02,0x04,0x08}},
        {'>',{0x10,0x08,0x04,0x02,0x04,0x08,0x10}}, {'<',{0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
        {'.',{0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}}, {'!',{0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
        {'_',{0x00,0x00,0x00,0x00,0x00,0x00,0x1F}},
    };
    for (size_t i = 0; i < sizeof(tbl) / sizeof(tbl[0]); ++i) {
        if (tbl[i].c == ch) { memcpy(rows, tbl[i].r, 7); return; }
    }
}

/* Resolve the host's map by path. Scan order can differ between machines. */
static int ovl_room_map(const sc2_es_lobby_snapshot_t *lb) {
    for (int i = 1; i < SC2_MAP_COUNT; ++i)
        if (g_sc2_maps[i].arg && !strcmp(g_sc2_maps[i].arg, lb->map_name)) return i;
    return 0;
}

static void ovl_cycle_room_map(const sc2_es_lobby_snapshot_t *lb, int dir, int mode) {
    int i = ovl_room_map(lb);
    for (int n = 1; n < SC2_MAP_COUNT; ++n) {
        i += dir;
        if (i <= 0) i = SC2_MAP_COUNT - 1;
        if (i >= SC2_MAP_COUNT) i = 1;
        const char *path = g_sc2_maps[i].arg;
        if (!path || strlen(path) >= sizeof(lb->map_name)) continue;
        if ((!strncmp(path, "Melee/", 6)) != mode) continue;
        sc2_es_update_settings(path, lb->game_speed, (uint8_t)mode);
        return;
    }
    ovl_set_status("NO COMPATIBLE MAP FOUND");
}

#define OVL_ITEM_COUNT 10

static void ovl_handle_input(uint32_t prev, uint32_t curr,
                             uint32_t btn_l3, uint32_t btn_r3,
                             uint32_t btn_up, uint32_t btn_down,
                             uint32_t btn_left, uint32_t btn_right,
                             uint32_t btn_cross, uint32_t btn_circle,
                             uint32_t btn_square, uint32_t btn_triangle,
                             uint32_t btn_options) {
    int prev_combo = ((prev & btn_l3) && (prev & btn_r3));
    int curr_combo = ((curr & btn_l3) && (curr & btn_r3));
    uint32_t pressed = curr & ~prev;

    /* L3+R3 toggles full StarCraft II PS4 Menu */
    if (curr_combo && !prev_combo) {
        if (g_ovl_kbd_open || g_ovl_es_open) {
            g_ovl_kbd_open = 0;
            g_ovl_es_open = 0;
            g_ovl_open = 0;
        } else {
            g_ovl_open = !g_ovl_open;
            if (g_ovl_open) {
                ovl_sync_from_disk();
                g_ovl_status[0] = '\0';
            }
        }
        g_ovl_dirty = 1;
        return;
    }

    /* Single-click L3 (without R3) directly toggles Virtual Keyboard */
    if ((pressed & btn_l3) && !(curr & btn_r3) && !g_ovl_open && !g_ovl_es_open) {
        g_ovl_kbd_open = !g_ovl_kbd_open;
        if (g_ovl_kbd_open) {
            g_kbd_preview_len = 0;
            g_kbd_preview[0] = '\0';
        }
        g_ovl_dirty = 1;
        return;
    }

    if (g_ovl_kbd_open) {
        if (pressed) g_ovl_dirty = 1;
        if (pressed & btn_up)    g_kbd_row = (g_kbd_row + 3) % 4;
        if (pressed & btn_down)  g_kbd_row = (g_kbd_row + 1) % 4;
        if (pressed & btn_left)  g_kbd_col = (g_kbd_col + 9) % 10;
        if (pressed & btn_right) g_kbd_col = (g_kbd_col + 1) % 10;
        if (pressed & btn_cross) {
            char ch = g_kbd_rows[g_kbd_row][g_kbd_col];
            if (g_kbd_preview_len > 0 && ch >= 'A' && ch <= 'Z') {
                ch = (char)(ch - 'A' + 'a');
            }
            if (g_kbd_preview_len < 30) {
                g_kbd_preview[g_kbd_preview_len++] = ch;
                g_kbd_preview[g_kbd_preview_len] = '\0';
            }
            ovl_queue_char(ch);
        }
        if (pressed & btn_square) {
            if (g_kbd_preview_len > 0) {
                g_kbd_preview[--g_kbd_preview_len] = '\0';
            }
            ovl_queue_char('\b');
        }
        if (pressed & btn_triangle) {
            if (g_kbd_preview_len < 30) {
                g_kbd_preview[g_kbd_preview_len++] = ' ';
                g_kbd_preview[g_kbd_preview_len] = '\0';
            }
            ovl_queue_char(' ');
        }
        if (pressed & btn_options) {
            ovl_queue_char('\n');
            g_ovl_kbd_open = 0;
            g_ovl_open = 0;
        }
        if (pressed & btn_circle) {
            g_ovl_kbd_open = 0;
            g_ovl_open = 0;
        }
        return;
    }

    if (g_ovl_es_open) {
        if (pressed) g_ovl_dirty = 1;
        sc2_es_lobby_snapshot_t lb;
        sc2_es_get_lobby(&lb);
        if (pressed & btn_up)   g_ovl_es_cursor = (g_ovl_es_cursor + 7 - 1) % 7;
        if (pressed & btn_down) g_ovl_es_cursor = (g_ovl_es_cursor + 1) % 7;
        if (pressed & btn_circle) {
            g_ovl_es_open = 0;
            g_ovl_open = 1;
            return;
        }
        int map = ovl_room_map(&lb);
        if (pressed & (btn_left | btn_right | btn_cross)) {
            if (g_ovl_es_cursor && (lb.stopped || lb.starting || lb.in_match)) return;
            if (lb.online && !lb.is_host && (g_ovl_es_cursor == 1 || g_ovl_es_cursor == 2 || g_ovl_es_cursor == 4)) {
                if (g_ovl_es_cursor == 1 && (pressed & btn_cross) && map) ovl_save_map_arg(map);
                else ovl_set_status("HOST CHOOSES MAP, MODE AND SPEED");
                return;
            }
        }
        if (pressed & (btn_left | btn_right)) {
            int dir = (pressed & btn_right) ? 1 : -1;
            if (g_ovl_es_cursor == 1) {
                ovl_cycle_room_map(&lb, dir, lb.match_mode);
            } else if (g_ovl_es_cursor == 2) {
                ovl_cycle_room_map(&lb, 1, !lb.match_mode);
            } else if (g_ovl_es_cursor == 3) {
                uint8_t nr = (uint8_t)((lb.local_race + 4 + dir) % 4);
                sc2_es_set_race(nr);
            } else if (g_ovl_es_cursor == 4) {
                uint8_t ns = (uint8_t)((lb.game_speed + 3 + dir) % 3);
                sc2_es_update_settings(lb.map_name, ns, lb.match_mode);
            }
            return;
        }
        if (pressed & btn_cross) {
            switch (g_ovl_es_cursor) {
                case 0: {
                    int rc = sc2_es_toggle_connect();
                    if (rc > 0) ovl_set_status("SCANNING LAN FOR EUTHERSPHERE...");
                    else if (rc == 0) ovl_set_status("DISCONNECTED FROM EUTHERSPHERE");
                    else ovl_set_status("NO EUTHERSPHERE SERVER FOUND");
                    break;
                }
                case 1:
                    if (map) ovl_save_map_arg(map);
                    else ovl_set_status("MAP MISSING ON THIS PS4");
                    break;
                case 2:
                    ovl_cycle_room_map(&lb, 1, !lb.match_mode);
                    break;
                case 3:
                    sc2_es_set_race((uint8_t)((lb.local_race + 1) % 4));
                    break;
                case 4:
                    sc2_es_update_settings(lb.map_name, (uint8_t)((lb.game_speed + 1) % 3), lb.match_mode);
                    break;
                case 5:
                    if (!map && !lb.local_ready) ovl_set_status("MAP MISSING ON THIS PS4");
                    else sc2_es_toggle_ready();
                    break;
                case 6: {
                    if (lb.match_mode == 1 && map) {
                        /* The next boot negotiates the seed before creating the world. */
                        sc2_es_update_settings(lb.map_name, lb.game_speed, lb.match_mode);
                        ovl_save_map_arg(map);
                    } else if (!lb.online) {
                        ovl_set_status("CONNECT TO EUTHERSPHERE FIRST!");
                    } else if (!lb.is_host) {
                        ovl_set_status("WAITING FOR HOST TO START...");
                    } else if (!map) {
                        ovl_set_status("MAP MISSING ON THIS PS4");
                    } else if (sc2_es_launch_match() == 0) {
                        ovl_save_map_arg(map);
                    } else {
                        ovl_set_status("CHECK MAP AND BOTH READY FLAGS");
                    }
                    break;
                }
            }
        }
        return;
    }

    if (!g_ovl_open) return;

    if (pressed) g_ovl_dirty = 1;

    if (pressed & btn_up) {
        g_ovl_cursor = (g_ovl_cursor + OVL_ITEM_COUNT - 1) % OVL_ITEM_COUNT;
    }
    if (pressed & btn_down) {
        g_ovl_cursor = (g_ovl_cursor + 1) % OVL_ITEM_COUNT;
    }
    if (pressed & btn_circle) {
        g_ovl_open = 0;
        return;
    }
    if (pressed & (btn_left | btn_right)) {
        int dir = (pressed & btn_right) ? 1 : -1;
        switch (g_ovl_cursor) {
            case 0:
                g_ovl_map_idx = (g_ovl_map_idx + SC2_MAP_COUNT + dir) % SC2_MAP_COUNT;
                break;
            case 1:
                g_ovl_gfx_preset = (g_ovl_gfx_preset + 3 + dir) % 3;
                break;
            case 2:
                g_ovl_fps_hud = !g_ovl_fps_hud;
                break;
            case 3:
                g_ovl_cursor_speed = (g_ovl_cursor_speed + 3 + dir) % 3;
                break;
        }
        return;
    }
    if (pressed & btn_cross) {
        switch (g_ovl_cursor) {
            case 0: ovl_save_map_arg(g_ovl_map_idx); break;
            case 1: ovl_save_gfx_preset(g_ovl_gfx_preset); break;
            case 2: g_ovl_fps_hud = !g_ovl_fps_hud; break;
            case 3: g_ovl_cursor_speed = (g_ovl_cursor_speed + 1) % 3; break;
            case 4:
                g_ovl_open = 0;
                g_ovl_kbd_open = 1;
                g_kbd_preview_len = 0;
                g_kbd_preview[0] = '\0';
                break;
            case 5: ovl_queue_text("\nterribledamage\n"); g_ovl_open = 0; break;
            case 6: ovl_queue_text("\nmoredotsmoredots\n"); g_ovl_open = 0; break;
            case 7:
                g_ovl_open = 0;
                g_ovl_es_open = 1;
                g_ovl_es_cursor = 0;
                break;
            case 8:
                ovl_save_map_arg(g_ovl_map_idx);
                fflush(stdout);
                fflush(stderr);
#ifdef __PS4__
                {
                    extern int32_t sceSystemServiceLoadExec(const char *path, const char *args[]);
                    sceSystemServiceLoadExec("exit", NULL);
                }
#endif
                _exit(0);
                break;
            case 9: g_ovl_open = 0; break;
        }
    }
}

typedef void (*OvlRectFn)(float x0, float y0, float x1, float y1, float r, float g, float b, float a);

static void ovl_draw_text(OvlRectFn rect, float x, float y, float px, float py,
                          const char *s, float r, float g, float b, float a) {
    for (; *s; ++s, x += px * 6.0f) {
        if (*s == ' ') continue;
        uint8_t rows[7];
        ovl_glyph(*s, rows);
        for (int ry = 0; ry < 7; ++ry) {
            for (int rx = 0; rx < 5; ++rx) {
                if (rows[ry] & (1u << (4 - rx))) {
                    float gx = x + rx * px;
                    float gy = y + ry * py;
                    rect(gx, gy, gx + px, gy + py, r, g, b, a);
                }
            }
        }
    }
}

/* Legacy NDC renderer (kept for hal_ps4_vk.c / hal_sdl_gl.c build compatibility) */
static void ovl_render_menu(OvlRectFn rect) {
    (void)rect;
}

/* --------------------------------------------------------------------------
 * Pixel-sharp 640x360 RGBA8 CPU overlay renderer for SC2 PS4 Vulkan present.
 * Returns:
 *   0 = nothing active (skip overlay draw completely -> 0.00 ms overhead)
 *   1 = draw existing overlay texture (no upload needed)
 *   2 = RGBA buffer updated (upload to VkImage then draw)
 * -------------------------------------------------------------------------- */
static inline uint32_t ovl_pack_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

static void ovl_px_rect(uint32_t *buf, int w, int h, int x0, int y0, int x1, int y1, uint32_t col) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    for (int y = y0; y < y1; ++y) {
        uint32_t *row = buf + (size_t)y * (size_t)w;
        for (int x = x0; x < x1; ++x) row[x] = col;
    }
}

static void ovl_px_text(uint32_t *buf, int w, int h, int x, int y, int scale, const char *s, uint32_t col) {
    for (; *s; ++s, x += 6 * scale) {
        if (*s == ' ') continue;
        uint8_t rows[7];
        ovl_glyph(*s, rows);
        for (int ry = 0; ry < 7; ++ry) {
            uint8_t bits = rows[ry];
            if (!bits) continue;
            for (int rx = 0; rx < 5; ++rx) {
                if (bits & (1u << (4 - rx))) {
                    ovl_px_rect(buf, w, h, x + rx * scale, y + ry * scale,
                                x + (rx + 1) * scale, y + (ry + 1) * scale, col);
                }
            }
        }
    }
}

static int ovl_render_rgba(uint32_t *rgba, int w, int h, float fps, float ms) {
    char es_banner[96] = "";
    int es_hud_mode = sc2_es_hud_banner(es_banner, sizeof(es_banner));
    int want_menu = g_ovl_open || g_ovl_kbd_open || g_ovl_es_open;
    int want_hud  = (g_ovl_fps_hud != 0) || (es_hud_mode > 0);
    if (!want_menu && !want_hud) {
        g_ovl_dirty = 1;
        return 0;
    }

    static int s_last_fps10 = -1;
    static int s_last_mode  = -1;
    int fps10 = (int)(fps * 10.0f + 0.5f);
    int mode  = (g_ovl_open ? 1 : 0) | (g_ovl_kbd_open ? 2 : 0) | (want_hud ? 4 : 0)
              | (g_ovl_es_open ? 8 : 0) | ((es_hud_mode & 3) << 4);

    if (g_ovl_status_ttl > 0) {
        g_ovl_status_ttl--;
        if (g_ovl_status_ttl == 0) {
            g_ovl_status[0] = '\0';
            g_ovl_dirty = 1;
        }
    }

    static char s_last_es_line[96] = "";
    if (g_ovl_open || g_ovl_es_open || es_hud_mode > 0) {
        char cur_es[96];
        if (g_ovl_es_open) {
            sc2_es_lobby_snapshot_t lb;
            sc2_es_get_lobby(&lb);
            static sc2_es_lobby_snapshot_t last;
            if (memcmp(&last, &lb, sizeof(lb))) {
                last = lb;
                g_ovl_dirty = 1;
            }
            snprintf(cur_es, sizeof(cur_es), "%d:%u:%u:%u:%u:%u:%u:%u:%s",
                     lb.online, lb.room_code, lb.player_count, lb.in_match,
                     lb.game_speed, lb.match_mode, lb.local_race, lb.local_ready, lb.map_name);
        } else if (es_hud_mode > 0) {
            snprintf(cur_es, sizeof(cur_es), "%s", es_banner);
        } else {
            sc2_es_status_line(cur_es, sizeof(cur_es));
        }
        if (strcmp(cur_es, s_last_es_line) != 0) {
            snprintf(s_last_es_line, sizeof(s_last_es_line), "%s", cur_es);
            g_ovl_dirty = 1;
        }
    }
    int need_redraw = g_ovl_dirty || (mode != s_last_mode) || (g_ovl_fps_hud && fps10 != s_last_fps10);
    if (!need_redraw) return 1;

    g_ovl_dirty = 0;
    s_last_fps10 = fps10;
    s_last_mode = mode;

    /* Clear canvas to transparent */
    memset(rgba, 0, (size_t)w * (size_t)h * 4u);

    /* Compact Live FPS HUD (top-left) */
    if (g_ovl_fps_hud) {
        char hud[48];
        snprintf(hud, sizeof(hud), "%4.1f FPS  %4.1f MS", (double)fps, (double)ms);
        ovl_px_rect(rgba, w, h, 8, 8, 134, 24, ovl_pack_rgba(8, 14, 24, 185));
        ovl_px_rect(rgba, w, h, 8, 8, 134, 9,  ovl_pack_rgba(40, 190, 255, 220));
        ovl_px_rect(rgba, w, h, 8, 23, 134, 24, ovl_pack_rgba(40, 190, 255, 220));
        uint32_t fcol = (fps >= 20.0f) ? ovl_pack_rgba(110, 255, 140, 255)
                      : (fps >= 15.0f) ? ovl_pack_rgba(255, 230, 100, 255)
                                       : ovl_pack_rgba(255, 120, 100, 255);
        ovl_px_text(rgba, w, h, 14, 12, 1, hud, fcol);
    }

    /* Live EutherSphere On-Screen Banner (WAITING FOR FRIEND or SYNCED pill) */
    if (es_hud_mode == 2) {
        /* Centered prominent waiting banner so screen is NEVER mysteriously black! */
        ovl_px_rect(rgba, w, h, 118, 28, 522, 54, ovl_pack_rgba(255, 190, 45, 240));
        ovl_px_rect(rgba, w, h, 120, 30, 520, 52, ovl_pack_rgba(14, 20, 34, 238));
        ovl_px_text(rgba, w, h, 132, 37, 1, es_banner, ovl_pack_rgba(255, 225, 110, 255));
    } else if (es_hud_mode == 1) {
        ovl_px_rect(rgba, w, h, 140, 8, 284, 24, ovl_pack_rgba(8, 24, 18, 195));
        ovl_px_rect(rgba, w, h, 140, 8, 284, 9,  ovl_pack_rgba(60, 240, 140, 230));
        ovl_px_rect(rgba, w, h, 140, 23, 284, 24, ovl_pack_rgba(60, 240, 140, 230));
        ovl_px_text(rgba, w, h, 146, 12, 1, es_banner, ovl_pack_rgba(110, 255, 165, 255));
    }

    if (g_ovl_es_open) {
        sc2_es_lobby_snapshot_t lb;
        sc2_es_get_lobby(&lb);
        static const char *es_races[4]  = { "TERRAN", "PROTOSS", "ZERG", "RANDOM" };
        static const char *es_speeds[3] = { "NORMAL", "FAST", "FASTER" };
        static const char *es_modes[2]  = { "CO-OP CAMPAIGN", "1V1 SKIRMISH" };
        uint32_t race_cols[4] = {
            ovl_pack_rgba(90, 225, 255, 255),  /* Terran Cyan */
            ovl_pack_rgba(255, 215, 80, 255),  /* Protoss Gold */
            ovl_pack_rgba(225, 115, 255, 255), /* Zerg Purple */
            ovl_pack_rgba(240, 245, 255, 255), /* Random White */
        };

        int px0 = 64, py0 = 26, px1 = 576, py1 = 336;
        ovl_px_rect(rgba, w, h, px0 - 2, py0 - 2, px1 + 2, py1 + 2, ovl_pack_rgba(40, 210, 255, 245));
        ovl_px_rect(rgba, w, h, px0, py0, px1, py1, ovl_pack_rgba(8, 13, 24, 242));

        /* Title + Status Pill */
        ovl_px_text(rgba, w, h, px0 + 14, py0 + 10, 2, "EUTHERSPHERE", ovl_pack_rgba(65, 220, 255, 255));
        ovl_px_text(rgba, w, h, px0 + 168, py0 + 16, 1, "MULTIPLAYER LOBBY", ovl_pack_rgba(160, 210, 240, 255));
        if (lb.online && lb.room_code) {
            char cbadge[24];
            snprintf(cbadge, sizeof(cbadge), "CODE %u", lb.room_code);
            ovl_px_rect(rgba, w, h, px1 - 102, py0 + 9, px1 - 14, py0 + 27, ovl_pack_rgba(18, 95, 58, 240));
            ovl_px_text(rgba, w, h, px1 - 92, py0 + 14, 1, cbadge, ovl_pack_rgba(130, 255, 175, 255));
        } else {
            ovl_px_rect(rgba, w, h, px1 - 88, py0 + 9, px1 - 14, py0 + 27, ovl_pack_rgba(35, 50, 75, 240));
            ovl_px_text(rgba, w, h, px1 - 76, py0 + 14, 1, "OFFLINE", ovl_pack_rgba(160, 195, 220, 255));
        }
        ovl_px_rect(rgba, w, h, px0 + 12, py0 + 31, px1 - 12, py0 + 33, ovl_pack_rgba(40, 155, 215, 220));

        /* Live Player Roster Panel (2 slots) */
        ovl_px_rect(rgba, w, h, px0 + 12, py0 + 39, px1 - 12, py0 + 95, ovl_pack_rgba(14, 23, 40, 240));
        ovl_px_text(rgba, w, h, px0 + 20, py0 + 44, 1, "COMMANDERS IN ROOM:", ovl_pack_rgba(120, 190, 230, 255));
        for (int s = 0; s < 2; ++s) {
            int sy = py0 + 58 + s * 17;
            char prow[80];
            if (lb.online && s < (int)lb.player_count) {
                const char *plat = (lb.players[s].platform == 2) ? "PS4"
                                 : (lb.players[s].platform == 1) ? "PC" : "LNX";
                snprintf(prow, sizeof(prow), "P%d  %-14s [%s]  %-7s  %s",
                         s + 1, lb.players[s].name, plat,
                         es_races[lb.players[s].race & 3],
                         lb.players[s].ready ? "READY" : "WAIT");
                uint32_t pcol = lb.players[s].ready ? ovl_pack_rgba(125, 255, 170, 255)
                                                    : ovl_pack_rgba(255, 230, 130, 255);
                ovl_px_text(rgba, w, h, px0 + 20, sy, 1, prow, pcol);
            } else {
                snprintf(prow, sizeof(prow), "P%d  WAITING FOR COMMANDER...", s + 1);
                ovl_px_text(rgba, w, h, px0 + 20, sy, 1, prow, ovl_pack_rgba(120, 140, 165, 255));
            }
        }

        /* 7 Interactive Lobby Rows */
        char r0[72], r1[72], r2[72], r3[72], r4[72], r5[72], r6[72];
        if (lb.stopped) snprintf(r0, sizeof(r0), "LINK:   STOPPED  [X RESET]");
        else if (lb.online) snprintf(r0, sizeof(r0), "LINK:   ONLINE (%s)  [X DISCONNECT]", lb.server_host);
        else           snprintf(r0, sizeof(r0), "LINK:   LAN AUTO-SCAN  [X CONNECT]");
        int map = ovl_room_map(&lb);
        int ready = lb.online && lb.player_count == 2 && lb.players[0].ready && lb.players[1].ready && map;
        if (map) snprintf(r1, sizeof(r1), "MAP:    < %s >", g_sc2_maps[map].label);
        else snprintf(r1, sizeof(r1), "MISSING: %.60s", lb.map_name);
        snprintf(r2, sizeof(r2), "MODE:   < %s >", es_modes[lb.match_mode & 1]);
        snprintf(r3, sizeof(r3), "RACE:   < %s >", es_races[lb.local_race & 3]);
        snprintf(r4, sizeof(r4), "SPEED:  < %s >", es_speeds[lb.game_speed % 3]);
        snprintf(r5, sizeof(r5), "STATUS: < %s >  [X TOGGLE]", lb.local_ready ? "READY" : "NOT READY");
        if (lb.stopped) snprintf(r6, sizeof(r6), "MATCH STOPPED - RESET LINK");
        else if (lb.in_match) snprintf(r6, sizeof(r6), "MATCH LIVE - O TO GO BACK");
        else if (lb.starting) snprintf(r6, sizeof(r6), "WAITING FOR SERVER...");
        else if (!map) snprintf(r6, sizeof(r6), "MAP MISSING ON THIS PS4");
        else if (lb.match_mode == 1) snprintf(r6, sizeof(r6), "X SAVE 1V1 - RESTART WITH PC WAITING");
        else if (lb.player_count != 2) snprintf(r6, sizeof(r6), "NEED 2 PLAYERS");
        else if (!ready) snprintf(r6, sizeof(r6), "BOTH PLAYERS MUST BE READY");
        else if (!lb.is_host) snprintf(r6, sizeof(r6), "WAITING FOR HOST TO START");
        else snprintf(r6, sizeof(r6), ">>> LAUNCH %s <<<", es_modes[lb.match_mode & 1]);

        const char *rows[7] = { r0, r1, r2, r3, r4, r5, r6 };
        for (int i = 0; i < 7; ++i) {
            int iy = py0 + 104 + i * 24;
            int sel = (i == g_ovl_es_cursor);
            if (sel) {
                uint32_t bg = (i == 6 && ready && !lb.stopped)
                            ? ovl_pack_rgba(20, 130, 75, 240)
                            : ovl_pack_rgba(24, 110, 175, 235);
                ovl_px_rect(rgba, w, h, px0 + 12, iy - 3, px1 - 12, iy + 15, bg);
                ovl_px_text(rgba, w, h, px0 + 18, iy + 2, 1, ">", ovl_pack_rgba(255, 240, 120, 255));
            }
            uint32_t col = sel ? ovl_pack_rgba(255, 255, 235, 255)
                         : (i == 3) ? race_cols[lb.local_race & 3]
                         : (i == 6 && ready && !lb.stopped) ? ovl_pack_rgba(120, 255, 165, 255)
                         : ovl_pack_rgba(205, 224, 242, 255);
            ovl_px_text(rgba, w, h, px0 + 28, iy + 2, 1, rows[i], col);
        }

        if (g_ovl_status[0]) {
            ovl_px_rect(rgba, w, h, px0 + 12, py1 - 36, px1 - 12, py1 - 20, ovl_pack_rgba(18, 70, 48, 240));
            ovl_px_text(rgba, w, h, px0 + 20, py1 - 32, 1, g_ovl_status, ovl_pack_rgba(130, 255, 170, 255));
        }
        ovl_px_text(rgba, w, h, px0 + 16, py1 - 14, 1,
                    "UP/DN:NAV  LT/RT:CHANGE  X:SELECT  O:BACK", ovl_pack_rgba(145, 195, 225, 255));
        return 2;
    }

    if (g_ovl_kbd_open) {
        int px0 = 110, py0 = 86, px1 = 530, py1 = 278;
        ovl_px_rect(rgba, w, h, px0 - 2, py0 - 2, px1 + 2, py1 + 2, ovl_pack_rgba(0, 190, 255, 240));
        ovl_px_rect(rgba, w, h, px0, py0, px1, py1, ovl_pack_rgba(10, 16, 28, 238));
        ovl_px_text(rgba, w, h, px0 + 16, py0 + 12, 1, "PS4 VIRTUAL KEYBOARD", ovl_pack_rgba(80, 225, 255, 255));
        ovl_px_rect(rgba, w, h, px0 + 14, py0 + 28, px1 - 14, py0 + 48, ovl_pack_rgba(20, 34, 58, 240));
        ovl_px_text(rgba, w, h, px0 + 20, py0 + 34, 1,
                    g_kbd_preview[0] ? g_kbd_preview : "(TYPE WITH X)", ovl_pack_rgba(255, 242, 180, 255));

        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 10; ++c) {
                int bx0 = px0 + 16 + c * 39;
                int by0 = py0 + 58 + r * 28;
                int sel = (r == g_kbd_row && c == g_kbd_col);
                uint32_t bg = sel ? ovl_pack_rgba(32, 130, 200, 245) : ovl_pack_rgba(20, 32, 52, 235);
                uint32_t fg = sel ? ovl_pack_rgba(255, 255, 220, 255) : ovl_pack_rgba(215, 230, 245, 255);
                ovl_px_rect(rgba, w, h, bx0, by0, bx0 + 35, by0 + 23, bg);
                char chs[2] = { g_kbd_rows[r][c], '\0' };
                ovl_px_text(rgba, w, h, bx0 + 14, by0 + 8, 1, chs, fg);
            }
        }
        ovl_px_text(rgba, w, h, px0 + 16, py1 - 16, 1,
                    "X:TYPE  SQ:BKSP  TR:SPACE  OPT:ENTER  O:CLOSE", ovl_pack_rgba(155, 200, 230, 255));
        return 2;
    }

    if (!g_ovl_open) return 2;

    /* Main StarCraft II PS4 Menu (centered on 640x360) */
    int mx0 = 100, my0 = 32, mx1 = 540, my1 = 330;
    ovl_px_rect(rgba, w, h, mx0 - 2, my0 - 2, mx1 + 2, my1 + 2, ovl_pack_rgba(0, 195, 255, 242));
    ovl_px_rect(rgba, w, h, mx0, my0, mx1, my1, ovl_pack_rgba(10, 15, 26, 238));

    ovl_px_text(rgba, w, h, mx0 + 18, my0 + 12, 2, "SC2 PS4 MENU", ovl_pack_rgba(70, 225, 255, 255));
    ovl_px_text(rgba, w, h, mx1 - 92, my0 + 18, 1, "(L3+R3)", ovl_pack_rgba(140, 195, 225, 255));
    ovl_px_rect(rgba, w, h, mx0 + 14, my0 + 32, mx1 - 14, my0 + 34, ovl_pack_rgba(40, 145, 200, 220));

    static const char *speeds[3]  = { "SLOW", "NORMAL", "FAST" };
    static const char *presets[3] = { "LOW", "MEDIUM", "HIGH" };
    char l0[64], l1[64], l2[64], l3[64], l7[64];
    snprintf(l0, sizeof(l0), "NEXT MAP: < %s >", g_sc2_maps[g_ovl_map_idx % SC2_MAP_COUNT].label);
    snprintf(l1, sizeof(l1), "GRAPHICS: < %s >  (X TO SAVE)", presets[g_ovl_gfx_preset % 3]);
    snprintf(l2, sizeof(l2), "FPS HUD:  < %s >", g_ovl_fps_hud ? "ON" : "OFF");
    snprintf(l3, sizeof(l3), "CURSOR:   < %s >", speeds[g_ovl_cursor_speed % 3]);
    {
        extern void sc2_es_status_line(char *out, size_t cap);
        sc2_es_status_line(l7, sizeof(l7));
    }

    const char *labels[OVL_ITEM_COUNT] = {
        l0, l1, l2, l3,
        "VIRTUAL KEYBOARD (A-Z / 0-9)",
        "CHEAT: TERRIBLE DAMAGE (GOD MODE)",
        "CHEAT: MORE DOTS (FREE UNITS)",
        l7,
        "EXIT GAME (FOR FAST RESTART)",
        "RESUME GAME",
    };

    for (int i = 0; i < OVL_ITEM_COUNT; ++i) {
        int iy = my0 + 40 + i * 21;
        int sel = (i == g_ovl_cursor);
        if (sel) {
            ovl_px_rect(rgba, w, h, mx0 + 14, iy - 3, mx1 - 14, iy + 14, ovl_pack_rgba(24, 110, 175, 235));
            ovl_px_text(rgba, w, h, mx0 + 20, iy + 2, 1, ">", ovl_pack_rgba(255, 240, 120, 255));
        }
        uint32_t col = sel ? ovl_pack_rgba(255, 255, 235, 255)
                     : (i == 7 ? (strstr(l7, "ON") ? ovl_pack_rgba(110, 255, 160, 255) : ovl_pack_rgba(90, 225, 255, 255))
                     : (i == 8 ? ovl_pack_rgba(255, 165, 140, 255) : ovl_pack_rgba(205, 222, 240, 255)));
        if (i == 7) {
            uint32_t dotc = strstr(l7, "ON") ? ovl_pack_rgba(70, 255, 140, 255) : ovl_pack_rgba(56, 189, 248, 220);
            ovl_px_rect(rgba, w, h, mx1 - 28, iy + 2, mx1 - 20, iy + 10, dotc);
        }
        ovl_px_text(rgba, w, h, mx0 + 30, iy + 2, 1, labels[i], col);
    }

    if (g_ovl_status[0]) {
        ovl_px_rect(rgba, w, h, mx0 + 14, my1 - 36, mx1 - 14, my1 - 20, ovl_pack_rgba(18, 70, 48, 240));
        ovl_px_text(rgba, w, h, mx0 + 22, my1 - 32, 1, g_ovl_status, ovl_pack_rgba(130, 255, 170, 255));
    }

    ovl_px_text(rgba, w, h, mx0 + 18, my1 - 14, 1,
                "UP/DN:SELECT  LT/RT:CHANGE  X:APPLY  O:CLOSE", ovl_pack_rgba(145, 195, 225, 255));
    return 2;
}

#endif /* RECOMP_PS4_OVERLAY_H */
