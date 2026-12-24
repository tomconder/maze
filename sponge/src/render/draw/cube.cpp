#include "render/draw/cube.hpp"

#include "gpu/assetmanager.hpp"
#include "gpu/commands.hpp"
#include "logging/log.hpp"
#include "render/draw/unitcube.hpp"

#include <glm/glm.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace sponge::render {
using gpu::AssetManager;

Cube::Cube() :
    instances(static_cast<std::size_t>(maxInstances) * sizeof(Instance)) {
    const auto shaderCreateInfo = gpu::ShaderCreateInfo{
        .name           = shaderName.data(),
        .vertexShader   = "cube.vert",
        .fragmentShader = "cube.frag",
    };
    shader = AssetManager::createShader(shaderCreateInfo);
    vao    = std::make_unique<gpu::VertexArray>();
    vbo    = std::make_unique<gpu::VertexBuffer>(unitCubeVertices.data(),
                                                 sizeof(unitCubeVertices));
    vao->setVertexBuffer(*vbo, sizeof(glm::vec3));

    constexpr uint32_t positionLoc = 0;
    vao->addAttribute(positionLoc, 3, 0);
}

void Cube::setInstances(const std::span<const Instance> data) const {
    const auto count = std::min(data.size(), std::size_t{ maxInstances });
    instances.update(data.data(), count * sizeof(Instance));
}

void Cube::renderInstanced(const int count) const {
    instances.bindBase(8);
    vao->bind();
    gpu::drawArraysInstanced(
        gpu::Topology::Triangles, unitCubeVertexCount,
        static_cast<uint32_t>(std::min(count, maxInstances)));
    vao->unbind();
}

}  // namespace sponge::render
