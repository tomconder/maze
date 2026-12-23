#include "render/light/planarreflection.hpp"

#include "gpu/commands.hpp"
#include "gpu/gl/gl.hpp"
#include "gpu/pass.hpp"
#include "logging/log.hpp"

namespace sponge::render {

PlanarReflection::PlanarReflection(const uint32_t width,
                                   const uint32_t height) :
    width(width), height(height) {
    create();
}

PlanarReflection::~PlanarReflection() = default;

void PlanarReflection::resize(const uint32_t newWidth,
                              const uint32_t newHeight) {
    width  = newWidth;
    height = newHeight;
    create();
}

void PlanarReflection::create() {
    target = gpu::RenderTarget({ .name   = "Planar reflection",
                                 .width  = width,
                                 .height = height,
                                 .format = gpu::ColorFormat::Rgb16F,
                                 .depth  = true });
}

void PlanarReflection::begin() const {
    gpu::beginPass({ .target     = target.framebuffer(),
                     .width      = width,
                     .height     = height,
                     .clearColor = gpu::defaultClearColor,
                     .clearDepth = 1.F,
                     // A mirrored view flips the winding.
                     .state = gpu::PipelineState{
                         .frontFace = gpu::FrontFace::Clockwise } });
}

void PlanarReflection::end() const {
    gpu::endPass();
}

glm::mat4 PlanarReflection::reflectionMatrix(const glm::vec4& plane) {
    const glm::vec3 n(plane);
    const float     d = plane.w;
    // Column-major: r[column][row]. The 3x3 part is I - 2 n n^T.
    glm::mat4 r(1.F);
    for (int c = 0; c < 3; c++) {
        for (int row = 0; row < 3; row++) {
            r[c][row] -= 2.F * n[row] * n[c];
        }
        r[3][c] = -2.F * d * n[c];
    }
    return r;
}

std::optional<glm::mat4>
    PlanarReflection::obliqueProjection(const glm::mat4& projection,
                                        const glm::vec4& viewPlane) {
    // Lengyel's method for a zero to one depth range, with m[column][row]: q
    // is the frustum corner opposite the plane in clip space, and the third
    // row becomes the scaled plane.
    glm::mat4       m = projection;
    const glm::vec4 q((glm::sign(viewPlane.x) + m[2][0]) / m[0][0],
                      (glm::sign(viewPlane.y) + m[2][1]) / m[1][1], -1.F,
                      (1.F + m[2][2]) / m[3][2]);
    const float     dq = glm::dot(viewPlane, q);
    if (dq <= 1e-6F) {
        return std::nullopt;
    }
    const glm::vec4 c = viewPlane / dq;
    m[0][2]           = c.x;
    m[1][2]           = c.y;
    m[2][2]           = c.z;
    m[3][2]           = c.w;
    return m;
}

}  // namespace sponge::render
