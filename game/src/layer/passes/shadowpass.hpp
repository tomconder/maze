#pragma once

#include "platform/opengl/debug/gputimer.hpp"
#include "platform/opengl/renderer/shader.hpp"
#include "platform/opengl/scene/pointshadowmap.hpp"
#include "platform/opengl/scene/shadowmap.hpp"
#include "scene/clustercut.hpp"
#include "thread/mazerenderframe.hpp"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace game::layer::passes {

// The directional shadow cascades and the point light cube maps, drawn from a
// frame snapshot. Render thread only.
//
// A cascade or a cube is drawn again only when its matrix, cut, light or range
// changes, or the map is rebuilt. This assumes the shadow casters never move,
// which holds while the object matrices are static after load; animated
// casters must invalidate the caches too.
class Shadowpass {
public:
    explicit Shadowpass(uint32_t resolution);

    // Replaces the cascade map and draws every cascade again.
    void rebuild(uint32_t resolution);

    // Draws what changed. `timer` names each pass in the GPU timer, if set.
    void
        render(const thread::MazeRenderFrame&                            frame,
               std::optional<sponge::platform::opengl::debug::GpuTimer>& timer);

    // Sets the cascade matrices and count on a lit shader and binds the
    // cascade array on unit 1.
    void bind(const sponge::platform::opengl::renderer::Shader& shader,
              const thread::MazeRenderFrame&                    frame) const;

    // Sets the point shadow count on a lit shader and binds the cubes on
    // unit 13.
    void bindPoint(const sponge::platform::opengl::renderer::Shader& shader,
                   const thread::MazeRenderFrame& frame) const;

    // Capture runs only: draw the cascades and the cubes every frame, to time
    // them, or draw no cubes.
    void drawEveryFrame() {
        cacheOff = true;
    }
    void disablePoint() {
        pointOff = true;
    }

private:
    // How many point lights have a cube: the first ones, up to
    // PointShadowMap::maxLights.
    uint32_t pointCount(const thread::MazeRenderFrame& frame) const;

    void drawCascades(
        const thread::MazeRenderFrame&                            frame,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer);
    void drawCubes(
        const thread::MazeRenderFrame&                            frame,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer);

    // Draws one cascade into the cascade map, then blurs it.
    void drawCascade(
        const thread::MazeRenderFrame& frame, uint32_t cascade,
        std::optional<sponge::platform::opengl::debug::GpuTimer>& timer) const;

    // Draws the six faces of one point light's cube. A mesh outside a face's
    // frustum is skipped: a ray from the light to a point inside the frustum
    // stays inside it, so such a mesh cannot shadow that face.
    void drawCube(const thread::MazeRenderFrame& frame, uint32_t light,
                  float range);

    // Fills faceMeshVisible and faceObjectVisible for one cube face.
    void cullFace(const thread::MazeRenderFrame& frame,
                  const glm::mat4&               viewProj);

    std::unique_ptr<sponge::platform::opengl::scene::ShadowMap>      map;
    std::unique_ptr<sponge::platform::opengl::scene::PointShadowMap> pointMap =
        std::make_unique<sponge::platform::opengl::scene::PointShadowMap>();

    sponge::platform::opengl::scene::ShadowMap::Matrices cachedMatrices{};
    std::array<bool, sponge::platform::opengl::scene::ShadowMap::maxCascades>
        cached{};
    // The cut each cached cascade was drawn with. It also depends on the map
    // resolution, which the matrix does not show. Held as shared_ptr so a
    // freed cut's address cannot be reused by a new one.
    std::array<std::shared_ptr<const sponge::scene::ClusterCut>,
               sponge::platform::opengl::scene::ShadowMap::maxCascades>
        cachedCuts;

    std::array<glm::vec3,
               sponge::platform::opengl::scene::PointShadowMap::maxLights>
        cachedPositions{};
    std::array<bool, sponge::platform::opengl::scene::PointShadowMap::maxLights>
          pointCached{};
    float cachedRange = 0.F;

    // Scratch for cullFace(), kept to avoid an allocation per face. An empty
    // mask draws every mesh of that object.
    std::vector<std::vector<uint8_t>> faceMeshVisible;
    std::vector<uint8_t>              faceObjectVisible;

    bool cacheOff = false;
    bool pointOff = false;
};
}  // namespace game::layer::passes
