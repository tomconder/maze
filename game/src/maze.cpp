#include "maze.hpp"

#ifndef NDEBUG
#include "capture/menucapturelayer.hpp"
#include "capture/menudump.hpp"
#endif
#include "core/file.hpp"
#include "core/settings.hpp"
#include "core/window.hpp"
#include "entrypoint.hpp"
#include "event/applicationevent.hpp"
#include "event/event.hpp"
#include "layer/introlayer.hpp"
#include "layer/menu/audiolayer.hpp"
#include "layer/menu/confirmlayer.hpp"
#include "layer/menu/exitlayer.hpp"
#include "layer/menu/keymaplayer.hpp"
#include "layer/menu/optionlayer.hpp"
#include "layer/menu/optionrows.hpp"
#include "layer/menu/scrollmenulayer.hpp"
#include "ui/confirmlayout.hpp"
#include "ui/keyhints.hpp"
#include "ui/menufontsize.hpp"
#include "ui/menulayout.hpp"
#include "version.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace game {
using sponge::platform::glfw::core::ApplicationSpecification;

#ifdef NDEBUG
Maze::Maze(ApplicationSpecification specification) :
    Application(std::move(specification)),
    mazeLayer(std::make_shared<layer::MazeLayer>()) {
    // Base class handles singleton pattern
}
#else
Maze::Maze(ApplicationSpecification specification, CaptureOptions capture) :
    Application(std::move(specification)),
    capture(std::move(capture)),
    mazeLayer(std::make_shared<layer::MazeLayer>(
        this->capture.scene.empty() ?
            std::string(layer::MazeLayer::defaultScenePath) :
            "/scenes/" + this->capture.scene + ".yaml")) {
    // Base class handles singleton pattern
}
#endif

bool Maze::onUserCreate() {
    // createApplication() runs before GLFW starts and cannot see the monitor.
    // With no saved rate, the default is 60, or the refresh rate if lower. The
    // options screen reads it back from the settings.
    if (sponge::core::Settings::getUInt32("video.maxFrameRate", 0) == 0) {
        const auto refresh = getRefreshRate();
        const auto rate    = refresh > 0 ?
                                 (std::min)(layer::defaultFrameRate, refresh) :
                                 layer::defaultFrameRate;
        sponge::core::Settings::set("video.maxFrameRate", rate);
        if (getFrameRateCap() > 0) {
            setFrameRateCap(rate);
        }
    }

    pushOverlay(imguiLayer);
    imguiLayer->setActive(false);

    pushOverlay(splashScreenLayer);
    pushOverlay(exitLayer);
    pushOverlay(optionLayer);
    pushOverlay(keyMapLayer);
    pushOverlay(audioLayer);
    pushOverlay(confirmLayer);
    pushOverlay(fpsLayer);

    pushLayer(mazeLayer);
    pushLayer(loadingLayer);
    pushLayer(introLayer);

    exitLayer->setActive(false);
    introLayer->setActive(false);
    loadingLayer->setActive(false);
    mazeLayer->setActive(false);
    keyMapLayer->setActive(false);
    optionLayer->setActive(false);
    audioLayer->setActive(false);
    confirmLayer->setActive(false);

#ifndef NDEBUG
    setUpCapture();
#endif

    const auto savedAa = sponge::core::Settings::getUInt32(
        "video.aa", static_cast<uint32_t>(thread::AntiAliasing::Taa));
    setAntiAliasing(savedAa <
                            static_cast<uint32_t>(thread::AntiAliasing::Count) ?
                        static_cast<thread::AntiAliasing>(savedAa) :
                        thread::AntiAliasing::Taa);
    setBloomEnabled(
        sponge::core::Settings::getBool("video.bloomEnabled", true));

    using sponge::platform::opengl::scene::ToneMapper;
    const auto savedTone = sponge::core::Settings::getUInt32(
        "video.toneMapper", static_cast<uint32_t>(ToneMapper::Agx));
    mazeLayer->edit([savedTone](auto& s) {
        s.toneMapper = savedTone < static_cast<uint32_t>(ToneMapper::Count) ?
                           static_cast<ToneMapper>(savedTone) :
                           ToneMapper::Agx;
    });

    // After the settings above, so the maze is configured when it loads.
#ifndef NDEBUG
    startCaptureLoad();
#endif

    return true;
}

#ifndef NDEBUG
void Maze::setUpCapture() {
    // A layer starts active, so the splash has to be turned off explicitly. Its
    // timeout is also what starts the intro.
    splashScreenLayer->setActive(capture.frames == 0 && capture.menu.empty());
    if (!capture.menu.empty()) {
        // Last in the stack, so it reads the frame after every menu has drawn.
        pushOverlay(
            std::make_shared<game::capture::MenuCaptureLayer>(capture.menu));
        if (capture.menu == "display") {
            ui::showOptionTab(ui::OptionTab::Display);
        } else if (capture.menu == "keyboard") {
            ui::showOptionTab(ui::OptionTab::Keyboard);
        } else if (capture.menu == "audio") {
            ui::showOptionTab(ui::OptionTab::Audio);
        } else if (capture.menu == "confirm") {
            ui::showOptionTab(ui::OptionTab::Display);
            confirmLayer->show(layer::displayChangeTitle,
                               layer::displayChangeMessage, nullptr, 15.F);
        } else if (capture.menu == "reset") {
            ui::showOptionTab(ui::OptionTab::Keyboard);
            confirmLayer->show(layer::resetBindingsTitle,
                               layer::resetBindingsMessage, nullptr, 0.F,
                               false);
        } else if (capture.menu == "exit") {
            exitLayer->setActive(true);
        } else {
            introLayer->setActive(true);
        }
    }
    if (capture.frames > 0) {
        mazeLayer->enableCapture(capture.frames, capture.nanStats, capture.off,
                                 capture.walk, capture.cascades,
                                 capture.lights);
    }
}

