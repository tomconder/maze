#pragma once

#include "gpu/indexbuffer.hpp"
#include "gpu/shader.hpp"
#include "gpu/texture.hpp"
#include "gpu/vertexarray.hpp"
#include "gpu/vertexbuffer.hpp"

#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <string>

namespace sponge::render {

class Sprite final {
public:
    explicit Sprite(const std::string& name, const std::string& texturePath);

    // Shares an already-loaded texture and draws one sub-rect of it. uvOffset
    // and uvScale are in normalized texture space. For atlas sprites.
    Sprite(std::shared_ptr<gpu::Texture> texture, const glm::vec2& uvOffset,
           const glm::vec2& uvScale);

    // Sets the projection on the shader every sprite shares. Does nothing
    // until a sprite exists.
    static void setProjection(const glm::mat4& projection);

private:
    friend class DrawList;

    void render(const glm::vec2& position, const glm::vec2& size,
                std::optional<float> alpha) const;

    static const std::string shaderName;

    void createBuffers();

    std::shared_ptr<gpu::Shader>  shader;
    std::shared_ptr<gpu::Texture> tex;

    glm::vec2 uvOffset{ 0.F, 0.F };
    glm::vec2 uvScale{ 1.F, 1.F };

    std::unique_ptr<gpu::IndexBuffer>  ebo;
    std::unique_ptr<gpu::VertexArray>  vao;
    std::unique_ptr<gpu::VertexBuffer> vbo;
};

}  // namespace sponge::render
