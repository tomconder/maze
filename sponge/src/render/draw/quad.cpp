#include "render/draw/quad.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/gl/gl.hpp"

#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>

namespace {
constexpr std::array<uint32_t, 6> indices = {
    0, 2, 1, 0, 3, 2,
};
constexpr uint32_t indexCount  = 6;
constexpr uint32_t vertexCount = 4;
}  // namespace

namespace sponge::render {
using gpu::AssetManager;

std::shared_ptr<gpu::Shader> Quad::shader;

void Quad::setProjection(const glm::mat4& projection) {
    if (shader) {
        shader->setMat4("projection", projection);
    }
}

Quad::Quad() {
    const auto shaderCreateInfo = gpu::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "quad.vert",
        .fragmentShader = "quad.frag",
    };
    shader = AssetManager::createShader(shaderCreateInfo);
    vao    = std::make_unique<gpu::VertexArray>();
    vbo = std::make_unique<gpu::VertexBuffer>(nullptr,
                                              vertexCount * sizeof(glm::vec2));
    ebo = std::make_unique<gpu::IndexBuffer>(indices.data(), sizeof(indices));
    vao->setVertexBuffer(*vbo, 2 * sizeof(GLfloat));
    vao->setIndexBuffer(*ebo);

    constexpr uint32_t positionLoc = 0;
    vao->addAttribute(positionLoc, 2, 0);
}

void Quad::render(const glm::vec2& top, const glm::vec2& bottom,
                  const glm::vec4& color, const float cornerRadius,
                  const float borderWidth, const glm::vec4& borderColor) const {
    const std::array<glm::vec2, vertexCount> vertices{ {
        { top.x, bottom.y },
        { top.x, top.y },
        { bottom.x, top.y },
        { bottom.x, bottom.y },
    } };

    const auto corners = glm::vec4(top.x, top.y, bottom.x, bottom.y);

    vao->bind();

    shader->bind();
    shader->setFloat4("color", color);
    shader->setFloat4("corners", corners);
    shader->setFloat("cornerRadius", cornerRadius);
    shader->setFloat("borderWidth", borderWidth);
    shader->setFloat4("borderColor", borderColor);

    vbo->update(vertices.data(), vertexCount * sizeof(glm::vec2));

    glDrawElements(GL_TRIANGLES, indexCount, GL_UNSIGNED_INT, nullptr);

    shader->unbind();

    vao->unbind();
}

}  // namespace sponge::render
