#include "../progress.h"
#include "../frontend.h"
#include "sc2_euthersphere.h"
#include "lobby.h"
#include "pixel_text.h"
#include "recomp_hal.h"

#include "campaign.h"
#include <math.h>
#include <dirent.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>
#ifdef __PS4__
#include <orbis/SystemService.h>
#include <unistd.h>
#include "../ps4_diagnostics.h"
#endif

#define RGB(r, g, b) ovl_pack_rgba(r, g, b, 255)
#define ICE RGB(225, 245, 255)
#define BLUE RGB(99, 194, 249)
#define SEA RGB(82, 237, 192)
#define DIM RGB(137, 175, 203)
#define GOLD RGB(254, 193, 96)
#ifdef __PS4__
#define ACTION "X"
#define BACK "O"
#define NETWORK_KEY "SQUARE"
#else
#define ACTION "ENTER"
#define BACK "ESC"
#define NETWORK_KEY "N"
#endif

static uint32_t *screen;
static int quit, coop_lobby;
static int installed(const char *root, const char *file);
static const char *races[] = {"TERRAN", "PROTOSS", "ZERG", "RANDOM"};
static const char *speeds[] = {"NORMAL", "FAST", "FASTER"};
static const char *routes[] = {"CREATE WITH CODE", "JOIN WITH CODE", "CREATE OPEN ROOM", "FIND OPEN ROOM", "ALLOW WATCHERS", "WATCH WITH CODE", "LAST REPLAY", "QUICK MATCH"};
static const char *verbs[] = {"CREATE ROOM", "JOIN ROOM", "CREATE ROOM", "FIND MATCH", "CREATE ROOM", "WATCH MATCH", "PLAY REPLAY", "FIND OPPONENT"};

static void box(int x, int y, int w, int h, uint32_t color) {
    ovl_px_rect(screen, LB_W, LB_H, x, y, x + w, y + h, color);
}
static void label(int x, int y, int size, const char *s, uint32_t color) {
    ovl_px_text(screen, LB_W, LB_H, x, y, size, s, color);
}
static void base(const char *heading) {
    for (int y = 0; y < LB_H; ++y)
        box(0, y, LB_W, 1, RGB(5, 14 + (360 - y) / 25, 28 + (360 - y) / 14));
    for (unsigned i = 1; i < 170; ++i) {
        unsigned n = 2654435761u * i;
        box(n % 640, (n >> 9) % 360, 1, 1, RGB(41, 67, 92));
    }
    for (int i = 0; i < 3; ++i)
        box(34 + 7 * i, 17 + 4 * i, 5, 19 - 4 * i, SEA);
    label(64, 20, 2, "EUTHERSPHERE", ICE);
    label(417, 24, 1, coop_lobby ? "STARCRAFT II    /    CO-OP" : "STARCRAFT II    /    1V1 SKIRMISH", BLUE);
    box(34, 49, 572, 1, RGB(39, 81, 112));
    label(34, 67, 2, heading, ICE);
    box(34, 315, 572, 1, RGB(39, 81, 112));
}
static int frame(void) {
    int k = hal_lobby_frame(screen);
    if (k == LB_QUIT)
        quit = 1;
    return k;
}
static void row(int i, int selected, const char *title, const char *value, int enabled) {
    int y = 99 + i * 32;
    box(34, y, 572, 29, selected ? RGB(22, 76, 108) : RGB(12, 35, 55));
    if (selected)
        box(34, y, 4, 29, SEA);
    label(50, y + 11, 1, title, enabled ? BLUE : DIM);
    label(211, y + 8, 2, value, enabled ? ICE : DIM);
    if (selected && enabled && i < 5)
        label(565, y + 8, 2, "<>", SEA);
}

