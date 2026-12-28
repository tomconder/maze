#pragma once

#include "gpu/shader.hpp"

#include <glm/glm.hpp>

namespace sponge::gpu {

// Contrast-adaptive sharpening for the pass that writes the back buffer. The
// shaders read neighbours one output pixel apart, so they need the output
// size. A strength of 0 leaves the image as it is.
struct Sharpen {
    float     strength = 0.F;
    glm::vec2 rcpOutput{ 0.F };

    void bind(Shader& shader) const {
        shader.setFloat("sharpness", strength);
        shader.setFloat2("rcpOutput", rcpOutput);
    }
};

}  // namespace sponge::gpu
