#pragma once
#include <stddef.h>
#include <stdint.h>

/* Match only fresh writes to the guest error report. WriteFile may split a line. */
static inline int actor_failure_feed(unsigned *matched, const uint8_t *src, size_t n) {
    static const char message[] = "Actor global config";
    for (size_t i = 0; i < n; ++i) {
        *matched = src[i] == message[*matched] ? *matched + 1 : (src[i] == message[0]);
        if (*matched == sizeof message - 1) {
            *matched = 0;
            return 1;
        }
    }
    return 0;
}