static int waiting(const sc2_es_lobby_snapshot_t *s) {
    char line[96];
    base(s->room_id ? "MATCH LOBBY" : "FINDING ROOM");
    label(270, 71, 1, frontend_online ? "ONLINE" : "LAN", SEA);
    if (s->room_code) {
        snprintf(line, sizeof(line), "CODE %04u", s->room_code);
        label(444, 65, 3, line, SEA);
    }
    snprintf(line, sizeof(line), "%.52s   /   %s", s->map_name, speeds[s->game_speed % 3]);
    label(35, 104, 1, line, DIM);
    if (s->ping_ms) {
        snprintf(line, sizeof(line), "%u MS", s->ping_ms);
        label(546, 104, 1, line, BLUE);
    }
    for (int i = 0; i < 2; ++i) {
        const sc2_es_peer_view_t *p = &s->players[i];
        int x = 34 + i * 291;
        box(x, 130, 281, 101, RGB(12, 35, 55));
        box(x, 130, 281, 2, i ? GOLD : BLUE);
        label(x + 17, 145, 1, i ? "02    GUEST" : "01    HOST", i ? GOLD : BLUE);
        if (i >= s->player_count) {
            label(x + 17, 174, 2, "WAITING...", DIM);
            continue;
        }
        snprintf(line, sizeof(line), "%.20s", p->name);
        label(x + 17, 169, 2, line, ICE);
        label(x + 17, 202, 1, coop_lobby ? "SHARED CONTROL" : races[p->race & 3], BLUE);
        label(x + 182, 202, 1, p->ready ? "READY" : "NOT READY", p->ready ? SEA : GOLD);
    }
    if (s->has_spectator && !s->spectator)
        label(35, 292, 1, "SPECTATOR CONNECTED", GOLD);
    label(35, 258, 2,
          s->starting      ? "STARTING..."
          : !s->room_id    ? "WAITING FOR HOST"
          : s->spectator   ? "WATCHING - WAITING FOR PLAYERS"
          : s->local_ready ? "WAITING FOR OPPONENT"
                           : ACTION "  READY UP",
          SEA);
    label(35, 333, 1, s->spectator ? BACK "  LEAVE ROOM" : ACTION "  TOGGLE READY       " BACK "  LEAVE ROOM",
          DIM);
    int k = frame();
    if (quit || k == LB_BACK)
        return -1;
    return !s->spectator && k == LB_OK && s->room_id;
}

#include "league.inc"

static int compare_map(const void *a, const void *b) { return strcmp(a, b); }
static int maps_at(const char *root, char names[][64]) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/Maps/Melee", root);
    if (n < 0 || (size_t)n >= sizeof(path))
        return 0;
    DIR *dir = opendir(path);
    if (!dir)
        return 0;
    int count = 0;
    struct dirent *entry;
    while (count < 64 && (entry = readdir(dir))) {
        const char *name = entry->d_name;
        size_t len = strlen(name);
        if (len <= 7 || len + 6 >= 64 || strcasecmp(name + len - 7, ".SC2Map"))
            continue;
        char file[1200];
        snprintf(file, sizeof(file), "%s/%s/MapInfo", path, name);
        FILE *f = fopen(file, "rb");
        if (!f)
            continue;
        fclose(f);
        memcpy(names[count], "Melee/", 6);
        memcpy(names[count++] + 6, name, len + 1);
    }
    closedir(dir);
    qsort(names, count, 64, compare_map);
    return count;
}

