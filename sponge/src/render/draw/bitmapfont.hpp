#pragma once

#include "asset/format/font.hpp"
#include "gpu/indexbuffer.hpp"
#include "gpu/shader.hpp"
#include "gpu/texture.hpp"
#include "gpu/vertexarray.hpp"
#include "gpu/vertexbuffer.hpp"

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

    // Sets the projection on the shader every font shares. Does nothing
    // until a font exists.
    static void setProjection(const glm::mat4& projection);

private:
    friend class DrawList;

    void beginPass(uint32_t size);
    void render(std::string_view text, const glm::vec2& position,
                const glm::vec3& color, bool tabularFigures = false);
    void endPass();

    static constexpr std::string_view shaderName = "text";

    uint32_t passTargetSize = 0;

    // Reused by getLength and render so drawing text does not allocate. Not
    // thread-safe: every layer that draws text does so on the render thread.
    std::vector<sponge::asset::font::ShapedGlyph> shaped;

    sponge::asset::font::Font          font;
    std::unique_ptr<gpu::Texture>      texture;
    std::shared_ptr<gpu::Shader>       shader;
    std::unique_ptr<gpu::VertexBuffer> vbo;
    std::unique_ptr<gpu::VertexArray>  vao;
    std::unique_ptr<gpu::IndexBuffer>  ebo;
};

}  // namespace sponge::render
