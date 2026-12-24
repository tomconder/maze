// sponge/src/gpu/shaderutils.hpp
#pragma once

#include "asset/assetfiles.hpp"
#include "asset/format/shaderpack.hpp"
#include "logging/log.hpp"

#include <string>
#include <string_view>

namespace sponge::gpu {

// Every baked stage, by its manifest name. The pack loads on first use and
// stays for the life of the process; it is about 250 KB.
inline const asset::shaderpack::Sources& shaderSources() {
    static const auto sources = [] {
        const std::string          packName = "shaders/shaders.spnga";
        std::string                error;
        const auto                 bytes = asset::read(packName, error);
        asset::shaderpack::Sources result;
        if (error.empty()) {
            result = asset::shaderpack::read(bytes, packName, error);
        }
        if (!error.empty()) {
            SPONGE_GL_ERROR("{}", error);
        }
        return result;
    }();
    return sources;
}

// GLSL for one baked stage, by its manifest name.
inline std::string loadGlslSource(const std::string_view name) {
    const auto& sources = shaderSources();
    if (const auto it = sources.find(std::string{ name });
        it != sources.end()) {
        return it->second.glsl;
    }
    SPONGE_GL_ERROR("Shader pack has no stage named {}", name);
    return {};
}

}  // namespace sponge::gpu