static int multiplayer(const char *root, int coop) {
    coop_lobby = coop;
    char maps[64][64], code[] = "1000", map_text[32];
    int count = coop ? 0 : maps_at(root, maps), map = 0, route = 0, cursor = 0, digit = -1, result = 0;
    if (coop && installed(root, "Campaigns/Liberty.SC2Campaign/Base.SC2Maps"))
        for (int i = 1; i < SC2_BUILTIN_MAP_COUNT; i++)
            strcpy(maps[count++], g_sc2_builtin_maps[i].arg);
    for (int i = 0; i < count; ++i)
        if (!strcmp(maps[i], "Melee/Simple64_WoL.SC2Map"))
            map = i;
    const char *args = getenv("SC2_ARGS");
    if (args && !strncmp(args, "-run ", 5))
        for (int i = 0; i < count; ++i)
            if (!strcmp(maps[i], args + 5))
                map = i;
    setenv("SC2_ARGS", "", 1);
    sc2_es_selection_t pick = {0};
    const char *error = count ? "" : coop ? "CAMPAIGN ARCHIVE MISSING" : "NO CONVERTED MELEE MAPS FOUND";
    while (!quit) {
        int quick = !coop && route == 7, replay = !coop && route == 6;
        int host = coop ? route == 0 : !quick && route % 2 == 0;
        int watching = coop ? route == 2 : route == 5, needs_code = route == 1 || watching;
        base(coop ? "CO-OP CAMPAIGN" : quick ? "QUICK MATCH" : "PLAY WITH A FRIEND");
        box(355, 60, 251, 29, RGB(12, 35, 55));
        label(367, 68, 2, frontend_online ? "ONLINE" : "LAN", SEA);
        label(467, 72, 1, NETWORK_KEY "  SWITCH", BLUE);
        snprintf(map_text, sizeof(map_text), "%.27s", count ? maps[map] + 6 : "NO MAPS");
        char *ext = strstr(map_text, ".SC2Map");
        if (ext)
            *ext = 0;
        row(0, cursor == 0, "MATCH", watching ? "WATCH WITH CODE" : routes[route], 1);
        row(1, cursor == 1, coop ? "MISSION" : "MAP",
            replay ? "FROM RECORDING" : coop && count ? g_sc2_builtin_maps[map + 1].label : map_text, count > 0);
        if (replay || watching)
            row(2, 0, "YOUR ROLE", "SPECTATOR", 0);
        else if (coop)
            row(2, 0, "YOUR ROLE", watching ? "SPECTATOR" : "SHARED CONTROL", 0);
        else
            row(2, cursor == 2, "YOUR RACE", races[pick.race], 1);
        row(3, cursor == 3, "SPEED",
            replay ? "FROM RECORDING" : coop ? "MISSION DEFAULT"
            : quick ? "FASTER"
            : host ? speeds[pick.speed]
                   : "SET BY HOST",
            host && !coop && !replay);
        row(4, cursor == 4, "ROOM CODE",
            needs_code   ? code
            : replay ? "OFFLINE" : quick ? "AUTOMATIC"
            : (route == 0 || route == 4) ? "ASSIGNED ON CREATE"
                         : "OPEN",
            needs_code);
        if (digit >= 0)
            box(211 + 12 * digit, 250, 10, 2, GOLD);
        row(5, cursor == 5, coop ? "CO-OP" : "1V1", watching ? "WATCH MATCH" : verbs[route], count > 0);
        if (*error)
            label(35, 299, 1, error, GOLD);
        else if (digit >= 0)
            label(35, 299, 1, "UP/DOWN CHANGE DIGIT     LEFT/RIGHT MOVE     " ACTION " DONE", SEA);
        else
            label(35, 299, 1,
                  coop ? "SHARE CODE TO WATCH BEFORE START    /    SELECT THE SAME MISSION"
                       : replay ? "REPLAY YOUR LAST 1V1 ON THIS DEVICE"
                       : route == 4 ? "SHARE THE CODE WITH WATCHERS BEFORE READY"
                       : quick ? "AUTO PAIR ON THIS MAP    /    NO CODE NEEDED"
                       : "BOTH PLAYERS MUST SELECT THE SAME MAP",
                  DIM);
        label(35, 333, 1, "UP/DOWN SELECT    LEFT/RIGHT CHANGE    " ACTION " CONFIRM    " BACK " MAIN MENU",
              DIM);
        int k = frame();
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
        if (!k || quit)
            continue;
        if (k == LB_NETWORK) {
            frontend_online = !frontend_online;
            if (count) error = "";
            continue;
        }
        if (count)
            error = "";
        if (digit >= 0) {
            if (k == LB_BACK || k == LB_OK) {
                digit = -1;
                cursor = 5;
            } else if (k == LB_LEFT || k == LB_RIGHT)
                digit = (digit + (k == LB_LEFT ? 3 : 1)) % 4;
            else if (k == LB_UP || k == LB_DOWN) {
                int min = digit == 0;
                code[digit] = '0' + min + (code[digit] - '0' - min + (k == LB_UP ? 1 : 9 - min)) % (10 - min);
            } else if (k >= LB_DIGIT && (digit || k > LB_DIGIT)) {
                code[digit++] = '0' + k - LB_DIGIT;
                if (digit == 4) {
                    digit = -1;
                    cursor = 5;
                }
            }
            continue;
        }
        if (k == LB_BACK)
            break;
        if (k == LB_UP || k == LB_DOWN) {
            do
                cursor = (cursor + (k == LB_UP ? 5 : 1)) % 6;
            while ((replay && cursor > 0 && cursor < 5) || (watching && cursor == 2) ||
                   (coop && (cursor == 2 || cursor == 3)) || (cursor == 3 && !host) ||
                   (cursor == 4 && !needs_code));
            continue;
        }
        int dir = k == LB_LEFT ? -1 : 1;
        switch (cursor) {
        case 0:
            route = coop ? (route + 3 + dir) % 3 : (route + 8 + dir) % 8;
            break;
        case 1:
            if (count)
                map = (map + count + dir) % count;
            break;
        case 2:
            pick.race = (pick.race + 4 + dir) % 4;
            break;
        case 3:
            pick.speed = (pick.speed + 3 + dir) % 3;
            break;
        case 4:
            digit = 0;
            break;
        case 5:
            if (k != LB_OK || !count)
                break;
            if (replay) {
                if (sc2_es_replay(root)) { result = 1; goto done; }
                error = "NO RECORDING OR MAP DOES NOT MATCH";
                break;
            }
            strcpy(pick.map, maps[map]);
            pick.online = frontend_online;
            pick.host = host;
            pick.quick = quick;
            if (quick) pick.speed = 2;
            pick.invite = coop || route < 2 || route == 4 || watching;
            pick.watchable = !coop && route == 4;
            pick.spectator = watching;
            pick.coop = coop;
            pick.code = (uint16_t)atoi(code);
            base("CONNECTING TO RELAY...");
            hal_lobby_frame(screen);
            if (sc2_es_pair(root, &pick, waiting) > 0) {
                base("LOADING MATCH...");
                hal_lobby_frame(screen);
                result = 1;
                goto done;
            }
            error = sc2_es_pair_error();
            break;
        }
    }
done:
    return quit ? -1 : result;
}

