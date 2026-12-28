#include "maze.hpp"

#include "core/file.hpp"
#include "core/settings.hpp"
#include "core/window.hpp"
#include "entrypoint.hpp"
#include "event/applicationevent.hpp"
#include "event/event.hpp"
#include "layer/menu/audiomenu.hpp"
#include "layer/menu/confirmmenu.hpp"
#include "layer/menu/exitmenu.hpp"
#include "layer/menu/intromenu.hpp"
#include "layer/menu/keymapmenu.hpp"
#include "layer/menu/optionmenu.hpp"
#include "layer/menu/optionrows.hpp"
#include "layer/menu/scrollmenu.hpp"
#include "ui/confirmlayout.hpp"
#include "ui/keyhints.hpp"
#include "ui/menufontsize.hpp"
#include "ui/menulayout.hpp"
#include "version.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace game {
using sponge::app::ApplicationSpecification;

Maze::Maze(ApplicationSpecification specification,
           capture::CaptureHooks    captureHooks) :
    Application(std::move(specification)),
    captureHooks(std::move(captureHooks)),
    mazeLayer(std::make_shared<layer::MazeLayer>(
        this->captureHooks.scenePath().empty() ?
            std::string(layer::MazeLayer::defaultScenePath) :
            this->captureHooks.scenePath())) {
    // Base class handles singleton pattern
}

bool Maze::onUserCreate() {
    // createApplication() runs before GLFW starts and cannot see the monitor.
    // With no saved rate, the default is 60, or the refresh rate if lower. The
    // options screen reads it back from the settings.
    if (sponge::core::Settings::getUInt32("video.maxFrameRate", 0) == 0) {
        const auto refresh = getRefreshRate();
        const auto rate =
            refresh > 0 ? (std::min)(layer::menu::defaultFrameRate, refresh) :
                          layer::menu::defaultFrameRate;
        sponge::core::Settings::set("video.maxFrameRate", rate);
        if (getFrameRateCap() > 0) {
            setFrameRateCap(rate);
        }
    }

    pushOverlay(imguiLayer);
    imguiLayer->setActive(false);

    pushOverlay(splashScreenLayer);
    pushOverlay(exitMenu);
    pushOverlay(optionMenu);
    pushOverlay(keyMapMenu);
    pushOverlay(audioMenu);
    pushOverlay(confirmMenu);
    pushOverlay(fpsLayer);

    pushLayer(mazeLayer);
    pushLayer(loadingLayer);
    pushLayer(introMenu);

    exitMenu->setActive(false);
    introMenu->setActive(false);
    loadingLayer->setActive(false);
    mazeLayer->setActive(false);
    keyMapMenu->setActive(false);
    optionMenu->setActive(false);
    audioMenu->setActive(false);
    confirmMenu->setActive(false);

    captureHooks.setUp(*this);

    const auto savedAa = sponge::core::Settings::getUInt32(
        "video.aa", static_cast<uint32_t>(thread::AntiAliasing::Taa));
    setAntiAliasing(savedAa <
                            static_cast<uint32_t>(thread::AntiAliasing::Count) ?
                        static_cast<thread::AntiAliasing>(savedAa) :
                        thread::AntiAliasing::Taa);
    if (const auto forced = captureHooks.antiAliasingOverride()) {
        setAntiAliasing(*forced);
    }
    setBloomEnabled(
        sponge::core::Settings::getBool("video.bloomEnabled", true));

    using sponge::gpu::ToneMapper;
    const auto savedTone = sponge::core::Settings::getUInt32(
        "video.toneMapper", static_cast<uint32_t>(ToneMapper::Agx));
    mazeLayer->edit([savedTone](auto& s) {
        s.toneMapper = savedTone < static_cast<uint32_t>(ToneMapper::Count) ?
                           static_cast<ToneMapper>(savedTone) :
                           ToneMapper::Agx;
    });

    // After the settings above, so the maze is configured when it loads.
    captureHooks.startLoad(*this);

    return true;
}

bool Maze::onUserUpdate(const double elapsedTime) {
    if (!isRunning) {
        return false;
    }

    return Application::onUserUpdate(elapsedTime);
}

void Maze::onEvent(sponge::event::Event& event) {
    sponge::event::EventDispatcher dispatcher(event);

    dispatcher.dispatch<sponge::event::WindowCloseEvent>(
        [this](const sponge::event::WindowCloseEvent& ev) {
            return this->onWindowClose(ev);
        });

    Application::onEvent(event);
}

bool Maze::onWindowClose(const sponge::event::WindowCloseEvent&) {
    isRunning = false;
    return true;
}
}  // namespace game

std::unique_ptr<sponge::app::Application>
    sponge::app::createApplication(const int argc, char** argv) {
    using sponge::core::Settings;

    const auto capture = game::capture::CaptureHooks::parse(argc, argv);

    // Files from before the three display modes hold only video.fullscreen.
    constexpr auto modeCount =
        static_cast<uint32_t>(sponge::core::DisplayMode::Count);
    auto savedMode = Settings::getUInt32("video.displayMode", modeCount);
    if (savedMode >= modeCount) {
        savedMode =
            static_cast<uint32_t>(Settings::getBool("video.fullscreen", true) ?
                                      sponge::core::DisplayMode::FullScreen :
                                      sponge::core::DisplayMode::Windowed);
    }

    // A capture run uses a fixed window and no vsync, so runs compare, unless
    // --capture-vsync asks for it.
    const auto spec = ApplicationSpecification{
        .name   = game::project_name,
        .width  = capture.active() ? capture.width() :
                                     Settings::getUInt32("video.width", 0),
        .height = capture.active() ? capture.height() :
                                     Settings::getUInt32("video.height", 0),
        .displayMode = capture.active() ?
                           sponge::core::DisplayMode::Windowed :
                           static_cast<sponge::core::DisplayMode>(savedMode),
        .vsync = capture.active() ? capture.vsync() :
                                    Settings::getBool("video.vsync", true),
        // An undecorated window can be larger than the screen.
        .decorated            = capture.decorated(),
        .visible              = !capture.hidden(),
        .throttleInBackground = !capture.active(),
        .frameRateCap =
            !capture.active() && Settings::getBool("video.frameRateCap", true) ?
                Settings::getUInt32("video.maxFrameRate",
                                    game::layer::menu::defaultFrameRate) :
                0,
    };

    return std::make_unique<game::Maze>(spec, capture);
}
