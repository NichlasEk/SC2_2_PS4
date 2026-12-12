// One compiler per Python worker. The result remains valid until the next call.
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <vector>

extern "C" const unsigned int *compile_shader(const char *source, int fragment, size_t *bytes) {
    static const bool ready = glslang::InitializeProcess();
    static std::vector<unsigned int> words;
    if (!ready) return nullptr;
    try {
        const auto stage = fragment ? EShLangFragment : EShLangVertex;
        glslang::TShader shader(stage);
        shader.setStrings(&source, 1);
        shader.setEnvInput(glslang::EShSourceGlsl, stage, glslang::EShClientVulkan, 100);
        shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
        shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
        const auto rules = EShMessages(EShMsgSpvRules | EShMsgVulkanRules);
        glslang::TProgram program;
        if (!shader.parse(GetDefaultResources(), 100, false, rules)) return nullptr;
        program.addShader(&shader);
        if (!program.link(rules)) return nullptr;
        words.clear();
        glslang::GlslangToSpv(*program.getIntermediate(stage), words);
        *bytes = words.size() * sizeof(words[0]);
        return words.data();
    } catch (...) {
        return nullptr;
    }
}
