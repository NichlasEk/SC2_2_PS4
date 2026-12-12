#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <strings.h>
#include "StormLib.h"
#include "sc2_mpq_alias.h"

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void patch_one(const char *path) {
    FILE *f = fopen(path, "r+b");
    if (!f) { fprintf(stderr, "[skip] cannot open %s\n", path); return; }
    uint8_t hd[0x2C] = {0};
    if (fread(hd, 1, sizeof hd, f) != sizeof hd || memcmp(hd, "MPQ\x1A", 4) != 0) {
        fclose(f); return;
    }
    uint32_t fmt = (uint32_t)hd[12] | ((uint32_t)hd[13] << 8);
    uint32_t taille = le32(hd + 0x18);
    uint64_t pos = le32(hd + 0x10) + (fmt == 1 ? ((uint64_t)(hd[0x28] | ((uint32_t)hd[0x29] << 8)) << 32) : 0ULL);
    if (fmt > 1 || !taille || (taille & (taille - 1)) || taille > (1u << 20)) {
        fclose(f); return;
    }

    HANDLE h = NULL;
    char *lst = NULL;
    size_t nl = 0;
    if (SFileOpenArchive(path, 0, MPQ_OPEN_READ_ONLY | MPQ_OPEN_NO_LISTFILE | MPQ_OPEN_NO_ATTRIBUTES, &h)) {
        HANDLE lf = NULL;
        if (SFileOpenFileEx(h, "(listfile)", SFILE_OPEN_FROM_MPQ, &lf)) {
            DWORD t = SFileGetFileSize(lf, NULL), lu = 0, tot = 0;
            if (t != SFILE_INVALID_SIZE && t > 0) {
                lst = (char *)malloc((size_t)t + 1);
                while (lst && tot < t) {
                    lu = 0;
                    bool ok = SFileReadFile(lf, lst + tot, t - tot, &lu, NULL);
                    tot += lu;
                    if (!ok || !lu) break;
                }
                if (lst) { lst[tot] = 0; nl = tot; }
            }
            SFileCloseFile(lf);
        }
        SFileCloseArchive(h);
    }
    if (!lst || nl == 0) { free(lst); fclose(f); return; }

    mpq_hent *tab = (mpq_hent *)malloc((size_t)taille * sizeof *tab);
    if (!tab || fseeko(f, (off_t)pos, SEEK_SET) != 0 || fread(tab, sizeof *tab, taille, f) != taille) {
        fprintf(stderr, "[err] hash table read failed: %s\n", path);
        free(tab); free(lst); fclose(f); return;
    }

    uint32_t cle = mpq_hache("(hash table)", 3);
    mpq_dechiffrer((uint32_t *)tab, (size_t)taille * 4, cle);
    mpq_alias_bilan bl;
    int added = mpq_alias_wav(tab, taille, lst, nl, &bl);
    free(lst);

    printf("[MPQ] %s: +%d .wav aliases (for %d .wav_, already=%d, missing=%d, full=%d, table=%u)\n",
           path, added, bl.noms, bl.deja, bl.absents, bl.plein, taille);

    if (added > 0) {
        mpq_chiffrer((uint32_t *)tab, (size_t)taille * 4, cle);
        if (fseeko(f, (off_t)pos, SEEK_SET) != 0 || fwrite(tab, sizeof *tab, taille, f) != taille) {
            fprintf(stderr, "[err] hash table write failed: %s\n", path);
        } else {
            fflush(f);
        }
    }
    free(tab);
    fclose(f);
}

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
extern "C" EMSCRIPTEN_KEEPALIVE void patch_output() {
    patch_one("/tmp/out");
}
#else
int main(int argc, char **argv) {
    for (int i = 1; i < argc; ++i) patch_one(argv[i]);
    return 0;
}
#endif
