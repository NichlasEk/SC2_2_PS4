#include "frontend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __PS4__
#include "ps4_diagnostics.h"
#include <orbis/SystemService.h>
#define NEXT "/data/sc2/frontend-next.txt"
#endif

int frontend_online;
int frontend_load_failed;
static const char *game_root;
void frontend_set_root(const char *root) { game_root = root; }

int frontend_resume(sc2_es_selection_t *pick) {
    char text[160];
#ifndef __PS4__
    frontend_online = getenv("EUTHERSPHERE_LOCAL_BRIDGE") != NULL;
#endif
#ifdef __PS4__
    FILE *f = fopen(NEXT, "r");
    if (!f)
        return 0;
    int ok = fgets(text, sizeof(text), f) != NULL;
    fclose(f);
    if (unlink(NEXT) || !ok)
        return 0;
#else
    const char *env = getenv("SC2_FRONTEND_NEXT");
    if (!env)
        return 0;
    snprintf(text, sizeof(text), "%s", env);
    unsetenv("SC2_FRONTEND_NEXT");
#endif
    memset(pick, 0, sizeof(*pick));
    unsigned key, host, race, speed, coop;
    char map[64];
    const char *record = text;
    frontend_online = !strncmp(text, "online ", 7);
    if (frontend_online) record += 7;
    pick->online = frontend_online;
    frontend_load_failed = !strcmp(record, "load_failed");
    if (!strcmp(record, "league") || sscanf(record, "concede %llu", &pick->league_id) == 1)
        strcpy(pick->ranked_name, "-");
    if (sscanf(record, "again %x %u %u %u %u %63[^\r\n]", &key, &host, &race, &speed, &coop, map) == 6 && key &&
        host <= 1 && race <= 3 && speed <= 2 && coop <= 1 &&
        !strncmp(map, coop ? "Campaign/" : "Melee/", coop ? 9 : 6) && !strstr(map, "..") &&
        !strchr(map, '\\') && !strchr(strchr(map, '/') + 1, '/') && strlen(map) > 7 &&
        !strcmp(map + strlen(map) - 7, ".SC2Map")) {
        pick->rematch = key;
        pick->invite = 1;
        pick->host = host;
        pick->race = race;
        pick->speed = speed;
        pick->coop = coop;
        strcpy(pick->map, map);
    }
    return 1;
}

#ifdef __PS4__
static int reload_frontend(const char *text, int close_replay) {
    FILE *f = fopen(NEXT ".tmp", "w");
    if (!f)
        return -1;
    int failed = fputs(text, f) < 0;
    if (fclose(f) || failed || rename(NEXT ".tmp", NEXT)) {
        unlink(NEXT ".tmp");
        return -1;
    }
    if (close_replay) sc2_es_close_replay();
    int rc = sceSystemServiceLoadExec("/app0/eboot.bin", NULL);
    if (rc < 0) {
        unlink(NEXT);
        char error[96];
        snprintf(error, sizeof(error), "[frontend] LoadExec failed 0x%x", (unsigned)rc);
        ps4_fault(error);
        return -1;
    }
    return 0;
}

/* The watchdog must not close streams owned by a stalled guest thread. */
int frontend_recover_load(void) {
    return reload_frontend(frontend_online ? "online load_failed" : "load_failed", 0);
}
#endif

int frontend_restart(int rematch) {
    if (!game_root)
        return -1;
    char text[160];
    const char *prefix = frontend_online ? "online " : "";
    snprintf(text, sizeof(text), "%s%s", prefix, sc2_es_ranked() ? "league" : "menu");
    if (rematch == 2) {
        unsigned long long id = sc2_es_concession_id();
        if (!id) return -2;
        snprintf(text, sizeof(text), "%sconcede %llu", prefix, id);
        rematch = 0;
    } else if (rematch && sc2_es_ranked()) return -2;
    if (rematch) {
        sc2_es_selection_t next;
        if (!sc2_es_rematch(&next))
            return -2;
        snprintf(text, sizeof(text), "%sagain %08x %u %u %u %u %s", prefix, next.rematch, next.host, next.race,
                 next.speed, next.coop, next.map);
    }
#ifdef __PS4__
    return reload_frontend(text, 1);
#else
    if (setenv("SC2_FRONTEND_NEXT", text, 1))
        return -1;
    sc2_es_close_replay();
    execl("/proc/self/exe", "sc2_recomp", "--menu", game_root, (char *)NULL);
    unsetenv("SC2_FRONTEND_NEXT");
    return -1;
#endif
}

