#include "frontend.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __PS4__
#include <orbis/SystemService.h>
#include "ps4_diagnostics.h"
#define NEXT "/data/sc2/frontend-next.txt"
#endif

static const char *game_root;
void frontend_set_root(const char *root) { game_root = root; }

int frontend_resume(sc2_es_selection_t *pick) {
    char text[160];
#ifdef __PS4__
    FILE *f = fopen(NEXT, "r");
    if (!f) return 0;
    int ok = fgets(text, sizeof(text), f) != NULL;
    fclose(f);
    if (unlink(NEXT) || !ok) return 0;
#else
    const char *env = getenv("SC2_FRONTEND_NEXT");
    if (!env) return 0;
    snprintf(text, sizeof(text), "%s", env);
    unsetenv("SC2_FRONTEND_NEXT");
#endif
    memset(pick, 0, sizeof(*pick));
    unsigned key, host, race, speed, coop;
    char map[64];
    if (sscanf(text, "again %x %u %u %u %u %63[^\r\n]", &key, &host, &race, &speed, &coop, map) == 6 &&
        key && host <= 1 && race <= 3 && speed <= 2 && coop <= 1 &&
        !strncmp(map, coop ? "Campaign/" : "Melee/", coop ? 9 : 6) &&
        !strstr(map,"..") && !strchr(map,'\\') && !strchr(strchr(map,'/')+1,'/') &&
        strlen(map)>7 && !strcmp(map+strlen(map)-7,".SC2Map")) {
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

int frontend_restart(int rematch) {
    if (!game_root) return -1;
    char text[160] = "menu";
    if (rematch) {
        sc2_es_selection_t next;
        if (!sc2_es_rematch(&next)) return -2;
        snprintf(text, sizeof(text), "again %08x %u %u %u %u %s", next.rematch, next.host,
                 next.race, next.speed, next.coop, next.map);
    }
#ifdef __PS4__
    FILE *f = fopen(NEXT ".tmp", "w");
    if (!f) return -1;
    int failed = fputs(text, f) < 0;
    if (fclose(f) || failed || rename(NEXT ".tmp", NEXT)) {
        unlink(NEXT ".tmp");
        return -1;
    }
    int rc = sceSystemServiceLoadExec("/app0/eboot.bin", NULL);
    if (rc < 0) {
        unlink(NEXT);
        char error[96];
        snprintf(error, sizeof(error), "[frontend] LoadExec failed 0x%x", (unsigned)rc);
        ps4_fault(error);
        return -1;
    }
    return 0;
#else
    if (setenv("SC2_FRONTEND_NEXT", text, 1)) return -1;
    execl("/proc/self/exe", "sc2_recomp", "--menu", game_root, (char *)NULL);
    unsetenv("SC2_FRONTEND_NEXT");
    return -1;
#endif
}
