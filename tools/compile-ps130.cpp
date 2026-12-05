// Host-side compiler for the Mar Sara PS 130 hardware experiment.
#include "psbc_compile.h"
#include <cstdio>
#include <vector>

int main() {
    std::vector<uint32_t> words(18412 / sizeof(uint32_t));
    if (std::fread(words.data(), sizeof(uint32_t), words.size(), stdin) != words.size() ||
        std::fgetc(stdin) != EOF || std::ferror(stdin)) return 1;

    PsbcCompileOptions options{};
    options.target = PSBC_TARGET_PS4_BASE;
    options.stage = PSBC_STAGE_FRAGMENT;
    options.entrypoint = "main";
    options.optimise = true;
    options.validate_resource_layout = true;
    options.uniform_binding_mask = 0x8002;
    options.texture_binding_mask = 0x7ffc;

    PsbcShaderOutput binary{};
    PsbcResult result = psbc_compile_shader(words.data(), 18412, &options, &binary);
    if (result != PSBC_RESULT_OK) {
        std::fprintf(stderr, "PS 130 compilation failed: %s\n", psbc_result_string(result));
        return 1;
    }
    bool ok = binary.size && std::fwrite(binary.data, 1, binary.size, stdout) == binary.size;
    psbc_free_output(&binary);
    return ok && std::fflush(stdout) == 0 ? 0 : 1;
}
