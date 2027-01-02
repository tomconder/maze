#include "capture/capturehooks.hpp"

#include "capture/menucapturelayer.hpp"
#include "capture/menudump.hpp"
#include "debug/profiler.hpp"
#include "gpu/commands.hpp"
#include "gpu/readback.hpp"
#include "layer/mazelayer.hpp"
#include "logging/log.hpp"
#include "maze.hpp"
#include "thread/mazerenderframe.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace game::capture {
namespace {
using sponge::gpu::readBackBuffer;
using sponge::gpu::readTexture;
using sponge::gpu::debug::GpuTimer;
using sponge::render::ClusteredLights;

template <typename T>
void parseNumber(const std::string_view value, T& out) {
    std::from_chars(value.data(), value.data() + value.size(), out);
}
}  // namespace

CaptureHooks CaptureHooks::parse(const int argc, char** argv) {
    // Flags are listed in docs/capture-flags.md.
    CaptureHooks                        hooks;
    constexpr std::string_view          captureFlag = "--capture-frames";
    bool                                dumpYoga    = false;
    const std::vector<std::string_view> args{ argv + 1, argv + argc };
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == captureFlag && i + 1 < args.size()) {
            parseNumber(args[i + 1], hooks.frames);
        } else if (args[i].starts_with(captureFlag) &&
                   args[i].size() > captureFlag.size() &&
                   args[i][captureFlag.size()] == '=') {
            parseNumber(args[i].substr(captureFlag.size() + 1), hooks.frames);
        } else if (args[i] == "--dump-nan-stats") {
            hooks.nanStats = true;
        } else if (args[i].starts_with("--capture-off=")) {
            hooks.off = std::string(args[i].substr(14));
        } else if (args[i] == "--capture-sync") {
            hooks.syncFrames = true;
        } else if (args[i].starts_with("--capture-occlusion=")) {
            hooks.occlusion = std::string(args[i].substr(20));
        } else if (args[i].starts_with("--capture-walk=")) {
            parseNumber(args[i].substr(15), hooks.walk);
        } else if (args[i].starts_with("--capture-menu=")) {
            hooks.menu = std::string(args[i].substr(15));
        } else if (args[i].starts_with("--capture-scene=")) {
            hooks.scene = std::string(args[i].substr(16));
        } else if (args[i] == "--capture-hidden") {
            hooks.hiddenWindow = true;
        } else if (args[i] == "--capture-vsync") {
            hooks.vsyncOn = true;
        } else if (args[i] == "--dump-yoga") {
            dumpYoga = true;
        } else if (args[i].starts_with("--capture-size=")) {
            const auto value = args[i].substr(15);
            const auto x     = value.find('x');
            if (x != std::string_view::npos) {
                parseNumber(value.substr(0, x), hooks.windowWidth);
                parseNumber(value.substr(x + 1), hooks.windowHeight);
            }
        } else if (args[i].starts_with("--capture-aa=")) {
            const auto mode = args[i].substr(13);
            if (mode == "none") {
                hooks.antiAliasing = thread::AntiAliasing::None;
            } else if (mode == "fxaa") {
                hooks.antiAliasing = thread::AntiAliasing::Fxaa;
            } else if (mode == "taa") {
                hooks.antiAliasing = thread::AntiAliasing::Taa;
            }
        } else if (args[i].starts_with("--capture-scale=")) {
            parseNumber(args[i].substr(16), hooks.scalePercent);
        } else if (args[i].starts_with("--capture-cascades=")) {
            parseNumber(args[i].substr(19), hooks.cascades);
        } else if (args[i].starts_with("--capture-lights=")) {
            parseNumber(args[i].substr(17), hooks.lights);
        }
    }
    if (dumpYoga && !hooks.menu.empty()) {
        if (!writeMenuYoga(hooks.menu, hooks.windowWidth, hooks.windowHeight)) {
            std::fprintf(stderr, "unknown menu: %s\n", hooks.menu.c_str());
            std::exit(1);
        }
        std::exit(0);
    }
    if (hooks.nanStats && hooks.frames == 0) {
        hooks.frames = 600;
    }
    return hooks;
}

