#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#ifndef NDEBUG
#include "capture/framecapture.hpp"

#include <optional>
#endif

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

#ifdef NDEBUG

// Inert stand-in for release builds, so callers need no ifdef. The command-line
// flags are ignored.
class CaptureHooks {
public:
    static CaptureHooks parse(int /*argc*/, char** /*argv*/) {
        return {};
    }

    bool active() const {
        return false;
    }
    bool hidden() const {
        return false;
    }
    bool decorated() const {
        return true;
    }
    uint32_t width() const {
        return 1600;
    }
    uint32_t height() const {
        return 900;
    }
    // Empty means the default scene.
    std::string scenePath() const {
        return {};
    }

    void setUp(Maze&) {}
    void startLoad(Maze&) {}
    void beforeUpdate(layer::MazeLayer&) {}
    bool wantsGpuTimer() const {
        return false;
    }
    void checkLod(size_t, size_t) const {}
    void afterRender(layer::MazeLayer&, const thread::MazeRenderFrame&, bool,
                     bool, uint32_t) {}
};

#else

// Debug builds only: the --capture-* flags and everything they drive. Maze
// owns one; MazeLayer calls it from its update and render steps. It is a
// friend of both, so the capture code stays out of them.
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

    // Update thread: moves the camera whatever the UI holds, so the run does
    // not measure a still camera.
    void beforeUpdate(layer::MazeLayer& layer) const;
    // Render thread, start of a frame.
    bool wantsGpuTimer() const;
    // The opaque pass draws what the prepass laid depth for. A difference
    // means one of them did not use this frame's cut.
    void checkLod(size_t prepassIndices, size_t opaqueIndices) const;
    // Render thread, end of a frame. Records the stages and ends the run.
    void afterRender(layer::MazeLayer&              layer,
                     const thread::MazeRenderFrame& frame, bool fxaaActive,
                     bool taaActive, uint32_t bloomTexId);

private:
    // Applies the options to the layer; see docs/capture-flags.md.
    void enable(layer::MazeLayer& layer);
    void applyOff(layer::MazeLayer& layer);
    void record(layer::MazeLayer& layer, bool fxaaActive, bool taaActive,
                uint32_t bloomTexId);

    uint32_t windowWidth  = 1600;
    uint32_t windowHeight = 900;
    bool     hiddenWindow = false;
    uint32_t frames       = 0;
    bool     nanStats     = false;
    // A comma list of passes to disable, to find which one costs frame time:
    // aa, bloom, ssao, ssr, shadow, pointshadow, probe, gi, planar, lod (draw
    // LOD0 for every mesh, for an A/B of the cluster cut). Two more change how
    // the run measures: shadowcache draws the shadow map and the point light
    // cubes every frame, and gputimer turns the per-pass GPU timer off.
    std::string off;
    // World units per update along +X, with the yaw fixed, instead of turning:
    // a walk shows how often a cascade redraws, which a turn cannot.
    float       walk     = 0.F;
    uint32_t    cascades = 0;
    int32_t     lights   = -1;
    std::string menu;
    std::string scene;

    std::optional<FrameCapture> frameCapture;
    bool                        gpuTimerOff = false;
    // Degrees of yaw per update; 0 leaves the camera alone.
    float yawStep = 0.F;
    // World units per update along +X; 0 leaves the camera alone.
    float walkStep = 0.F;
};

#endif

}  // namespace game::capture
