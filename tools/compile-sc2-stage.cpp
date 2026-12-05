// Compile one framed SPIR-V input per process, with the layout used by Vulkan-PS4.
#include "psbc_compile.h"
#include <cstdio>
#include <vector>

int main() {
    uint32_t header[4]; // word count, PSBC stage, uniform and texture binding masks
    if (std::fread(header, sizeof(uint32_t), 4, stdin) != 4 ||
        header[0] < 5 || header[0] > 1024 * 1024 ||
        (header[1] != PSBC_STAGE_VERTEX && header[1] != PSBC_STAGE_FRAGMENT)) return 1;
    std::vector<uint32_t> words(header[0]);
    if (std::fread(words.data(), sizeof(uint32_t), words.size(), stdin) != words.size() ||
        std::fgetc(stdin) != EOF || std::ferror(stdin)) return 1;
    PsbcCompileOptions options{};
    options.target = PSBC_TARGET_PS4_BASE;
    options.stage = static_cast<PsbcStage>(header[1]);
    options.entrypoint = "main";
    options.optimise = true;
    options.validate_resource_layout = true;
    options.uniform_binding_mask = header[2];
    options.texture_binding_mask = header[3];
    PsbcShaderOutput binary{};
    PsbcResult result = psbc_compile_shader(words.data(), words.size()*4, &options, &binary);
    if (result != PSBC_RESULT_OK) {
        std::fprintf(stderr, "%s\n", psbc_result_string(result));
        return 1;
    }
    bool ok = binary.size && std::fwrite(binary.data, 1, binary.size, stdout) == binary.size;
    psbc_free_output(&binary);
    return ok && std::fflush(stdout) == 0 ? 0 : 1;
}