void CaptureHooks::setUp(Maze& maze) {
    // A layer starts active, so the splash has to be turned off explicitly. Its
    // timeout is also what starts the intro.
    maze.splashScreenLayer->setActive(frames == 0 && menu.empty());
    if (!menu.empty()) {
        // Last in the stack, so it reads the frame after every menu has drawn.
        maze.pushOverlay(std::make_shared<MenuCaptureLayer>(menu));
        if (menu == "display") {
            ui::showOptionTab(ui::OptionTab::Display);
        } else if (menu == "keyboard") {
            ui::showOptionTab(ui::OptionTab::Keyboard);
        } else if (menu == "audio") {
            ui::showOptionTab(ui::OptionTab::Audio);
        } else if (menu == "confirm") {
            ui::showOptionTab(ui::OptionTab::Display);
            maze.confirmMenu->show(layer::menu::displayChangeTitle,
                                   layer::menu::displayChangeMessage, nullptr,
                                   15.F);
        } else if (menu == "reset") {
            ui::showOptionTab(ui::OptionTab::Keyboard);
            maze.confirmMenu->show(layer::menu::resetBindingsTitle,
                                   layer::menu::resetBindingsMessage, nullptr,
                                   0.F, false);
        } else if (menu == "exit") {
            maze.exitMenu->setActive(true);
        } else if (menu == "splash") {
            maze.splashScreenLayer->setActive(true);
        } else {
            maze.introMenu->setActive(true);
        }
    }
    if (frames > 0) {
        enable(*maze.mazeLayer);
    }
}

void CaptureHooks::startLoad(Maze& maze) const {
    if (frames > 0) {
        maze.loadingLayer->setActive(true);
    }
}

bool CaptureHooks::hasOff(const std::string_view name) const {
    return ("," + off + ",").contains("," + std::string(name) + ",");
}

void CaptureHooks::enable(layer::MazeLayer& layer) {
    frameCapture.emplace(frames, nanStats);
    layer.lodOff = hasOff("lod");
    if (occlusion == "queries") {
        layer.occlusionMode = layer::passes::OcclusionMode::Queries;
    } else if (occlusion == "compare") {
        layer.occlusionMode = layer::passes::OcclusionMode::Compare;
    }
    if (cascades != 0) {
        layer.setShadowCascades(cascades);
    }
    if (lights >= 0) {
        // finishLoading() applies live.numLights to the shader.
        layer.edit([this](auto& s) {
            s.numLights = std::min(lights, ClusteredLights::maxLights);
        });
    }
}

void CaptureHooks::beforeRender() const {
    if (syncFrames) {
        sponge::gpu::waitIdle();
    }
}

void CaptureHooks::beforeUpdate(layer::MazeLayer& layer) const {
    if (!frameCapture) {
        return;
    }
    if (walk != 0.F) {
        const auto from = layer.camera->getPosition();
        layer.camera->setPosition(from + glm::vec3(walk, 0.F, 0.F));
        layer.collideCamera(from);
    } else {
        layer.camera->mouseMove(
            { 360.F / static_cast<float>(std::max(frames, 1U)), 0.F });
    }
}

double CaptureHooks::animationStep(const double elapsed) const {
    constexpr double captureStep = 1.0 / 60.0;
    return frameCapture ? captureStep : elapsed;
}

bool CaptureHooks::wantsGpuTimer() const {
    return frameCapture && !frameCapture->wantsStats() && !hasOff("gputimer");
}

void CaptureHooks::checkLod(const size_t prepassIndices,
                            const size_t opaqueIndices) const {
    if (prepassIndices != opaqueIndices) {
        SPONGE_ERROR("LOD mismatch: prepass drew {} indices, opaque pass {}",
                     prepassIndices, opaqueIndices);
    }
}

