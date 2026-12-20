#pragma once

#include "gpu/indexbuffer.hpp"
#include "gpu/shader.hpp"
#include "gpu/vertexarray.hpp"
#include "gpu/vertexbuffer.hpp"

#include <glm/glm.hpp>

#include <memory>
#include <string_view>

namespace sponge::render {

class Quad {
public:
    Quad();
    // Sets the projection on the shader every Quad shares.
    static void setProjection(const glm::mat4& projection);

private:
    friend class DrawList;

    void render(const glm::vec2& top, const glm::vec2& bottom,
                const glm::vec4& color, float cornerRadius = 0.0f,
                float            borderWidth = 0.0f,
                const glm::vec4& borderColor = glm::vec4(0.0f)) const;

    static constexpr std::string_view shaderName = "quad";

    static std::shared_ptr<gpu::Shader> shader;

    std::unique_ptr<gpu::VertexBuffer> vbo;
    std::unique_ptr<gpu::IndexBuffer>  ebo;
    std::unique_ptr<gpu::VertexArray>  vao;
};

}  // namespace sponge::render
