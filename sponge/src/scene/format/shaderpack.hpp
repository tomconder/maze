#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>

// Baked shader pack (shaders.spnga). Every compiled GLSL stage in one file,
// keyed by name. Written by tools/yeschef, read by Shader.
//
// The file is the shaders sorted by name, each as its name, a NUL byte, its
// GLSL source and a NUL byte. It has no header or version. The writer is
// tools/yeschef/format/src/shaderpack.rs.
namespace sponge::scene::shaderpack {

using Sources = std::unordered_map<std::string, std::string>;

// `name` is for messages. On failure, returns an empty map and sets error.
// error is left alone on success, so pass an empty string.
Sources read(std::span<const uint8_t> bytes, const std::string& name,
             std::string& error);

}  // namespace sponge::scene::shaderpack