static char originals[2][1200], copies[2][1200];
static int ai_ready;

const char *frontend_script_path(const char *path) {
    if (ai_ready)
        for (int i = 0; i < 2; i++)
            if (!strcasecmp(path, originals[i]))
                return copies[i];
    return path;
}

/* The converted maps pin the races in MapInfo, overriding the lobby. Modify
 * only the two known player records emitted by convert_melee_wol.py. */
static int ai_players(char *data, size_t n, int player, int opponent) {
    static const char *races[] = {"Terr", "Prot", "Zerg"};
    for (size_t i = 9; i + 32 <= n; i++) {
        if (data[i - 9] != 1 || data[i + 18] != 2 || memcmp(data + i, "Terr", 5) ||
            memcmp(data + i + 27, "Prot", 5))
            continue;
        memcpy(data + i, races[player], 4);
        memcpy(data + i + 27, races[opponent], 4);
        return 1;
    }
    return 0;
}

/* Keep both file lengths unchanged for the guest's file metadata queries. */
static int ai_triggers(char *data, int difficulty) {
    char *ai = strstr(data, "MeleeInitAI();");
    if (!ai)
        return 0;
    char *options = strstr(data, "// MeleeInitOptions();");
    if (options)
        memset(options, ' ', 2);
    char *disabled = strstr(data, "// MeleeInitAI();");
    if (disabled)
        memset(disabled, ' ', 2);
    char line[48];
    snprintf(line, sizeof(line), "PlayerSetDifficulty(2, %d);", difficulty);
    /* Move a banner's padding to the trigger body without changing file size. */
    char *banner = strstr(data, "//==============================");
    if (!banner || banner >= ai)
        return 0;
    size_t len = strlen(line);
    char *end = strchr(banner, '\n');
    if (!end || end > ai || (size_t)(end - banner) < len + 2)
        return 0;
    memmove(banner + 2, banner + 2 + len, ai - banner - 2 - len);
    memcpy(ai - len, line, len);
    return 1;
}

static int ai_map(const char *map, int player, int opponent, int difficulty, int write_files) {
    char dir[1100], data[32768];
    ai_ready = 0;
    if (strlen(game_root) >= 1024 || strlen(map) >= 64 || (unsigned)player >= 3 || (unsigned)opponent >= 3 ||
        (unsigned)difficulty >= 5)
        return 0;
    snprintf(dir, sizeof(dir), "%s/Temp", game_root);
    if (write_files)
        mkdir(dir, 0755);
    long id = 0;
#ifndef __PS4__
    id = (long)getpid();
#endif
    for (int i = 0; i < 2; ++i) {
        const char *name = i ? "MapScript.galaxy" : "MapInfo";
        snprintf(originals[i], sizeof(originals[i]), "%s/Maps/%s/%s", game_root, map, name);
        snprintf(copies[i], sizeof(copies[i]), "%s/skirmish-%ld-%s", dir, id, name);
        FILE *f = fopen(originals[i], "rb");
        if (!f)
            return 0;
        size_t n = fread(data, 1, sizeof(data), f);
        int ok = feof(f) && !ferror(f);
        fclose(f);
        if (!ok || n >= sizeof(data))
            return 0;
        data[n] = 0;
        if (!(i ? ai_triggers(data, difficulty) : ai_players(data, n, player, opponent)))
            return 0;
        if (!write_files)
            continue;
        f = fopen(copies[i], "wb");
        if (!f)
            return 0;
        ok = fwrite(data, 1, n, f) == n;
        if (fclose(f) || !ok)
            return 0;
    }
    ai_ready = write_files;
    return 1;
}

int frontend_ai_map(const char *map) { return ai_map(map, 0, 1, 2, 0); }

int frontend_prepare_ai(const char *map, int player, int opponent, int difficulty) {
    return ai_map(map, player, opponent, difficulty, 1);
}
