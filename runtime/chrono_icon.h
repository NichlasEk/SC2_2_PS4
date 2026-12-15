#ifndef SC2_CHRONO_ICON_H
#define SC2_CHRONO_ICON_H

#include <stdio.h>
#include <stdlib.h>
#include "../tools/sc2_mpq_alias.h"

/* WoL 15405 ButtonData calls the Chrono Boost icon "overpower".
 * Give Storm a second name for the existing block, only in memory.
 * Called under g_files_mtx (also protects the MPQ crypto initializer). */
typedef struct {
    uint32_t offset;
    mpq_hent table[8192];
} ChronoIndex;

static ChronoIndex *chrono_index(FILE *fp)
{
    static const char src[] = "Assets\\Textures\\btn-ability-protoss-chronoboost.dds";
    static const char dst[] = "Assets\\Textures\\btn-ability-protoss-overpower.dds";
    uint32_t header[11];
    ChronoIndex *idx = NULL;
    /* Only the verified little-endian enUS Core archive layout. */
    if (fread(header, sizeof header, 1, fp) != 1 ||
        memcmp(header, "MPQ\x1a", 4) || header[1] != sizeof header ||
        header[2] != 29654111 || header[3] != 0x30001 || header[10] ||
        header[6] != 8192 || header[4] > header[2] - sizeof idx->table ||
        header[5] != header[4] + sizeof idx->table) {
        rewind(fp);
        return NULL;
    }
    idx = malloc(sizeof *idx);
    if (!idx || fseek(fp, header[4], SEEK_SET) ||
        fread(idx->table, sizeof idx->table, 1, fp) != 1) {
        rewind(fp);
        free(idx);
        return NULL;
    }
    rewind(fp);
    idx->offset = header[4];
    mpq_hent *t = idx->table;
    uint32_t n = header[6], key = mpq_hache("(hash table)", 3);
    mpq_dechiffrer((uint32_t *)t, n * 4, key);
    int i = mpq_h_trouve(t, n, src, sizeof src - 1, MPQ_H_LIBRE);
    if (i < 0 || t[i].bloc >= header[7] ||
        mpq_h_trouve(t, n, dst, sizeof dst - 1, MPQ_H_LIBRE) >= 0) {
        free(idx);
        return NULL;
    }
    uint32_t j = mpq_hache(dst, 0) & (n - 1);
    /* Keep a never-used slot to terminate unsuccessful lookups. */
    uint32_t empty = 0;
    for (uint32_t k = 0; k < n; ++k) empty += t[k].bloc == MPQ_H_LIBRE;
    if (empty < 2) { free(idx); return NULL; }
    while (t[j].bloc != MPQ_H_LIBRE) j = (j + 1) & (n - 1);
    t[j] = t[i];
    t[j].a = mpq_hache(dst, 1);
    t[j].b = mpq_hache(dst, 2);
    mpq_chiffrer((uint32_t *)t, n * 4, key);
    return idx;
}

/* Reads can straddle either edge of the encrypted hash table. */
static void chrono_read(const ChronoIndex *idx, uint64_t off, uint8_t *buf, size_t len)
{
    uint64_t start = idx->offset, end = start + sizeof idx->table;
    if (off >= end || off + len <= start) return;
    uint64_t lo = off > start ? off : start;
    uint64_t hi = off + len < end ? off + len : end;
    memcpy(buf + (lo - off), (const uint8_t *)idx->table + (lo - start), hi - lo);
}
#endif
