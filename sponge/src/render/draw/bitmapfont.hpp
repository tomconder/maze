#pragma once

#include "asset/format/font.hpp"
#include "platform/opengl/renderer/indexbuffer.hpp"
#include "platform/opengl/renderer/shader.hpp"
#include "platform/opengl/renderer/texture.hpp"
#include "platform/opengl/renderer/vertexarray.hpp"
#include "platform/opengl/renderer/vertexbuffer.hpp"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sponge::render {

struct FontCreateInfo {
    std::string name;
    // An asset name, relative to the asset root.
    std::string path;
};

class BitmapFont {
public:
    explicit BitmapFont(const FontCreateInfo& createInfo);

    // tabularFigures: fixed-width digits, see font::shape().
    uint32_t getLength(std::string_view text, uint32_t size,
                       bool tabularFigures = false);
    uint32_t getHeight(uint32_t size) const;
    void     beginPass(uint32_t size);
    void     render(std::string_view text, const glm::vec2& position,
                    const glm::vec3& color, bool tabularFigures = false);
    void     endPass();

    std::shared_ptr<platform::opengl::renderer::Shader> getShader() const {
        return shader;
    }

private:
    static constexpr std::string_view shaderName = "text";

    uint32_t passTargetSize = 0;

    // Reused by getLength and render so drawing text does not allocate. Not
    // thread-safe: every layer that draws text does so on the render thread.
    std::vector<sponge::asset::font::ShapedGlyph> shaped;

    sponge::asset::font::Font                                 font;
    std::unique_ptr<platform::opengl::renderer::Texture>      texture;
    std::shared_ptr<platform::opengl::renderer::Shader>       shader;
    std::unique_ptr<platform::opengl::renderer::VertexBuffer> vbo;
    std::unique_ptr<platform::opengl::renderer::VertexArray>  vao;
    std::unique_ptr<platform::opengl::renderer::IndexBuffer>  ebo;
};

}  // namespace sponge::render
