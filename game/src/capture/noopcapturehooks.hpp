#pragma once

#include "gpu/texturehandle.hpp"
#include "thread/livesettings.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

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
    bool vsync() const {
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

    void   setUp(Maze&) {}
    void   startLoad(Maze&) {}
    void   beforeUpdate(layer::MazeLayer&) {}
    void   beforeRender() const {}
    double animationStep(const double elapsed) const {
        return elapsed;
    }
    bool wantsGpuTimer() const {
        return false;
    }
    uint32_t scalePercentOverride() const {
        return 0;
    }
    std::optional<thread::AntiAliasing> antiAliasingOverride() const {
        return std::nullopt;
    }
    void checkLod(size_t, size_t) const {}
    void afterRender(layer::MazeLayer&, const thread::MazeRenderFrame&, bool,
                     bool, sponge::gpu::TextureHandle) {}
};

}  // namespace game::capture
