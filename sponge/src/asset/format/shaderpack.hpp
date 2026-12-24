#pragma once

#include "asset/format/assetlayout.generated.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// Baked shader pack (shaders.spnga). Every compiled stage in one file, keyed
// by name, as GLSL for OpenGL and SPIR-V for Vulkan. Written by tools/yeschef,
// read by Shader.
//
// All numbers are little endian u32. The file is the magic "SPSH", a version
// and a count, then the stages sorted by name. Each stage is its name, its
// GLSL and its SPIR-V, each as a byte length and the bytes. The writer is
// tools/yeschef/format/src/shaderpack.rs; change both together.
namespace sponge::asset::shaderpack {

constexpr uint32_t version = layout::SHADERPACK_VERSION;

struct Stage {
    std::string           glsl;
    std::vector<uint32_t> spirv;
};

using Sources = std::unordered_map<std::string, Stage>;

// `name` is for messages. On failure, returns an empty map and sets error.
// error is left alone on success, so pass an empty string.
Sources read(std::span<const uint8_t> bytes, const std::string& name,
             std::string& error);

}  // namespace sponge::asset::shaderpack
