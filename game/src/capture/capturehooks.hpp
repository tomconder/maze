#pragma once

#include "capture/framecapture.hpp"
#include "gpu/texturehandle.hpp"
#include "thread/livesettings.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace game {
class Maze;
namespace layer {
class MazeLayer;
}
namespace thread {
struct MazeRenderFrame;
}
}  // namespace game

namespace game::capture {

// Built only with ENABLE_CAPTURE: the --capture-* flags and everything they
// drive. Maze owns one; MazeLayer calls it from its update and render steps. It
// is a friend of both, so the capture code stays out of them.
class CaptureHooks {
public:
    // Reads the flags. May write a Yoga dump and exit.
    static CaptureHooks parse(int argc, char** argv);

    bool active() const {
        return frames > 0 || !menu.empty();
    }
    bool hidden() const {
        return hiddenWindow;
    }
    bool vsync() const {
        return vsyncOn;
    }
    // A menu capture has no title bar.
    bool decorated() const {
        return menu.empty();
    }
    uint32_t width() const {
        return windowWidth;
    }
    uint32_t height() const {
        return windowHeight;
    }
    // Empty means the default scene.
    std::string scenePath() const {
        return scene.empty() ? std::string{} : "/scenes/" + scene + ".yaml";
    }

    // Skips the splash and starts the capture the flags ask for.
    void setUp(Maze& maze);
    // A frame capture skips the intro and loads the maze at once.
    void startLoad(Maze& maze) const;

    // Start of onUpdate(): moves the camera whatever the UI holds, so the run
    // does not measure a still camera.
    void beforeUpdate(layer::MazeLayer& layer) const;
    void beforeRender() const;
    // The time an animation advances by in one update. A frame capture uses a
    // fixed step, so the pose of each captured frame does not depend on how
    // fast the run goes.
    double animationStep(double elapsed) const;
    // Render thread, start of a frame.
    bool wantsGpuTimer() const;
    // The render scale a capture run forces, in percent. 0 keeps the setting.
    uint32_t scalePercentOverride() const {
        return scalePercent;
    }
    // The anti-aliasing mode a capture run forces. Empty keeps the setting.
    std::optional<thread::AntiAliasing> antiAliasingOverride() const {
        return antiAliasing;
    }
    // The opaque pass draws what the prepass laid depth for. A difference
    // means one of them did not use this frame's cut.
    void checkLod(size_t prepassIndices, size_t opaqueIndices) const;
    // Render thread, end of a frame. Records the stages and ends the run.
    void afterRender(layer::MazeLayer&              layer,
                     const thread::MazeRenderFrame& frame, bool fxaaActive,
                     bool taaActive, sponge::gpu::TextureHandle bloomTexId);

private:
    // Applies the options to the layer; see docs/capture-flags.md.
    void enable(layer::MazeLayer& layer);
    bool hasOff(std::string_view name) const;
    void applyOff(layer::MazeLayer& layer);
    void record(layer::MazeLayer& layer, bool fxaaActive, bool taaActive,
                sponge::gpu::TextureHandle bloomTexId);

    uint32_t windowWidth  = 1600;
    uint32_t windowHeight = 900;
    bool     hiddenWindow = false;
    bool     vsyncOn      = false;
    uint32_t frames       = 0;
    bool     nanStats     = false;
    // A comma list of passes to turn off; see docs/capture-flags.md.
    std::string off;
    bool        offApplied = false;
    // queries, hiz or compare; see docs/capture-flags.md.
    std::string occlusion;
    // Wait for the GPU at the start of every frame, so that a result that
    // arrives a frame late has arrived exactly one frame late.
    bool syncFrames = false;
    // World units per update along +X, with the yaw fixed, instead of turning.
    float                               walk         = 0.F;
    uint32_t                            cascades     = 0;
    uint32_t                            scalePercent = 0;
    std::optional<thread::AntiAliasing> antiAliasing;
    int32_t                             lights = -1;
    std::string                         menu;
    std::string                         scene;

    std::optional<FrameCapture> frameCapture;
};

}  // namespace game::capture
