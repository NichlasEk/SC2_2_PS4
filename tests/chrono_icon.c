/* cc -I. tests/chrono_icon.c -o /tmp/test-chrono && /tmp/test-chrono */
#include "runtime/chrono_icon.h"
#include <assert.h>

int main(void)
{
    FILE *f = tmpfile();
    assert(f);
    assert(!chrono_index(f) && ftell(f) == 0);
    uint32_t header[11] = {0x1a51504d, 44, 29654111, 0x30001,
                           29503407, 29503407 + 131072, 8192, 1227};
    const char *src = "Assets\\Textures\\btn-ability-protoss-chronoboost.dds";
    const char *dst = "Assets\\Textures\\btn-ability-protoss-overpower.dds";
    mpq_hent table[8192];
    memset(table, 0xff, sizeof table);
    uint32_t i = mpq_hache(src, 0) & 8191, key = mpq_hache("(hash table)", 3);
    table[i] = (mpq_hent){mpq_hache(src, 1), mpq_hache(src, 2), 0, 42};
    mpq_chiffrer((uint32_t *)table, sizeof table / 4, key);
    assert(fwrite(header, sizeof header, 1, f) == 1);
    assert(!fseek(f, header[4], SEEK_SET));
    assert(fwrite(table, sizeof table, 1, f) == 1);
    rewind(f);
    ChronoIndex *idx = chrono_index(f);
    assert(idx && ftell(f) == 0);
    uint8_t bytes[sizeof table + 2] = {0};
    for (size_t p = 0; p < sizeof bytes; p += 17) {
        size_t left = sizeof bytes - p;
        chrono_read(idx, idx->offset - 1 + p, bytes + p, left < 17 ? left : 17);
    }
    assert(!bytes[0] && !bytes[sizeof bytes - 1]);
    assert(!memcmp(bytes + 1, idx->table, sizeof table));
    memcpy(table, bytes + 1, sizeof table);
    mpq_dechiffrer((uint32_t *)table, sizeof table / 4, key);
    int j = mpq_h_trouve(table, 8192, dst, strlen(dst), MPQ_H_LIBRE);
    assert(j >= 0 && table[j].bloc == 42 && table[i].bloc == 42);
    assert(!fseek(f, header[4], SEEK_SET));
    assert(fwrite(idx->table, sizeof table, 1, f) == 1);
    rewind(f);
    assert(!chrono_index(f));
    free(idx);
    fclose(f);
}
