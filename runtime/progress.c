#include "progress.h"
#include "campaign.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

/* CampaignLib map IDs, indexed by campaign.h's display order. */
static const unsigned bank_id[] = {0, 1, 2, 3, 4, 17, 5, 8, 12, 9, 13, 18, 6, 7, 10,
                                   11, 14, 15, 16, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29};
_Static_assert(sizeof(bank_id)/sizeof(*bank_id) == SC2_BUILTIN_MAP_COUNT, "Missing campaign ID");

#define LAST "/Users/sc2-last-mission.txt"
CampaignProgress campaign_load(const char *root) {
    CampaignProgress p = {0};
    char path[1200], line[512];
    snprintf(path, sizeof(path), "%s" LAST, root);
    FILE *file = fopen(path, "r");
    if (file) {
        if (fgets(line, sizeof(line), file)) {
            line[strcspn(line, "\r\n")] = 0;
            for (int i = 1; i < SC2_BUILTIN_MAP_COUNT; ++i)
                if (!strcmp(line, g_sc2_builtin_maps[i].arg)) p.last = i;
        }
        fclose(file);
    }
    snprintf(path, sizeof(path), "%s/Users/Player/Documents/StarCraft II/Banks/TCampaign.SC2Bank", root);
    file = fopen(path, "r");
    if (!file) return p;
    /* The native bank writer emits one tag per line. Ignore unrelated sections
       and never treat a launch or a leave as a victory. */
    uint32_t *section = NULL;
    unsigned key = 0;
    while (fgets(line, sizeof(line), file)) {
        if (strstr(line, "<Section ") || strstr(line, "</Section>")) {
            section = NULL;
            key = 0;
            if (strstr(line, "<Section name=\"MissionCompletedAge\">")) section = &p.completed;
            if (strstr(line, "<Section name=\"MissionAvailableAge\">")) section = &p.available;
        } else if (section && strstr(line, "<Key ")) {
            key = 0;
            sscanf(line, " <Key name=\"%u", &key);
        } else if (section && key) {
            unsigned age;
            if (sscanf(line, " <Value int=\"%u", &age) == 1 && age > 0 && age < 0x80000000u)
                for (int i = 1; i < SC2_BUILTIN_MAP_COUNT; ++i)
                    if (bank_id[i] == key) *section |= 1u << i;
            key = 0;
        }
    }
    fclose(file);
    return p;
}

int campaign_continue(CampaignProgress p, const int *missions, int count) {
    int next = 0;
    for (int i = 0; i < count; ++i) {
        int m = missions[i];
        if (p.completed & (1u << m)) continue;
        if (m == p.last) return m;
        if (!next && (p.available & (1u << m))) next = m;
    }
    return next;
}

int campaign_bookmark(const char *root, int mission) {
    if (mission < 1 || mission >= SC2_BUILTIN_MAP_COUNT || strlen(root) > 1024) return 0;
    char path[1200], tmp[1200];
    snprintf(path, sizeof(path), "%s/Users", root);
    mkdir(path, 0755);
    snprintf(path, sizeof(path), "%s" LAST, root);
    snprintf(tmp, sizeof(tmp), "%s" LAST ".tmp", root);
    FILE *f = fopen(tmp, "w");
    if (!f) return 0;
    int ok = fputs(g_sc2_builtin_maps[mission].arg, f) >= 0;
    if (fclose(f) || !ok || rename(tmp, path)) {
        remove(tmp);
        return 0;
    }
    return 1;
}
