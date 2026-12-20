#pragma once

#include "math/frustum.hpp"
#include "platform/opengl/renderer/shader.hpp"
#include "platform/opengl/renderer/vertexarray.hpp"
#include "platform/opengl/renderer/vertexbuffer.hpp"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sponge::render {

// Hardware occlusion culling: one GL_ANY_SAMPLES_PASSED query per object,
// its world AABB drawn depth-test-only against whatever is already in the
// bound depth buffer. Results lag one frame: call pollResults() at the
// start of a frame to pick up last frame's answers before deciding what to
// draw, then query() once this frame's real depth is rasterized, so the
// result is ready for next frame. An object stays visible until its first
// result arrives, so nothing is hidden before there's data to hide it with.
class OcclusionCuller {
public:
    explicit OcclusionCuller(size_t objectCount);
    ~OcclusionCuller();

    OcclusionCuller(const OcclusionCuller&)            = delete;
    OcclusionCuller& operator=(const OcclusionCuller&) = delete;

    // Caller must already have the target depth buffer bound. This tests
    // depth only (GL_LEQUAL, colour/depth writes and culling off) and leaves
    // depth writes on under GL_LESS, colour writes and culling on. worldBounds
    // must be objectCount long, index-locked with the caller's own object list.
    // viewProj/eyePos are whatever's being tested against — a perspective
    // camera or an orthographic light.
    //
    // query() does not change isVisible(): it runs between passes that must
    // agree on what is visible, so new answers wait for pollResults().
    //
    // An object whose box contains eyePos is skipped, and the next
    // pollResults() marks it visible. This
    // matters for a perspective eye inside a convex box: only the far face
    // rasterizes (the near face is behind the eye, clipped away), and
    // that's always farther than the object's own nearby geometry already
    // in the depth buffer, so the query would always "fail" against itself
    // — true for any object large enough to enclose the eye (e.g. the whole
    // level). An orthographic eye (e.g. a directional light) doesn't clip
    // this way, so there the guard is just a harmless no-op.
    //
    // An object whose box is outside the viewProj frustum is also skipped and
    // marked visible: it would rasterize nothing and read as occluded.
    void query(const std::vector<sponge::math::AABB>& worldBounds,
               const glm::mat4& viewProj, const glm::vec3& eyePos);

    // Non-blocking: pulls in whichever queries already have a result.
    // Objects with no result yet keep their last known visibility; objects
    // the last query() skipped become visible.
    void pollResults();

    bool isVisible(size_t index) const {
        return visible[index] != 0;
    }

private:
    std::shared_ptr<platform::opengl::renderer::Shader>       shader;
    std::unique_ptr<platform::opengl::renderer::VertexArray>  vao;
    std::unique_ptr<platform::opengl::renderer::VertexBuffer> vbo;
    std::vector<uint32_t>                                     queries;
    std::vector<uint8_t>                                      visible;
    // A query that has never run has no result to read, so pollResults()
    // marks any index query() hasn't issued visible.
    std::vector<uint8_t> issued;
};

}  // namespace sponge::render
