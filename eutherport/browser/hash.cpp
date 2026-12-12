// Plain LAN HTTP does not provide SubtleCrypto. Hash in the same WASM module.
#include <emscripten.h>
#include <tomcrypt.h>
#include <cstdio>

static const char *hash_file(const char *path, bool report) {
    FILE *f = fopen(path, "rb");
    if (!f) return nullptr;
    static char hex[65];
    hash_state state;
    static unsigned char buffer[1024 * 1024];
    unsigned char digest[32];
    unsigned chunks = 0;
    sha256_init(&state);
    while (auto n = fread(buffer, 1, sizeof(buffer), f)) {
        sha256_process(&state, buffer, n);
        if (report && ++chunks % 128 == 0)
            EM_ASM({ postMessage({type:"hash", mib:$0}); }, chunks);
    }
    bool ok = !ferror(f);
    fclose(f);
    if (!ok) return nullptr;
    sha256_done(&state, digest);
    for (unsigned i = 0; i < sizeof(digest); ++i)
        snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    return hex;
}

extern "C" EMSCRIPTEN_KEEPALIVE const char *output_sha256() {
    return hash_file("/tmp/out", false);
}

extern "C" EMSCRIPTEN_KEEPALIVE const char *disc_sha256() {
    return hash_file("/dvd/disc.mpqe", true);
}
