#include "scene/format/shaderpack.hpp"

#include <fmt/format.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace sponge::scene::shaderpack {

Sources read(const std::span<const uint8_t> bytes, const std::string& path,
             std::string& error) {
    const std::string_view rest{ reinterpret_cast<const char*>(bytes.data()),
                                 bytes.size() };
    Sources                sources;
    size_t                 pos = 0;
    while (pos < rest.size()) {
        const size_t nameEnd   = rest.find('\0', pos);
        const size_t sourceEnd = nameEnd == std::string_view::npos ?
                                     nameEnd :
                                     rest.find('\0', nameEnd + 1);
        if (sourceEnd == std::string_view::npos) {
            error = fmt::format("Shader pack is truncated: {}", path);
            return {};
        }
        sources.emplace(
            std::string{ rest.substr(pos, nameEnd - pos) },
            std::string{ rest.substr(nameEnd + 1, sourceEnd - nameEnd - 1) });
        pos = sourceEnd + 1;
    }
    return sources;
}

}  // namespace sponge::scene::shaderpack
