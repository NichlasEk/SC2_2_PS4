#include "sc2_euthersphere.h"
#include "lobby.h"
#include "pixel_text.h"
#include "recomp_hal.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>

#define RGB(r, g, b) ovl_pack_rgba(r, g, b, 255)
#define ICE RGB(225, 245, 255)
#define BLUE RGB(99, 194, 249)
#define SEA RGB(82, 237, 192)
#define DIM RGB(137, 175, 203)
#define GOLD RGB(254, 193, 96)
#ifdef __PS4__
#define ACTION "X"
#define BACK "O"
#else
#define ACTION "ENTER"
#define BACK "ESC"
#endif

static uint32_t *screen;
static int quit;
static const char *races[] = {"TERRAN", "PROTOSS", "ZERG", "RANDOM"};
static const char *speeds[] = {"NORMAL", "FAST", "FASTER"};
static const char *routes[] = {"CREATE WITH CODE", "JOIN WITH CODE", "CREATE OPEN ROOM", "FIND OPEN ROOM"};
static const char *verbs[] = {"CREATE ROOM", "JOIN ROOM", "CREATE ROOM", "FIND MATCH"};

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
    label(417, 24, 1, "STARCRAFT II    /    1V1 SKIRMISH", BLUE);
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
        label(x + 17, 202, 1, races[p->race & 3], BLUE);
        label(x + 182, 202, 1, p->ready ? "READY" : "NOT READY", p->ready ? SEA : GOLD);
    }
    label(35, 258, 2,
          s->starting      ? "STARTING..."
          : !s->room_id    ? "WAITING FOR HOST"
          : s->local_ready ? "WAITING FOR OPPONENT"
                           : ACTION "  READY UP",
          SEA);
    label(35, 333, 1, ACTION "  TOGGLE READY       " BACK "  LEAVE ROOM", DIM);
    int k = frame();
    if (quit || k == LB_BACK)
        return -1;
    return k == LB_OK && s->room_id;
}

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

int sc2_run_lobby(const char *root) {
    char maps[64][64], code[] = "1000", map_text[32];
    int count = maps_at(root, maps), map = 0, route = 0, cursor = 0, digit = -1, result = 0;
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
    const char *error = count ? "" : "NO CONVERTED MELEE MAPS FOUND";
    screen = malloc(LB_W * LB_H * sizeof(*screen));
    if (!screen || hal_lobby_begin() < 0) {
        free(screen);
        return -1;
    }
    quit = 0;
    while (!quit) {
        int host = route % 2 == 0;
        base("PLAY WITH A FRIEND");
        snprintf(map_text, sizeof(map_text), "%.27s", count ? maps[map] + 6 : "NO MAPS");
        char *ext = strstr(map_text, ".SC2Map");
        if (ext)
            *ext = 0;
        row(0, cursor == 0, "MATCH", routes[route], 1);
        row(1, cursor == 1, "MAP", map_text, count > 0);
        row(2, cursor == 2, "YOUR RACE", races[pick.race], 1);
        row(3, cursor == 3, "SPEED", host ? speeds[pick.speed] : "SET BY HOST", host);
        row(4, cursor == 4, "ROOM CODE",
            route == 1   ? code
            : route == 0 ? "ASSIGNED ON CREATE"
                         : "OPEN",
            route == 1);
        if (digit >= 0)
            box(211 + 12 * digit, 250, 10, 2, GOLD);
        row(5, cursor == 5, "1V1", verbs[route], count > 0);
        if (*error)
            label(35, 299, 1, error, GOLD);
        else if (digit >= 0)
            label(35, 299, 1, "UP/DOWN CHANGE DIGIT     LEFT/RIGHT MOVE     " ACTION " DONE", SEA);
        else
            label(35, 299, 1, "BOTH PLAYERS MUST SELECT THE SAME MAP", DIM);
        label(35, 333, 1, "UP/DOWN SELECT    LEFT/RIGHT CHANGE    " ACTION " CONFIRM    " BACK " MAIN MENU",
              DIM);
        int k = frame();
        struct timespec delay = {0, 20000000};
        nanosleep(&delay, NULL);
        if (!k || quit)
            continue;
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
            while ((cursor == 3 && !host) || (cursor == 4 && route != 1));
            continue;
        }
        int dir = k == LB_LEFT ? -1 : 1;
        switch (cursor) {
        case 0:
            route = (route + 4 + dir) % 4;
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
            strcpy(pick.map, maps[map]);
            pick.host = host;
            pick.invite = route < 2;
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
    hal_lobby_end();
    free(screen);
    return quit ? -1 : result;
}
