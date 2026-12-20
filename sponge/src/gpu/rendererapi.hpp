#pragma once

#include <glm/glm.hpp>

namespace sponge::gpu {

// The GL state `Application` sets up and clears each frame. The calls that
// layers make between passes are free functions in gpu/commands.hpp.
class RendererAPI final {
public:
    void init() const;

    void setClearColor(const glm::vec4& color) const;
    // Always clears depth. The colour buffer only when clearColour is set.
    void clear(bool clearColour = true) const;
};

}  // namespace sponge::gpu
