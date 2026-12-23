#include "render/draw/bitmapfont.hpp"

#include "asset/assetfiles.hpp"
#include "asset/format/font.hpp"
#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "gpu/gl/gl.hpp"
#include "gpu/texture.hpp"
#include "logging/log.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace {
constexpr size_t maxLength   = 256;
constexpr size_t indexCount  = 6;
constexpr size_t vertexCount = 8;

std::array<glm::vec2, maxLength * vertexCount> batchVertices;

// quad index pattern is fixed, so the index buffer is filled once at startup
std::array<uint32_t, maxLength * indexCount> makeQuadIndices() {
    std::array<uint32_t, maxLength * indexCount> indices{};
    for (uint32_t quad = 0; quad < maxLength; quad++) {
        const uint32_t base            = quad * 4;
        indices[quad * indexCount]     = base;
        indices[quad * indexCount + 1] = base + 2;
        indices[quad * indexCount + 2] = base + 1;
        indices[quad * indexCount + 3] = base;
        indices[quad * indexCount + 4] = base + 3;
        indices[quad * indexCount + 5] = base + 2;
    }
    return indices;
}
}  // namespace

namespace sponge::render {
using gpu::AssetManager;

void BitmapFont::setProjection(const glm::mat4& projection) {
    const auto& shaders = AssetManager::getShaders();
    if (const auto it = shaders.find(std::string(shaderName));
        it != shaders.end()) {
        it->second->setMat4("projection", projection);
    }
}

BitmapFont::BitmapFont(const FontCreateInfo& createInfo) {
    assert(!createInfo.path.empty());

    // A glyph takes at least one byte, so maxLength glyphs is the most any
    // call can shape.
    shaped.reserve(maxLength);

    const auto shaderCreateInfo = gpu::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "sprite.vert",
        .fragmentShader = "text.frag",
    };
    shader = AssetManager::createShader(shaderCreateInfo);
    vao    = std::make_unique<gpu::VertexArray>();
    vbo = std::make_unique<gpu::VertexBuffer>(nullptr, maxLength * vertexCount *
                                                           sizeof(glm::vec2));
    const auto quadIndices = makeQuadIndices();
    ebo                    = std::make_unique<gpu::IndexBuffer>(
        quadIndices.data(), quadIndices.size() * sizeof(uint32_t));
    vao->setVertexBuffer(*vbo, 4 * sizeof(GLfloat));
    vao->setIndexBuffer(*ebo);

    constexpr uint32_t pos = 0;
    vao->addAttribute(pos, 4, 0);

    const auto& path = createInfo.path;
    std::string error;
    const auto  bytes = sponge::asset::read(path, error);
    if (!error.empty()) {
        SPONGE_GL_ERROR("Unable to read font: {}", error);
        return;
    }

    std::span<const uint8_t> atlas;
    font = sponge::asset::font::read(bytes, atlas, error);
    if (!error.empty()) {
        SPONGE_GL_ERROR("{}: {}", path, error);
        return;
    }

    // The atlas holds per-channel LCD coverage, not colour. It is stored
    // UNORM, so no transfer function touches the coverage that feeds the
    // dual-source blend in beginPass().
    const gpu::TextureCreateInfo textureCreateInfo{
        .name     = createInfo.name,
        .path     = "",
        .ktx2     = atlas,
        .loadFlag = gpu::Pixelated,
    };
    texture = std::make_unique<gpu::Texture>(textureCreateInfo);
}

uint32_t BitmapFont::getHeight(const uint32_t size) const {
    const auto* baked = sponge::asset::font::sizeOf(font, size);
    return baked != nullptr ? static_cast<uint32_t>(baked->lineHeight) : size;
}

uint32_t BitmapFont::getLength(const std::string_view text, const uint32_t size,
                               const bool tabularFigures) {
    const auto str =
        text.length() > maxLength ? text.substr(0, maxLength) : text;

    const auto* baked = sponge::asset::font::sizeOf(font, size);
    if (baked == nullptr) {
        return 0;
    }

    sponge::asset::font::shape(font, *baked, str, tabularFigures, shaped);
    float penX = 0.0F;
    for (const auto& shapedGlyph : shaped) {
        penX += shapedGlyph.xAdvance;
    }

    return static_cast<uint32_t>(std::lround(penX));
}

void BitmapFont::beginPass(const uint32_t size) {
    passTargetSize = size;
    if (!texture) {
        return;  // the font failed to load; render() draws nothing
    }
    vao->bind();
    shader->bind();
    texture->bind(0);
    gpu::setBlendMode(gpu::BlendMode::DualSourceText);
}

void BitmapFont::render(const std::string_view text, const glm::vec2& position,
                        const glm::vec3& color, const bool tabularFigures) {
    assert(passTargetSize != 0);

    const auto str =
        text.length() > maxLength ? text.substr(0, maxLength) : text;

    const auto* baked = sponge::asset::font::sizeOf(font, passTargetSize);
    if (baked == nullptr) {
        return;
    }

    const float ascender   = baked->ascender;
    float       penX       = position.x;
    uint32_t    glyphCount = 0;
    sponge::asset::font::shape(font, *baked, str, tabularFigures, shaped);

    for (const auto& shapedGlyph : shaped) {
        // quad sits on the whole pixel; the fractional remainder picks the
        // subpixel-shifted bitmap baked for that phase
        const float xfloor = std::floor(penX);
        const auto  phase  = std::min(
            sponge::asset::font::subpixelPhases - 1,
            static_cast<uint32_t>(
                (penX - xfloor) *
                static_cast<float>(sponge::asset::font::subpixelPhases)));

        const auto& glyphInfo =
            baked->glyphs[(shapedGlyph.slot *
                           sponge::asset::font::subpixelPhases) +
                          phase];
        if (glyphInfo.width > 0 && glyphInfo.height > 0) {
            const float xpos = xfloor + static_cast<float>(glyphInfo.bearingX);
            const float ypos = std::round(position.y + ascender) -
                               static_cast<float>(glyphInfo.bearingY);
            const auto  glyphWidth  = static_cast<float>(glyphInfo.width);
            const auto  glyphHeight = static_cast<float>(glyphInfo.height);

            const float uLeft   = glyphInfo.uvLeft;
            const float vTop    = glyphInfo.uvTop;
            const float uRight  = glyphInfo.uvLeft + glyphInfo.uvWidth;
            const float vBottom = glyphInfo.uvTop + glyphInfo.uvHeight;

            const std::array<glm::vec2, vertexCount> vertices{
                {
                    { xpos, ypos + glyphHeight },
                    { uLeft, vBottom },
                    { xpos, ypos },
                    { uLeft, vTop },
                    { xpos + glyphWidth, ypos },
                    { uRight, vTop },
                    { xpos + glyphWidth, ypos + glyphHeight },
                    { uRight, vBottom },
                },
            };

            std::ranges::copy(
                vertices, batchVertices.begin() +
                              static_cast<ptrdiff_t>(glyphCount * vertexCount));
            glyphCount++;
        }

        penX += shapedGlyph.xAdvance;
    }

    if (glyphCount == 0) {
        return;
    }

    shader->setFloat3("textColor", color);

    vbo->update(batchVertices.data(),
                glyphCount * vertexCount * sizeof(glm::vec2));

    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(glyphCount * indexCount),
                   GL_UNSIGNED_INT, nullptr);
}

void BitmapFont::endPass() {
    passTargetSize = 0;
    gpu::setBlendMode(gpu::BlendMode::AlphaOver);
    shader->unbind();
    vao->unbind();
}

}  // namespace sponge::render
