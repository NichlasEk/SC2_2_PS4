// Plain LAN HTTP does not provide SubtleCrypto. Hash in the same WASM module.
#include <emscripten.h>
#include <tomcrypt.h>
#include <cstdio>

extern "C" EMSCRIPTEN_KEEPALIVE const char *output_sha256() {
    FILE *f = fopen("/tmp/out", "rb");
    if (!f) return nullptr;
    static char hex[65];
    hash_state state;
    unsigned char buffer[16384], digest[32];
    sha256_init(&state);
    while (auto n = fread(buffer, 1, sizeof(buffer), f))
        sha256_process(&state, buffer, n);
    bool ok = !ferror(f);
    fclose(f);
    if (!ok) return nullptr;
    sha256_done(&state, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i)
        snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    return hex;
}