void Maze::startCaptureLoad() {
    if (capture.frames > 0) {
        loadingLayer->setActive(true);
    }
}
#endif

bool Maze::onUserUpdate(const double elapsedTime) {
    if (!isRunning) {
        return false;
    }

    return Application::onUserUpdate(elapsedTime);
}

bool Maze::onUserDestroy() {
    return true;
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

std::unique_ptr<sponge::platform::glfw::core::Application>
    sponge::platform::glfw::core::createApplication(
        [[maybe_unused]] const int argc, [[maybe_unused]] char** argv) {
    using sponge::core::Settings;

    bool     capturing     = false;
    bool     decorated     = true;
    bool     hidden        = false;
    uint32_t captureWidth  = 1600;
    uint32_t captureHeight = 900;
#ifndef NDEBUG
    game::CaptureOptions capture;

    // Debug builds only; a release build ignores these flags.
    // --capture-frames N or --capture-frames=N: skip the menus, render N
    // frames, write the last one as float maps and exit. --dump-nan-stats:
    // also scan every frame (N defaults to 600). A missing or non-numeric N
    // leaves the normal start. --capture-off=a,b: turn passes off for the run
    // (see MazeLayer::enableCapture). --capture-walk=D: walk D world units
    // per frame along +X instead of turning. --capture-cascades=N: use N
    // shadow cascades. --capture-lights=N: use N point lights (the scene's
    // count by default). --capture-menu=display, keyboard, audio or exit: show
    // that menu screen (any other name shows the intro), write
    // capture_menu_<name>.png and exit. --capture-size=WxH: the window size
    // of any capture run. --dump-yoga: with --capture-menu, write the shown
    // menu's Yoga tree as playground JSX to capture_menu_<name>.jsx and exit,
    // with no window. --capture-scene=name: load assets/scenes/<name>.yaml
    // instead of maze.yaml. --capture-hidden: never show the window.
    constexpr std::string_view          captureFlag = "--capture-frames";
    bool                                dumpYoga    = false;
    const std::vector<std::string_view> args{ argv + 1, argv + argc };
    const auto parseCount = [&capture](const std::string_view value) {
        std::from_chars(value.data(), value.data() + value.size(),
                        capture.frames);
    };
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == captureFlag && i + 1 < args.size()) {
            parseCount(args[i + 1]);
        } else if (args[i].starts_with(captureFlag) &&
                   args[i].size() > captureFlag.size() &&
                   args[i][captureFlag.size()] == '=') {
            parseCount(args[i].substr(captureFlag.size() + 1));
        } else if (args[i] == "--dump-nan-stats") {
            capture.nanStats = true;
        } else if (args[i].starts_with("--capture-off=")) {
            capture.off = std::string(args[i].substr(14));
        } else if (args[i].starts_with("--capture-walk=")) {
            const auto value = args[i].substr(15);
            std::from_chars(value.data(), value.data() + value.size(),
                            capture.walk);
        } else if (args[i].starts_with("--capture-menu=")) {
            capture.menu = std::string(args[i].substr(15));
        } else if (args[i].starts_with("--capture-scene=")) {
            capture.scene = std::string(args[i].substr(16));
        } else if (args[i] == "--capture-hidden") {
            hidden = true;
        } else if (args[i] == "--dump-yoga") {
            dumpYoga = true;
        } else if (args[i].starts_with("--capture-size=")) {
            const auto value = args[i].substr(15);
            const auto x     = value.find('x');
            if (x != std::string_view::npos) {
                std::from_chars(value.data(), value.data() + x, captureWidth);
                std::from_chars(value.data() + x + 1,
                                value.data() + value.size(), captureHeight);
            }
        } else if (args[i].starts_with("--capture-cascades=")) {
            const auto value = args[i].substr(19);
            std::from_chars(value.data(), value.data() + value.size(),
                            capture.cascades);
        } else if (args[i].starts_with("--capture-lights=")) {
            const auto value = args[i].substr(17);
            std::from_chars(value.data(), value.data() + value.size(),
                            capture.lights);
        }
    }
    if (dumpYoga && !capture.menu.empty()) {
        if (!game::capture::writeMenuYoga(capture.menu, captureWidth,
                                          captureHeight)) {
            std::fprintf(stderr, "unknown menu: %s\n", capture.menu.c_str());
            std::exit(1);
        }
        std::exit(0);
    }
    if (capture.nanStats && capture.frames == 0) {
        capture.frames = 600;
    }
    capturing = capture.frames > 0 || !capture.menu.empty();
    decorated = capture.menu.empty();
#endif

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

    // A capture run uses a fixed window and no vsync, so runs compare.
    const auto spec = ApplicationSpecification{
        .name = game::project_name,
        .width =
            capturing ? captureWidth : Settings::getUInt32("video.width", 0),
        .height =
            capturing ? captureHeight : Settings::getUInt32("video.height", 0),
        .displayMode = capturing ?
                           sponge::core::DisplayMode::Windowed :
                           static_cast<sponge::core::DisplayMode>(savedMode),
        .vsync       = !capturing && Settings::getBool("video.vsync", true),
        // An undecorated window can be larger than the screen.
        .decorated            = decorated,
        .visible              = !hidden,
        .throttleInBackground = !capturing,
        .frameRateCap =
            !capturing && Settings::getBool("video.frameRateCap", true) ?
                Settings::getUInt32("video.maxFrameRate",
                                    game::layer::defaultFrameRate) :
                0,
    };

#ifdef NDEBUG
    return std::make_unique<game::Maze>(spec);
#else
    return std::make_unique<game::Maze>(spec, std::move(capture));
#endif
}