/* Bake the planet once. Only the star field moves while the menu is idle. */
static void sky(uint32_t *background) {
    for (int y = 0; y < LB_H; y++)
        for (int x = 0; x < LB_W; x++) {
            float u = (x - 538) / 145.f, v = (y - 231) / 145.f;
            float r = sqrtf(u * u + v * v);
            float glow = 1.f / (1.f + 20.f * fabsf(r - 1.f));
            float sun = fmaxf(0.f, -0.61f * u - 0.78f * v);
            float light = glow * (0.14f + sun);
            float a = 4, b = 11, c = 25;
            if (r < 1.f) {
                float depth = sqrtf(1.f - r * r);
                float stripe = sinf(82.f * v + 21.f * u + 6.f * depth + 1.6f * sinf(31.f * u + 8.f * v));
                float day = fmaxf(0.f, sun - 1.10f * depth) * (0.8f + stripe * 0.14f);
                a += day * 43;
                b += day * 102;
                c += day * 145;
            } else {
                float band = 1.f / (1.f + fabsf(y - 225 + 0.38f * x) / 30.f);
                a += band * 9;
                b += band * 18;
                c += band * 31;
            }
            background[y * LB_W + x] =
                RGB(fminf(255, a + light * 99), fminf(255, b + light * 159), fminf(255, c + light * 199));
        }
}

static void backdrop(const uint32_t *background) {
    memcpy(screen, background, LB_W * LB_H * sizeof(*screen));
    uint32_t t = hal_get_time_ms();
    for (unsigned i = 1; i < 470; i++) {
        unsigned n = i * 2654435761u;
        n ^= n >> 16;
        n *= 0x85ebca6bu;
        n ^= n >> 13;
        int x = (n % 640 + t / (110 + i % 5 * 61)) % 640, y = (n >> 12) % 360;
        if ((x - 538) * (x - 538) + (y - 231) * (y - 231) < 146 * 146)
            continue;
        int glow = 45 + (n >> 25);
        box(x, y, 1, 1, RGB(glow, glow + 18, glow + 41));
        if (i % 39 == 0) {
            box(x - 1, y, 3, 1, BLUE);
            box(x, y - 1, 1, 3, ICE);
        }
    }
}

/* A quiet four-chord loop generated locally; the HAL copies the PCM. */
static uint32_t score(void) {
    static const float notes[][4] = {{110, 164.81f, 220, 329.63f},
                                     {87.31f, 130.81f, 220, 261.63f},
                                     {130.81f, 196, 261.63f, 392},
                                     {98, 146.83f, 220, 293.66f}};
    enum { rate = 16000, bar = rate * 4 };
    int16_t *pcm = malloc(4 * bar * sizeof(*pcm));
    if (!pcm)
        return 0;
    for (int j = 0; j < 4; j++) {
        for (int i = 0; i < bar; i++) {
            float t = (float)i / rate;
            float env = fminf(1.f, fminf(t, 4.f - t) * 1.5f);
            float s = 0;
            for (int k = 0; k < 4; k++) {
                float phase = 6.2831853f * notes[j][k] * (t - 0.43f * k);
                if (phase > 0)
                    s += sinf(phase) * fminf(1.f, (t - 0.43f * k) * 4.f) / (k + 1);
            }
            pcm[j * bar + i] = (int16_t)(1900 * s * env);
        }
    }
    uint32_t id = hal_audio_create_buffer(rate, 1, 16);
    if (id)
        hal_audio_upload_pcm(id, (const uint8_t *)pcm, 4 * bar * sizeof(*pcm));
    free(pcm);
    return id;
}

