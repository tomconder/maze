#pragma once

#include <cstddef>
#include <string_view>

namespace sponge::platform::opengl::renderer {

// Transparent hash so string-keyed maps can be searched with a string_view
// without allocating a std::string. Pair it with std::equal_to<>.
struct TransparentStringHash {
    using is_transparent = void;

    [[nodiscard]] size_t operator()(const std::string_view str) const noexcept {
        return std::hash<std::string_view>{}(str);
    }
};

}  // namespace sponge::platform::opengl::renderer
