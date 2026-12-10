#ifndef RECOMP_PS4_OVERLAY_H
#define RECOMP_PS4_OVERLAY_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int      g_ovl_open = 0;
static int      g_ovl_kbd_open = 0;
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

static const Sc2MapEntry g_sc2_maps[] = {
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
#define SC2_MAP_COUNT ((int)(sizeof(g_sc2_maps) / sizeof(g_sc2_maps[0])))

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
        if (g_ovl_kbd_open) {
            g_ovl_kbd_open = 0;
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
    if ((pressed & btn_l3) && !(curr & btn_r3) && !g_ovl_open) {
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
                {
                    extern int sc2_es_toggle_connect(void);
                    int rc = sc2_es_toggle_connect();
                    if (rc > 0) ovl_set_status("EUTHERSPHERE: CONNECTING...");
                    else if (rc == 0) ovl_set_status("EUTHERSPHERE: DISCONNECTED");
                    else ovl_set_status("EUTHERSPHERE: SERVER UNREACHABLE");
                }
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
    int want_menu = g_ovl_open || g_ovl_kbd_open;
    int want_hud  = g_ovl_fps_hud != 0;
    if (!want_menu && !want_hud) {
        g_ovl_dirty = 1;
        return 0;
    }

    static int s_last_fps10 = -1;
    static int s_last_mode  = -1;
    int fps10 = (int)(fps * 10.0f + 0.5f);
    int mode  = (g_ovl_open ? 1 : 0) | (g_ovl_kbd_open ? 2 : 0) | (want_hud ? 4 : 0);

    if (g_ovl_status_ttl > 0) {
        g_ovl_status_ttl--;
        if (g_ovl_status_ttl == 0) {
            g_ovl_status[0] = '\0';
            g_ovl_dirty = 1;
        }
    }

    static char s_last_es_line[64] = "";
    if (g_ovl_open) {
        extern void sc2_es_status_line(char *out, size_t cap);
        char cur_es[64];
        sc2_es_status_line(cur_es, sizeof(cur_es));
        if (strcmp(cur_es, s_last_es_line) != 0) {
            snprintf(s_last_es_line, sizeof(s_last_es_line), "%s", cur_es);
            g_ovl_dirty = 1;
        }
    }
    int need_redraw = g_ovl_dirty || (mode != s_last_mode) || (want_hud && fps10 != s_last_fps10);
    if (!need_redraw) return 1;

    g_ovl_dirty = 0;
    s_last_fps10 = fps10;
    s_last_mode = mode;

    /* Clear canvas to transparent */
    memset(rgba, 0, (size_t)w * (size_t)h * 4u);

    /* Compact Live FPS HUD (top-left) */
    if (want_hud) {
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