static int installed(const char *root, const char *file) {
    char path[1024];
    int n = snprintf(path, sizeof(path), "%s/%s", root, file);
    if (n < 0 || (size_t)n >= sizeof(path))
        return 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

static int skirmish(const char *root) {
    static const char *levels[] = {"VERY EASY", "EASY", "MEDIUM", "HARD", "VERY HARD"};
    char maps[64][64], line[80];
    int count = maps_at(root, maps), cursor = 0;
    int valid = 0;
    for (int i = 0; i < count; ++i) {
        if (!frontend_ai_map(maps[i])) continue;
        if (valid != i) strcpy(maps[valid], maps[i]);
        valid++;
    }
    count = valid;
    int values[] = {0, 0, 1, 2}, limits[] = {count, 4, 4, 5};
    for (int i = 0; i < count; ++i)
        if (!strcmp(maps[i], "Melee/Simple64_WoL.SC2Map")) values[0] = i;
    const char *error = count ? "" : "NO CONVERTED MELEE MAPS FOUND";
    while (!quit) {
        base("SKIRMISH");
        const char *map = count ? maps[values[0]] : NULL;
        snprintf(line, sizeof(line), "%.27s", map ? map + 6 : "NO MAPS");
        char *ext = strstr(line, ".SC2Map");
        if (ext) *ext = 0;
        row(0, cursor == 0, "MAP", line, count > 0);
        row(1, cursor == 1, "YOUR RACE", races[values[1]], 1);
        row(2, cursor == 2, "COMPUTER", races[values[2]], 1);
        row(3, cursor == 3, "DIFFICULTY", levels[values[3]], 1);
        row(4, cursor == 4, "OFFLINE", "START GAME", count > 0);
        label(35, 299, 1, error, GOLD);
        label(35, 330, 1, "UP/DOWN SELECT    LEFT/RIGHT CHANGE    " ACTION " CONFIRM    " BACK " BACK", ICE);
        int k = frame();
        if (k == LB_BACK) break;
        if (k == LB_UP || k == LB_DOWN)
            cursor = (cursor + (k == LB_UP ? 4 : 1)) % 5;
        if ((k == LB_LEFT || k == LB_RIGHT) && cursor < 4 && limits[cursor]) {
            int n = limits[cursor];
            values[cursor] = (values[cursor] + n + (k == LB_LEFT ? -1 : 1)) % n;
            if (count) error = "";
        }
        if (k == LB_OK && cursor < 4) cursor++;
        else if (k == LB_OK && map) {
            int p1 = values[1] == 3 ? (int)(time(NULL) % 3) : values[1];
            int p2 = values[2] == 3 ? (int)((time(NULL) / 3) % 3) : values[2];
            if (!frontend_prepare_ai(map, p1, p2, values[3])) {
                error = "CHECK THE MAP SCRIPT AND TEMP FOLDER";
                continue;
            }
            snprintf(line, sizeof(line), "-run %s", map);
            if (setenv("SC2_ARGS", line, 1)) return -1;
            sc2_es_start_ai(p1, p2, values[3]);
            return 1;
        }
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
    }
    return 0;
}

static int campaign(const char *root, const uint32_t *background) {
    int available[SC2_BUILTIN_MAP_COUNT], count = 0, pos = 0;
    int archive = installed(root, "Campaigns/Liberty.SC2Campaign/Base.SC2Maps");
    for (int i = 1; i < SC2_BUILTIN_MAP_COUNT; i++) {
        char file[128];
        snprintf(file, sizeof(file), "Maps/%s", g_sc2_builtin_maps[i].arg);
        if (archive || installed(root, file))
            available[count++] = i;
    }
    CampaignProgress progress = campaign_load(root);
    int next = campaign_continue(progress, available, count);
    for (int i = 0; i < count; i++)
        if (available[i] == next) pos = i;
    int warning = 0;
    while (!quit) {
        backdrop(background);
        label(34, 28, 1, "WINGS OF LIBERTY    /    CAMPAIGN", SEA);
        int resume = count && next == available[pos] && (progress.completed || progress.last);
        label(34, 53, 3, resume ? "CONTINUE CAMPAIGN" : "SELECT MISSION", ICE);
        int start = (pos / 7) * 7;
        char line[80];
        snprintf(line, sizeof(line), "%02d / %02d", count ? pos + 1 : 0, count);
        label(512, 57, 2, line, BLUE);
        for (int i = start; i < count && i < start + 7; i++) {
            int y = 93 + (i - start) * 30;
            box(34, y, 431, 27, i == pos ? RGB(19, 80, 109) : RGB(9, 28, 47));
            if (i == pos)
                box(34, y, 4, 27, SEA);
            label(48, y + 7, 2, g_sc2_builtin_maps[available[i]].label, i == pos ? ICE : DIM);
            unsigned bit = 1u << available[i];
            if (progress.completed & bit) label(481, y + 8, 1, "COMPLETED", SEA);
            else if (available[i] == next) label(481, y + 8, 1, "NEXT", GOLD);
            else if (progress.available & bit) label(481, y + 8, 1, "AVAILABLE", BLUE);
        }
        if (!count)
            label(34, 113, 2, "NO CAMPAIGN MAPS FOUND", GOLD);
        label(34, 316, 1, "UP/DOWN MISSION    LEFT/RIGHT PAGE    " ACTION " LAUNCH    " BACK " BACK", ICE);
        label(34, 336, 1, warning ? "BOOKMARK FAILED    " ACTION " LAUNCH ANYWAY" :
              "MISSIONS START FROM THE BEGINNING    /    FREE SELECT", warning ? GOLD : DIM);
        int k = frame();
        if (k == LB_BACK)
            break;
        if (count) {
            if (k && k != LB_OK) warning = 0;
            if (k == LB_DOWN || k == LB_UP)
                pos = (pos + count + (k == LB_UP ? -1 : 1)) % count;
            if (k == LB_RIGHT)
                pos = start + 7 < count ? start + 7 : 0;
            if (k == LB_LEFT)
                pos = start ? start - 7 : ((count - 1) / 7) * 7;
            if (k == LB_OK) {
                if (!warning && !campaign_bookmark(root, available[pos])) {
                    warning = 1;
                    continue;
                }
                snprintf(line, sizeof(line), "-run %s", g_sc2_builtin_maps[available[pos]].arg);
                if (setenv("SC2_ARGS", line, 1))
                    return -1;
#ifdef __PS4__
                extern const char *ps4_campaign_label;
                ps4_campaign_label = g_sc2_builtin_maps[available[pos]].label;
#endif
                sc2_es_start_offline();
                box(34, 306, 400, 44, RGB(7, 21, 36));
                label(46, 318, 2, "LOADING MISSION...", SEA);
                hal_lobby_frame(screen);
                return 1;
            }
        }
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
    }
    return 0;
}

#ifdef __PS4__
/* Keep the menu, audio and scanout alive while the user decides. */
static int confirm_exit(void) {
    box(32, 113, 576, 232, RGB(9, 29, 48));
    box(32, 113, 576, 2, SEA);
    label(57, 159, 3, "EXIT TO PS4 HOME?", ICE);
    label(57, 246, 2, "X  EXIT     O  CANCEL", SEA);
    for (;;) {
        int key = frame();
        if (key == LB_BACK || key == LB_QUIT)
            return 0;
        if (key == LB_OK) {
            /* Match the in-game exit path instead of returning from main. */
            int rc = sceSystemServiceLoadExec("exit", NULL);
            if (rc < 0) {
                char error[80];
                snprintf(error, sizeof error, "[frontend] exit failed 0x%x", (unsigned)rc);
                ps4_fault(error);
                return -1;
            }
            _exit(0);
        }
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
    }
}
#endif

int sc2_frontend(const char *root, int start_in_lobby, const sc2_es_selection_t *resume) {
    const size_t bytes = LB_W * LB_H * sizeof(*screen);
    screen = malloc(bytes);
    uint32_t *background = malloc(bytes);
    if (!screen || !background || hal_lobby_begin() < 0) {
        free(background);
        free(screen);
        return -1;
    }
    quit = 0;
    int selected = start_in_lobby, result = 0;
    uint32_t music = 0;
    const char *notice = frontend_load_failed ? "MAP LOAD FAILED    ACTOR CONFIG    TRY AGAIN" : "";
    if (start_in_lobby && !resume->rematch)
        result = multiplayer(root, 0);
    /* Match normal menu startup and audio teardown on a warm relaunch. */
    if (!quit && !result) {
        sky(background);
        music = score();
        if (music)
            hal_audio_play(music, 1);
    }
    if (resume->rematch) {
        selected = resume->coop ? 2 : 1;
        coop_lobby = resume->coop;
        base("REMATCH...");
        hal_lobby_frame(screen);
        if (sc2_es_pair(root, resume, waiting) > 0) result = 1;
        else notice = sc2_es_pair_error();
    }
    if (resume->ranked_name[0]) {
        selected = 4;
        result = league_menu(root, resume->league_id);
    }
    int sound = music != 0;
    while (!quit && !result) {
        backdrop(background);
        label(42, 33, 1, "EUTHERSPHERE    /    SEASON ZERO", SEA);
        label(40, 70, 4, "STARCRAFT II", ICE);
        label(42, 113, 2, "WINGS OF LIBERTY", BLUE);
        for (int i = 0; i < 4; i++) {
            int y = 135 + i * 40;
            box(40, y, 296, 37, selected == i ? RGB(16, 71, 99) : RGB(9, 29, 48));
            if (selected == i)
                box(40, y, 4, 37, SEA);
            label(57, y + 4, 2,
                  i == 3 ? "SKIRMISH" : i == 2 ? "CO-OP"
                  : i    ? "MULTIPLAYER"
                         : "CAMPAIGN",
                  selected == i ? ICE : DIM);
            label(57, y + 24, 1,
                  i == 3 ? "OFFLINE    /    VS COMPUTER" : i == 2 ? "SHARED CAMPAIGN    /    PLAY OR WATCH"
                  : i    ? "1V1    /    QUICK MATCH AND REPLAYS"
                         : "SINGLE PLAYER    /    MISSION SELECT",
                  selected == i ? SEA : DIM);
            if (selected == i)
                label(308, y + 11, 2, ">", SEA);
        }
        box(350,255,250,37,selected==4?RGB(16,71,99):RGB(9,29,48));
        label(363,259,2,"LEAGUE",selected==4?SEA:ICE);
        label(363,279,1,"RANKED    /    FRIENDS",selected==4?SEA:BLUE);
        if (*notice) label(41, 297, 1, notice, GOLD);
#ifdef __PS4__
        else label(41, 297, 1, "IN GAME    L3 + R3    MENU OR REMATCH", DIM);
#else
        else label(41, 297, 1, "IN GAME    CTRL F8 MENU    CTRL F9 REMATCH", DIM);
#endif
        box(40, 305, 560, 1, RGB(54, 91, 117));
        label(41, 324, 1, "UP/DOWN SELECT    " ACTION " OPEN    " BACK " EXIT", ICE);
        if (music)
            label(440, 324, 1, sound ? "LEFT/RIGHT MUSIC ON" : "LEFT/RIGHT MUSIC OFF", BLUE);
        int k = frame();
        if (k) notice = "";
        if (k == LB_BACK) {
#ifdef __PS4__
            if (confirm_exit() < 0)
                notice = "EXIT FAILED    USE THE PS BUTTON";
            continue;
#else
            break;
#endif
        }
        if (k == LB_UP || k == LB_DOWN)
            selected = (selected + (k == LB_UP ? 4 : 1)) % 5;
        if (music && (k == LB_LEFT || k == LB_RIGHT)) {
            sound = !sound;
            if (sound)
                hal_audio_play(music, 1);
            else
                hal_audio_stop(music);
        }
        if (k == LB_OK)
            result = selected == 4 ? league_menu(root, 0) : selected == 3 ? skirmish(root) : selected ? multiplayer(root, selected == 2) : campaign(root, background);
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
    }
    if (music) {
        hal_audio_stop(music);
        hal_audio_destroy_buffer(music);
    }
    hal_lobby_end();
    free(background);
    free(screen);
    return result;
}
