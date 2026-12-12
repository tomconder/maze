#pragma once

#include "layer/passes/shadowpass.hpp"
#include "platform/opengl/renderer/shader.hpp"
#include "platform/opengl/scene/planarreflection.hpp"
#include "platform/opengl/scene/reflectionprobe.hpp"
#include "scene/scenefile.hpp"
#include "thread/mazerenderframe.hpp"

#include <cstdint>
#include <memory>
#include <optional>

namespace game::layer::passes {

// The planar mirror's reflection image and the reflection probe's cubemap,
// both drawn from a frame snapshot. Render thread only.
class Reflectionpass {
public:
    // `planar` makes the mirror image at this size. A `probe` makes the
    // cubemap, which captureProbe() fills.
    Reflectionpass(bool planar, uint32_t width, uint32_t height,
                   const std::optional<scene::SceneProbe>& probe);

    bool hasPlanar() const {
        return planarReflection != nullptr;
    }
    bool hasProbe() const {
        return probe != nullptr;
    }

    // Resizes the mirror image.
    void resize(uint32_t width, uint32_t height);

    // True once captureProbe() has run.
    bool probeReady() const {
        return probeCaptured;
    }
    void bindProbe(uint32_t unit) const;
    void bindProbeIrradiance(uint32_t unit) const;

    // Draws the scene from the probe position into the cubemap, once. The
    // lit program is left with the probe's box set.
    void captureProbe(const thread::MazeRenderFrame& frame,
                      const Shadowpass&              shadows);

    // Draws the scene as seen in the mirror.
    void renderPlanar(const thread::MazeRenderFrame& frame,
                      const Shadowpass&              shadows) const;

    // Draws the mirror object with that image on it.
    void compositePlanar(const thread::MazeRenderFrame& frame,
                         int32_t screenWidth, int32_t screenHeight) const;

private:
    // The scene seen in the planar mirror, and the shader that draws it on
    // the mirror.
    std::unique_ptr<sponge::platform::opengl::scene::PlanarReflection>
        planarReflection;
    std::shared_ptr<sponge::platform::opengl::renderer::Shader> planarShader;
    // The scene captured once from the scene file's probe position.
    std::unique_ptr<sponge::platform::opengl::scene::ReflectionProbe> probe;
    scene::SceneProbe                                                 probeDesc;
    bool probeCaptured{ false };
};
}  // namespace game::layer::passes
