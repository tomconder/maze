#pragma once

#include <glm/glm.hpp>

namespace sponge::render {

// Sets the projection on the Quad, BitmapFont and Sprite shaders. Call it once
// before a layer draws its 2D content.
void setProjection2D(const glm::mat4& projection);

}  // namespace sponge::render
