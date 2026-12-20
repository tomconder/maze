#pragma once

#include "math/frustum.hpp"
#include "platform/opengl/renderer/shader.hpp"
#include "render/draw/cube.hpp"
#include "render/visibility/depthprepass.hpp"
#include "render/visibility/occlusionculler.hpp"
#include "thread/mazerenderframe.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace game::layer::passes {

// The camera-view depth prepass, the occlusion queries that test every object
// against it, and the light cubes it also draws. Render thread only.
class Prepass {
public:
    Prepass(uint32_t width, uint32_t height, size_t objectCount);

    // The depth, normal and velocity targets the prepass fills.
    sponge::render::DepthPrepass& target() const {
        return *depth;
    }

    void resize(uint32_t width, uint32_t height);

    // Picks up the occlusion queries that resolved since the last frame.
    void pollOcclusion();

    // False when the last resolved query hid this object.
    bool visible(size_t object) const;

    // Rasterizes the visible objects and the light cubes. Returns the index
    // count drawn for the objects.
    size_t draw(const thread::MazeRenderFrame& frame, float cubeScale) const;

    // Tests every object's bounds against the depth just drawn. The results
    // apply from the next frame.
    void queryOcclusion(const thread::MazeRenderFrame&         frame,
                        const std::vector<sponge::math::AABB>& bounds) const;

    // Draws the light cubes into the bound scene target.
    void drawLightCubes(const thread::MazeRenderFrame& frame,
                        float                          cubeScale) const;

private:
    std::unique_ptr<sponge::render::Cube> cube;
    // One frame of latency; see occlusionculler.hpp.
    std::unique_ptr<sponge::render::OcclusionCuller> occlusionCuller;
    std::unique_ptr<sponge::render::DepthPrepass>    depth;
    std::shared_ptr<sponge::platform::opengl::renderer::Shader>
        depthPrepassShader;
    std::shared_ptr<sponge::platform::opengl::renderer::Shader>
        depthPrepassMaskedShader;
    std::shared_ptr<sponge::platform::opengl::renderer::Shader>
        depthPrepassCubeShader;
};
}  // namespace game::layer::passes
