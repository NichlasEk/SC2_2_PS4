#include "../runtime/load_failure.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    const char *report = "e_errorIdDamaged\r\nActor global config\r\n";
    for (size_t split = 0; split <= strlen(report); ++split) {
        unsigned matched = 0;
        int hits = actor_failure_feed(&matched, (const uint8_t *)report, split);
        hits += actor_failure_feed(&matched, (const uint8_t *)report + split, strlen(report) - split);
        assert(hits == 1);
    }
    unsigned matched = 0;
    const char *other = "Actor data\nActor global settings\n";
    assert(!actor_failure_feed(&matched, (const uint8_t *)other, strlen(other)));
    if (argc == 2) {
        FILE *f = fopen(argv[1], "rb");
        assert(f);
        int hits = 0, c;
        while ((c = fgetc(f)) != EOF) {
            uint8_t byte = (uint8_t)c;
            hits += actor_failure_feed(&matched, &byte, 1);
        }
        fclose(f);
        assert(hits > 0);
        printf("%d actor failures in guest log\n", hits);
    }
}
