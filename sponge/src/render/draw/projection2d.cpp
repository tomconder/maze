#include "render/draw/projection2d.hpp"

#include "render/draw/bitmapfont.hpp"
#include "render/draw/quad.hpp"
#include "render/draw/sprite.hpp"

namespace sponge::render {

void setProjection2D(const glm::mat4& projection) {
    Quad::setProjection(projection);
    BitmapFont::setProjection(projection);
    Sprite::setProjection(projection);
}

}  // namespace sponge::render
