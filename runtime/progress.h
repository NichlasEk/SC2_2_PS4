#pragma once
#include <stdint.h>

typedef struct {
    uint32_t completed, available;
    int last;
} CampaignProgress;

CampaignProgress campaign_load(const char *root);
int campaign_continue(CampaignProgress progress, const int *missions, int count);
int campaign_bookmark(const char *root, int mission);