void CaptureHooks::afterRender(layer::MazeLayer&              layer,
                               const thread::MazeRenderFrame& frame,
                               const bool fxaaActive, const bool taaActive,
                               const sponge::gpu::TextureHandle bloomTexId) {
    // Before the first populated frame the scene is the untouched defaults.
    if (frameCapture && frame.populated) {
        SPONGE_PROFILE_SECTION("recordCapture");
        record(layer, fxaaActive, taaActive, bloomTexId);
    }
}

void CaptureHooks::applyOff(layer::MazeLayer& layer) {
    const auto has = [this](const char* name) { return hasOff(name); };
    if (has("shadowcache")) {
        layer.shadows->drawEveryFrame();
    }
    if (has("pointshadow")) {
        layer.shadows->disablePoint();
    }
    if (has("aa")) {
        layer.setAntiAliasing(thread::AntiAliasing::None);
    }
    if (has("bloom")) {
        layer.edit([](auto& s) { s.bloomEnabled = false; });
    }
    if (has("ssao")) {
        layer.setSsaoEnabled(false);
    }
    if (has("ssr")) {
        layer.edit([](auto& s) { s.ssrEnabled = false; });
    }
    if (has("shadow")) {
        layer.setDirectionalLightCastsShadow(false);
    }
    if (has("probe")) {
        layer.edit([](auto& s) { s.probeEnabled = false; });
    }
    if (has("gi")) {
        layer.edit([](auto& s) { s.giEnabled = false; });
    }
    if (has("planar")) {
        layer.edit([](auto& s) { s.planarEnabled = false; });
    }
    offApplied = true;
}

void CaptureHooks::record(layer::MazeLayer& layer, const bool fxaaActive,
                          const bool                       taaActive,
                          const sponge::gpu::TextureHandle bloomTexId) {
    if (frameCapture->done()) {
        return;
    }
    if (!offApplied) {
        applyOff(layer);
    }
    const auto& loop = Maze::get().loopTimes;
    frameCapture->recordLoop(
        { loop.renderTaskUs.load(std::memory_order_relaxed),
          loop.flipUs.load(std::memory_order_relaxed),
          loop.updateUs.load(std::memory_order_relaxed),
          loop.recordUs.load(std::memory_order_relaxed),
          loop.fenceWaitUs.load(std::memory_order_relaxed),
          loop.acquireWaitUs.load(std::memory_order_relaxed),
          loop.presentUs.load(std::memory_order_relaxed),
          loop.gpuFrameUs.load(std::memory_order_relaxed),
          loop.gpuIdleUs.load(std::memory_order_relaxed),
          loop.waitRenderUs.load(std::memory_order_relaxed),
          loop.drawPrepareUs.load(std::memory_order_relaxed),
          loop.drawPushUs.load(std::memory_order_relaxed),
          loop.drawCalls.load(std::memory_order_relaxed) });
    frameCapture->beginFrame();

    // Reading a stage costs a GPU stall, so without stats only the last frame
    // is read.
    if (frameCapture->wantsStats() || frameCapture->isLastFrame()) {
        // RGB16F stages, before anything quantizes them to 8 bits.
        frameCapture->record(
            "scene", readTexture(layer.sceneTarget->getTexture()), true);
        if (bloomTexId != sponge::gpu::TextureHandle{}) {
            frameCapture->record("bloom", readTexture(bloomTexId), true);
        }
        if (fxaaActive) {
            frameCapture->record(
                "tonemap", readTexture(layer.post->fxaaInputTexture()), false);
        } else if (taaActive) {
            frameCapture->record(
                "tonemap", readTexture(layer.post->taaInputTexture()), false);
            frameCapture->record(
                "taa", readTexture(layer.post->taaResolvedTexture()), false);
        }
        // What a screen capture sees: 8 bits, dithered.
        frameCapture->record("backbuffer", readBackBuffer(), false);
    }

    if (frameCapture->done()) {
        frameCapture->report(layer.gpuTimer ? layer.gpuTimer->summary(60) :
                                              GpuTimer::Summary{});
        Maze::get().exit();
    }
}

}  // namespace game::capture
