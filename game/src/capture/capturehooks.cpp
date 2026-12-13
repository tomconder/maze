#include "capture/capturehooks.hpp"

#include "capture/menucapturelayer.hpp"
#include "capture/menudump.hpp"
#include "debug/profiler.hpp"
#include "layer/mazelayer.hpp"
#include "logging/log.hpp"
#include "maze.hpp"
#include "platform/opengl/renderer/readback.hpp"
#include "thread/mazerenderframe.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace game::capture {
namespace {
using sponge::platform::opengl::debug::GpuTimer;
using sponge::platform::opengl::renderer::readBackBuffer;
using sponge::platform::opengl::renderer::readTexture;
using sponge::platform::opengl::scene::ClusteredLights;

template <typename T>
void parseNumber(const std::string_view value, T& out) {
    std::from_chars(value.data(), value.data() + value.size(), out);
}
}  // namespace

CaptureHooks CaptureHooks::parse(const int argc, char** argv) {
    // --capture-frames N or --capture-frames=N: skip the menus, render N
    // frames, write the last one as float maps and exit. --dump-nan-stats:
    // also scan every frame (N defaults to 600). A missing or non-numeric N
    // leaves the normal start. --capture-off=a,b: turn passes off for the run
    // (see applyOff). --capture-walk=D: walk D world units per frame along +X
    // instead of turning. --capture-cascades=N: use N shadow cascades.
    // --capture-lights=N: use N point lights (the scene's count by default).
    // --capture-menu=display, keyboard, audio or exit: show that menu screen
    // (any other name shows the intro), write capture_menu_<name>.png and
    // exit. --capture-size=WxH: the window size of any capture run.
    // --dump-yoga: with --capture-menu, write the shown menu's Yoga tree as
    // playground JSX to capture_menu_<name>.jsx and exit, with no window.
    // --capture-scene=name: load assets/scenes/<name>.yaml instead of
    // maze.yaml. --capture-hidden: never show the window.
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
        } else if (args[i].starts_with("--capture-walk=")) {
            parseNumber(args[i].substr(15), hooks.walk);
        } else if (args[i].starts_with("--capture-menu=")) {
            hooks.menu = std::string(args[i].substr(15));
        } else if (args[i].starts_with("--capture-scene=")) {
            hooks.scene = std::string(args[i].substr(16));
        } else if (args[i] == "--capture-hidden") {
            hooks.hiddenWindow = true;
        } else if (args[i] == "--dump-yoga") {
            dumpYoga = true;
        } else if (args[i].starts_with("--capture-size=")) {
            const auto value = args[i].substr(15);
            const auto x     = value.find('x');
            if (x != std::string_view::npos) {
                parseNumber(value.substr(0, x), hooks.windowWidth);
                parseNumber(value.substr(x + 1), hooks.windowHeight);
            }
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

void CaptureHooks::enable(layer::MazeLayer& layer) {
    frameCapture.emplace(frames, nanStats);
    const auto list = "," + off + ",";
    gpuTimerOff     = list.contains(",gputimer,");
    layer.lodOff    = list.contains(",lod,");
    walkStep        = walk;
    if (cascades != 0) {
        layer.setShadowCascades(cascades);
    }
    if (lights >= 0) {
        // finishLoading() applies live.numLights to the shader.
        layer.edit([this](auto& s) {
            s.numLights = std::min(lights, ClusteredLights::maxLights);
        });
    }
    yawStep =
        walk != 0.F ? 0.F : 360.F / static_cast<float>(std::max(frames, 1U));
}

void CaptureHooks::beforeUpdate(layer::MazeLayer& layer) const {
    if (yawStep != 0.F) {
        layer.camera->mouseMove({ yawStep, 0.F });
    }
    if (walkStep != 0.F) {
        layer.camera->setPosition(layer.camera->getPosition() +
                                  glm::vec3(walkStep, 0.F, 0.F));
    }
}

bool CaptureHooks::wantsGpuTimer() const {
    return frameCapture && !frameCapture->wantsStats() && !gpuTimerOff;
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
                               const uint32_t bloomTexId) {
    // Before the first populated frame the scene is the untouched defaults.
    if (frameCapture && frame.populated) {
        SPONGE_PROFILE_SECTION("recordCapture");
        record(layer, fxaaActive, taaActive, bloomTexId);
    }
}

void CaptureHooks::applyOff(layer::MazeLayer& layer) {
    const auto list = "," + off + ",";
    const auto has  = [&list](const std::string& name) {
        return list.contains("," + name + ",");
    };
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
    off.clear();
}

void CaptureHooks::record(layer::MazeLayer& layer, const bool fxaaActive,
                          const bool taaActive, const uint32_t bloomTexId) {
    if (frameCapture->done()) {
        return;
    }
    if (!off.empty()) {
        applyOff(layer);
    }
    const auto& loop = Maze::get().loopTimes;
    frameCapture->recordLoop(
        { loop.renderTaskUs.load(std::memory_order_relaxed),
          loop.flipUs.load(std::memory_order_relaxed),
          loop.updateTaskUs.load(std::memory_order_relaxed),
          loop.waitRenderUs.load(std::memory_order_relaxed),
          loop.waitUpdateUs.load(std::memory_order_relaxed) });
    frameCapture->beginFrame();

    // Reading a stage costs a GPU stall, so without stats only the last frame
    // is read.
    if (frameCapture->wantsStats() || frameCapture->isLastFrame()) {
        // RGB16F stages, before anything quantizes them to 8 bits.
        frameCapture->record(
            "scene", readTexture(layer.sceneTarget->getTexture()), true);
        if (bloomTexId != 0) {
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
